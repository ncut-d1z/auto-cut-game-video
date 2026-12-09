#include "acgv/diagnostics/process_metrics.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace {

using namespace acgv::diagnostics;
std::uint64_t checks{};
std::atomic<std::uint64_t> workResult{1};

void check(bool condition, std::string_view message) {
    ++checks;
    if (!condition) throw std::runtime_error(std::string{message});
}

template <typename Number>
std::string shown(const std::optional<Number>& value) {
    return value ? std::to_string(*value) : "null";
}

void field(bool present, std::string_view name, const std::vector<MissingMetric>& reasons) {
    const auto count = std::count_if(reasons.begin(), reasons.end(), [&](const auto& item) { return item.metric == name; });
    check(count == (present ? 0 : 1), "An unavailable field must have exactly one reason; available fields must not be missing.");
}

void validate(const ProcessMetrics& metrics) {
    field(metrics.userCpuNanoseconds.has_value(), "userCpuNanoseconds", metrics.missing);
    field(metrics.kernelCpuNanoseconds.has_value(), "kernelCpuNanoseconds", metrics.missing);
    field(metrics.workingSetBytes.has_value(), "workingSetBytes", metrics.missing);
    field(metrics.peakWorkingSetBytes.has_value(), "peakWorkingSetBytes", metrics.missing);
    field(metrics.privateBytes.has_value(), "privateBytes", metrics.missing);
    constexpr std::array names{"userCpuNanoseconds", "kernelCpuNanoseconds", "workingSetBytes", "peakWorkingSetBytes", "privateBytes"};
    for (const auto& reason : metrics.missing) {
        check(!reason.reason.empty(), "Missing process metrics require an explanation.");
        check(std::find(names.begin(), names.end(), reason.metric) != names.end(), "Missing process metric name must identify a real field.");
    }
}

void missingContract() {
    const auto metrics = sampleProcessMetrics();
    validate(metrics);
#if defined(__linux__)
    check(!metrics.privateBytes, "Linux must not relabel virtual size or resident pages as private committed bytes.");
#elif defined(_WIN32)
    check(metrics.privateBytes.has_value(), "Native Windows test needs a successful private-commit measurement.");
#endif
    std::cout << "  observed user_ns=" << shown(metrics.userCpuNanoseconds)
        << " kernel_ns=" << shown(metrics.kernelCpuNanoseconds)
        << " rss_bytes=" << shown(metrics.workingSetBytes)
        << " lifetime_peak_bytes=" << shown(metrics.peakWorkingSetBytes)
        << " missing_fields=" << metrics.missing.size() << '\n';
}

void cpuMonotonicAndUnits() {
    const auto before = sampleProcessMetrics();
    validate(before);
    auto value = workResult.load(std::memory_order_relaxed);
    for (std::uint64_t index = 0; index < 2'000'000; ++index) {
        value ^= index + 0x9e3779b97f4a7c15ULL + (value << 6U) + (value >> 2U);
    }
    workResult.store(value, std::memory_order_relaxed);
#if defined(__linux__)
    rusage nativeBefore{}, nativeAfter{};
    check(getrusage(RUSAGE_SELF, &nativeBefore) == 0, "Independent Linux process timing query must succeed.");
#endif
    const auto after = sampleProcessMetrics();
#if defined(__linux__)
    check(getrusage(RUSAGE_SELF, &nativeAfter) == 0, "Independent Linux process timing query must succeed.");
#endif
    validate(after);
    check(before.userCpuNanoseconds && after.userCpuNanoseconds, "Native test requires measured user CPU counters.");
    check(before.kernelCpuNanoseconds && after.kernelCpuNanoseconds, "Native test requires measured kernel CPU counters.");
    check(*after.userCpuNanoseconds >= *before.userCpuNanoseconds, "Cumulative user CPU time must be monotonic.");
    check(*after.kernelCpuNanoseconds >= *before.kernelCpuNanoseconds, "Cumulative kernel CPU time must be monotonic.");
#if defined(__linux__)
    const auto ns = [](const timeval& time) {
        const auto duration = std::chrono::seconds{time.tv_sec} + std::chrono::microseconds{time.tv_usec};
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
    };
    check(ns(nativeBefore.ru_utime) <= *after.userCpuNanoseconds && *after.userCpuNanoseconds <= ns(nativeAfter.ru_utime),
        "Reported user nanoseconds must fit independent native readings bracketing the sample.");
    check(ns(nativeBefore.ru_stime) <= *after.kernelCpuNanoseconds && *after.kernelCpuNanoseconds <= ns(nativeAfter.ru_stime),
        "Reported kernel nanoseconds must fit independent native readings bracketing the sample.");
    check(after.peakWorkingSetBytes.has_value(), "Linux process-lifetime peak must be available to verify units.");
    check(static_cast<std::uint64_t>(nativeBefore.ru_maxrss) * 1024 <= *after.peakWorkingSetBytes
        && *after.peakWorkingSetBytes <= static_cast<std::uint64_t>(nativeAfter.ru_maxrss) * 1024,
        "Linux OS peak bytes must equal the KiB counter within the bracketing query range.");
#endif
}

void residentAllocationAndLifetimePeak() {
    constexpr std::size_t allocation = 32U * 1024U * 1024U;
    const auto before = sampleProcessMetrics();
    auto storage = std::make_unique_for_overwrite<unsigned char[]>(allocation);
    volatile unsigned char* touched = storage.get();
    for (std::size_t offset = 0; offset < allocation; offset += 4096) {
        touched[offset] = static_cast<unsigned char>((offset / 4096) % 251 + 1);
    }
    touched[allocation - 1] = 37;
    const auto held = sampleProcessMetrics();
    std::uint64_t checksum = 0;
    for (std::size_t offset = 0; offset < allocation; offset += 4096) checksum += touched[offset];
    check(checksum > 0 && touched[allocation - 1] == 37, "The test allocation must be touched and still live during measurement.");
    storage.reset();
    const auto released = sampleProcessMetrics();
    validate(before); validate(held); validate(released);
    check(before.workingSetBytes && held.workingSetBytes, "Native test requires observed resident memory.");
    // The kernel RSS interface is approximate. Test a large, held allocation
    // with broad tolerance; do not require exact allocator/page accounting.
    check(*held.workingSetBytes > *before.workingSetBytes
        && *held.workingSetBytes - *before.workingSetBytes >= allocation / 2,
        "Touching 32 MiB must produce a substantial observed resident increase.");
    check(before.peakWorkingSetBytes && held.peakWorkingSetBytes && released.peakWorkingSetBytes,
        "Native test requires OS process-lifetime peak counters.");
    check(*held.peakWorkingSetBytes >= *before.peakWorkingSetBytes,
        "The OS lifetime peak cannot decrease during allocation.");
    check(*released.peakWorkingSetBytes >= *held.peakWorkingSetBytes,
        "Freeing an allocation must not reset the OS process-lifetime peak.");
    std::cout << "  allocation_bytes=" << allocation << " resident_before=" << *before.workingSetBytes
        << " resident_held=" << *held.workingSetBytes << " lifetime_peak_after_release=" << *released.peakWorkingSetBytes << '\n';
}

void environmentAndDenominator() {
    const auto environment = processEnvironment();
    field(!environment.osName.empty(), "osName", environment.missing);
    field(!environment.osVersion.empty(), "osVersion", environment.missing);
    field(!environment.cpuModel.empty(), "cpuModel", environment.missing);
    field(!environment.architecture.empty(), "architecture", environment.missing);
    field(environment.logicalProcessors.has_value(), "logicalProcessors", environment.missing);
    field(environment.totalPhysicalMemoryBytes.has_value(), "totalPhysicalMemoryBytes", environment.missing);
    check(!environment.processorBasis.empty(), "CPU normalization requires a declared processor-count basis.");
    check(!environment.resourceMethod.empty(), "Resource measurements require a declared method and peak scope.");
    for (const auto& reason : environment.missing) check(!reason.reason.empty(), "Missing environment values need reasons.");
    if (environment.logicalProcessors) check(*environment.logicalProcessors > 0, "A measured logical processor count must be positive.");
    if (environment.totalPhysicalMemoryBytes) check(*environment.totalPhysicalMemoryBytes > 0, "Measured system physical memory must be positive.");
#if defined(__linux__)
    utsname actual{};
    check(uname(&actual) == 0, "Independent Linux OS query must succeed.");
    check(environment.osName == actual.sysname && environment.architecture == actual.machine,
        "Linux identity must report the actual kernel system and machine.");
    check(environment.osVersion.starts_with(actual.release), "Linux version must retain the actual kernel release.");
    const auto processors = sysconf(_SC_NPROCESSORS_ONLN);
    check(processors > 0 && environment.logicalProcessors
        && *environment.logicalProcessors == static_cast<std::uint64_t>(processors),
        "CPU denominator must be the declared online system processor count.");
    const auto pages = sysconf(_SC_PHYS_PAGES);
    const auto pageSize = sysconf(_SC_PAGESIZE);
    check(pages > 0 && pageSize > 0 && environment.totalPhysicalMemoryBytes,
        "Independent Linux physical memory query must succeed.");
    check(*environment.totalPhysicalMemoryBytes == static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(pageSize),
        "Physical memory must use actual page units rather than a container or process budget.");
#elif defined(_WIN32)
    check(environment.osVersion.empty(), "Candidate Windows sampler must not infer Windows 11 from a compatibility version.");
#endif
    std::cout << "  os=" << environment.osName << " version=" << environment.osVersion
        << " architecture=" << environment.architecture << " logical_processors=" << shown(environment.logicalProcessors)
        << " physical_memory_bytes=" << shown(environment.totalPhysicalMemoryBytes) << '\n'
        << "  processor_basis=" << environment.processorBasis << '\n'
        << "  resource_method=" << environment.resourceMethod << '\n';
}

} // namespace

int main() {
    const std::array<std::pair<std::string_view, void(*)()>, 4> tests{{
        {"per-field missing values and private-commit scope", missingContract},
        {"cumulative CPU monotonicity and independent native units", cpuMonotonicAndUnits},
        {"touched resident allocation and process-lifetime peak", residentAllocationAndLifetimePeak},
        {"actual environment and declared CPU normalization basis", environmentAndDenominator},
    }};
    unsigned failed = 0;
    for (const auto& [name, run] : tests) {
        try { run(); std::cout << "[PASS] " << name << '\n'; }
        catch (const std::exception& error) { ++failed; std::cerr << "[FAIL] " << name << ": " << error.what() << '\n'; }
    }
    std::cout << "Process metrics test groups: " << tests.size() - failed << " passed, " << failed << " failed; " << checks << " checks.\n";
    return failed == 0 ? 0 : 1;
}
