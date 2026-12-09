#include "acgv/diagnostics/process_metrics.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <limits>
#include <memory>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace acgv::diagnostics {
namespace {

void missing(std::vector<MissingMetric>& target, const char* name, const std::string& reason) {
    target.push_back({name, reason});
}

#if defined(_WIN32) || defined(__linux__)
std::optional<std::uint64_t> product(std::uint64_t value, std::uint64_t scale) noexcept {
    if (scale != 0 && value > std::numeric_limits<std::uint64_t>::max() / scale) return {};
    return value * scale;
}
#endif

#if defined(_WIN32)

std::string windowsFailure(const char* operation, DWORD code) {
    return std::string{operation} + " failed (Win32 error " + std::to_string(code) + ").";
}

void fileTime(std::optional<std::uint64_t>& output, std::vector<MissingMetric>& reasons,
    const char* name, const FILETIME& time) {
    const auto ticks = (static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
    output = product(ticks, 100);
    if (!output) missing(reasons, name, "Cumulative 100-nanosecond FILETIME exceeds the nanosecond integer range.");
}

void cpuModel(ProcessEnvironment& environment) {
    std::array<wchar_t, 512> value{};
    DWORD bytes = static_cast<DWORD>(sizeof(value));
    const auto result = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
        RRF_RT_REG_SZ, nullptr, value.data(), &bytes);
    if (result != ERROR_SUCCESS) {
        missing(environment.missing, "cpuModel", "Processor 0 registry model is unavailable (Win32 status " + std::to_string(result) + ").");
        return;
    }
    if (bytes < sizeof(wchar_t) || bytes > sizeof(value) || bytes % sizeof(wchar_t) != 0) {
        missing(environment.missing, "cpuModel", "Processor 0 registry model has an invalid bounded UTF-16 extent.");
        return;
    }
    const auto characters = bytes / sizeof(wchar_t);
    if (value[characters - 1] != L'\0' || characters == 1) {
        missing(environment.missing, "cpuModel", "Processor 0 registry model is empty or not terminated.");
        return;
    }
    const auto length = static_cast<int>(characters - 1);
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        missing(environment.missing, "cpuModel", windowsFailure("Converting the processor model to UTF-8", GetLastError()));
        return;
    }
    std::string converted(static_cast<std::size_t>(needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length,
        converted.data(), needed, nullptr, nullptr) != needed) {
        missing(environment.missing, "cpuModel", windowsFailure("Converting the processor model to UTF-8", GetLastError()));
        return;
    }
    environment.cpuModel = "Processor 0: " + converted;
}

#elif defined(__linux__)

struct FileCloser {
    void operator()(std::FILE* file) const noexcept { if (file != nullptr) std::fclose(file); }
};

std::string linuxFailure(const char* operation, int code) {
    return std::string{operation} + " failed (errno " + std::to_string(code) + ").";
}

void cpuTime(std::optional<std::uint64_t>& output, std::vector<MissingMetric>& reasons,
    const char* name, const timeval& time) {
    if (time.tv_sec < 0 || time.tv_usec < 0 || time.tv_usec >= 1'000'000) {
        missing(reasons, name, "getrusage returned an invalid nonnegative seconds/microseconds CPU time.");
        return;
    }
    const auto seconds = product(static_cast<std::uint64_t>(time.tv_sec), 1'000'000'000);
    const auto fraction = static_cast<std::uint64_t>(time.tv_usec) * 1'000;
    if (!seconds || fraction > std::numeric_limits<std::uint64_t>::max() - *seconds) {
        missing(reasons, name, "getrusage CPU time exceeds the nanosecond integer range.");
        return;
    }
    output = *seconds + fraction;
}

std::string_view trim(std::string_view text) noexcept {
    constexpr std::string_view whitespace = " \t\r\n";
    const auto begin = text.find_first_not_of(whitespace);
    if (begin == std::string_view::npos) return {};
    const auto end = text.find_last_not_of(whitespace);
    return text.substr(begin, end - begin + 1);
}

// Reads one bounded procfs line. Long/truncated lines are rejected instead of
// accepting a valid-looking numeric prefix. No caller-supplied path is opened.
std::optional<std::string> firstLine(const char* path, std::string& reason) {
    errno = 0;
    std::unique_ptr<std::FILE, FileCloser> file{std::fopen(path, "r")};
    if (!file) { reason = linuxFailure(path, errno); return {}; }
    std::array<char, 1024> line{};
    if (std::fgets(line.data(), static_cast<int>(line.size()), file.get()) == nullptr) {
        reason = std::string{path} + " is unreadable or empty.";
        return {};
    }
    std::string result{line.data()};
    if (std::ferror(file.get()) != 0 || (result.find('\n') == std::string::npos && !std::feof(file.get()))) {
        reason = std::string{path} + " exceeds the bounded line size or has an IO error.";
        return {};
    }
    return result;
}

void residentMemory(ProcessMetrics& metrics) {
    std::string reason;
    const auto line = firstLine("/proc/self/statm", reason);
    if (!line) { missing(metrics.missing, "workingSetBytes", reason); return; }
    auto remaining = trim(*line);
    std::array<std::uint64_t, 7> values{};
    for (auto& value : values) {
        const auto end = remaining.find_first_of(" \t\r\n");
        const auto word = remaining.substr(0, end);
        if (word.empty()) {
            missing(metrics.missing, "workingSetBytes", "/proc/self/statm is missing an integer field.");
            return;
        }
        const auto parsed = std::from_chars(word.data(), word.data() + word.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != word.data() + word.size()) {
            missing(metrics.missing, "workingSetBytes", "/proc/self/statm has an invalid or overflowing integer field.");
            return;
        }
        remaining = end == std::string_view::npos ? std::string_view{} : trim(remaining.substr(end));
    }
    if (!remaining.empty()) {
        missing(metrics.missing, "workingSetBytes", "/proc/self/statm has an unsupported additional field.");
        return;
    }
    errno = 0;
    const auto pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) {
        missing(metrics.missing, "workingSetBytes", linuxFailure("sysconf(_SC_PAGESIZE)", errno));
        return;
    }
    metrics.workingSetBytes = product(values[1], static_cast<std::uint64_t>(pageSize));
    if (!metrics.workingSetBytes) missing(metrics.missing, "workingSetBytes", "Resident pages exceed the byte integer range.");
}

void cpuModel(ProcessEnvironment& environment) {
    errno = 0;
    std::unique_ptr<std::FILE, FileCloser> file{std::fopen("/proc/cpuinfo", "r")};
    if (!file) { missing(environment.missing, "cpuModel", linuxFailure("Opening /proc/cpuinfo", errno)); return; }
    std::array<char, 4096> line{};
    std::size_t bytes = 0;
    while (std::fgets(line.data(), static_cast<int>(line.size()), file.get()) != nullptr) {
        const std::string_view text{line.data()};
        bytes += text.size();
        if (bytes > 64U * 1024U || (text.find('\n') == std::string_view::npos && !std::feof(file.get()))) break;
        const auto separator = text.find(':');
        if (separator == std::string_view::npos) continue;
        const auto key = trim(text.substr(0, separator));
        const auto value = trim(text.substr(separator + 1));
        if ((key == "model name" || key == "Hardware" || key == "Processor") && !value.empty()) {
            environment.cpuModel = "First /proc/cpuinfo " + std::string{key} + ": " + std::string{value};
            return;
        }
    }
    missing(environment.missing, "cpuModel", "No complete CPU model field was available in the first 64 KiB of /proc/cpuinfo.");
}

#endif

} // namespace

ProcessMetrics sampleProcessMetrics() {
    ProcessMetrics metrics;
#if defined(_WIN32)
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) {
        fileTime(metrics.userCpuNanoseconds, metrics.missing, "userCpuNanoseconds", user);
        fileTime(metrics.kernelCpuNanoseconds, metrics.missing, "kernelCpuNanoseconds", kernel);
    } else {
        const auto reason = windowsFailure("GetProcessTimes", GetLastError());
        missing(metrics.missing, "userCpuNanoseconds", reason);
        missing(metrics.missing, "kernelCpuNanoseconds", reason);
    }
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = static_cast<DWORD>(sizeof(memory));
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), memory.cb)) {
        static_assert(sizeof(SIZE_T) <= sizeof(std::uint64_t));
        metrics.workingSetBytes = static_cast<std::uint64_t>(memory.WorkingSetSize);
        metrics.peakWorkingSetBytes = static_cast<std::uint64_t>(memory.PeakWorkingSetSize);
        metrics.privateBytes = static_cast<std::uint64_t>(memory.PrivateUsage);
    } else {
        const auto reason = windowsFailure("GetProcessMemoryInfo", GetLastError());
        missing(metrics.missing, "workingSetBytes", reason);
        missing(metrics.missing, "peakWorkingSetBytes", reason);
        missing(metrics.missing, "privateBytes", reason);
    }
#elif defined(__linux__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        cpuTime(metrics.userCpuNanoseconds, metrics.missing, "userCpuNanoseconds", usage.ru_utime);
        cpuTime(metrics.kernelCpuNanoseconds, metrics.missing, "kernelCpuNanoseconds", usage.ru_stime);
        if (usage.ru_maxrss < 0) missing(metrics.missing, "peakWorkingSetBytes", "getrusage returned a negative process-lifetime peak RSS.");
        else {
            metrics.peakWorkingSetBytes = product(static_cast<std::uint64_t>(usage.ru_maxrss), 1024);
            if (!metrics.peakWorkingSetBytes) missing(metrics.missing, "peakWorkingSetBytes", "Process-lifetime peak RSS exceeds the byte integer range.");
        }
    } else {
        const auto reason = linuxFailure("getrusage(RUSAGE_SELF)", errno);
        missing(metrics.missing, "userCpuNanoseconds", reason);
        missing(metrics.missing, "kernelCpuNanoseconds", reason);
        missing(metrics.missing, "peakWorkingSetBytes", reason);
    }
    residentMemory(metrics);
    missing(metrics.missing, "privateBytes", "Linux backend does not measure Windows-equivalent private committed bytes; VmSize/RSS are not substitutes.");
#else
    for (const auto* name : {"userCpuNanoseconds", "kernelCpuNanoseconds", "workingSetBytes", "peakWorkingSetBytes", "privateBytes"}) {
        missing(metrics.missing, name, "Process resource sampling is not implemented for this platform.");
    }
#endif
    return metrics;
}

ProcessEnvironment processEnvironment() {
    ProcessEnvironment environment;
#if defined(_WIN32)
    environment.osName = "Windows";
    missing(environment.missing, "osVersion", "This sampler does not establish a manifest-independent Windows release/build; use the native environment inventory.");
    SYSTEM_INFO system{};
    GetNativeSystemInfo(&system);
    switch (system.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: environment.architecture = "x86_64"; break;
    case PROCESSOR_ARCHITECTURE_INTEL: environment.architecture = "x86"; break;
    case PROCESSOR_ARCHITECTURE_ARM: environment.architecture = "arm"; break;
    case PROCESSOR_ARCHITECTURE_ARM64: environment.architecture = "arm64"; break;
    case PROCESSOR_ARCHITECTURE_IA64: environment.architecture = "ia64"; break;
    default: missing(environment.missing, "architecture", "GetNativeSystemInfo returned an unrecognized processor architecture."); break;
    }
    environment.processorBasis = "GetActiveProcessorCount(ALL_PROCESSOR_GROUPS): active logical system processors; not process affinity or job CPU quotas.";
    const auto processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (processors == 0) missing(environment.missing, "logicalProcessors", windowsFailure("GetActiveProcessorCount", GetLastError()));
    else environment.logicalProcessors = static_cast<std::uint32_t>(processors);
    MEMORYSTATUSEX memory{};
    memory.dwLength = static_cast<DWORD>(sizeof(memory));
    if (!GlobalMemoryStatusEx(&memory)) missing(environment.missing, "totalPhysicalMemoryBytes", windowsFailure("GlobalMemoryStatusEx", GetLastError()));
    else if (memory.ullTotalPhys == 0) missing(environment.missing, "totalPhysicalMemoryBytes", "GlobalMemoryStatusEx returned zero physical memory.");
    else environment.totalPhysicalMemoryBytes = memory.ullTotalPhys;
    cpuModel(environment);
    environment.resourceMethod = "GetProcessTimes (all process threads, cumulative 100 ns units converted to ns); GetProcessMemoryInfo (WorkingSetSize, process-lifetime PeakWorkingSetSize, PrivateUsage private commit); GlobalMemoryStatusEx system RAM. Separate reads, not an atomic snapshot. Windows implementation has not been validated on Windows 11.";
#elif defined(__linux__)
    utsname name{};
    if (uname(&name) == 0) {
        environment.osName = name.sysname;
        environment.osVersion = std::string{name.release} + " " + name.version;
        environment.architecture = name.machine;
    } else {
        const auto reason = linuxFailure("uname", errno);
        missing(environment.missing, "osName", reason);
        missing(environment.missing, "osVersion", reason);
        missing(environment.missing, "architecture", reason);
    }
    environment.processorBasis = "sysconf(_SC_NPROCESSORS_ONLN): online logical system processors; not process affinity or cgroup CPU quotas.";
    errno = 0;
    const auto processors = sysconf(_SC_NPROCESSORS_ONLN);
    if (processors <= 0) missing(environment.missing, "logicalProcessors", linuxFailure("sysconf(_SC_NPROCESSORS_ONLN)", errno));
    else if (static_cast<std::uint64_t>(processors) > std::numeric_limits<std::uint32_t>::max()) {
        missing(environment.missing, "logicalProcessors", "Online logical processor count exceeds the supported integer range.");
    } else environment.logicalProcessors = static_cast<std::uint32_t>(processors);
    errno = 0;
    const auto pages = sysconf(_SC_PHYS_PAGES);
    const int pagesError = errno;
    errno = 0;
    const auto pageSize = sysconf(_SC_PAGESIZE);
    const int sizeError = errno;
    if (pages <= 0) missing(environment.missing, "totalPhysicalMemoryBytes", linuxFailure("sysconf(_SC_PHYS_PAGES)", pagesError));
    else if (pageSize <= 0) missing(environment.missing, "totalPhysicalMemoryBytes", linuxFailure("sysconf(_SC_PAGESIZE)", sizeError));
    else {
        environment.totalPhysicalMemoryBytes = product(static_cast<std::uint64_t>(pages), static_cast<std::uint64_t>(pageSize));
        if (!environment.totalPhysicalMemoryBytes) missing(environment.missing, "totalPhysicalMemoryBytes", "System physical memory exceeds the byte integer range.");
    }
    cpuModel(environment);
    environment.resourceMethod = "getrusage(RUSAGE_SELF): all process threads, cumulative user/kernel microseconds converted to ns; ru_maxrss KiB converted to bytes is a process-lifetime peak. /proc/self/statm resident pages times sysconf(_SC_PAGESIZE) is approximate kernel RSS. Private committed bytes unavailable. sysconf physical pages gives system RAM, not cgroup limits. Separate reads, not an atomic snapshot.";
#else
    for (const auto* field : {"osName", "osVersion", "cpuModel", "architecture", "logicalProcessors", "totalPhysicalMemoryBytes"}) {
        missing(environment.missing, field, "Process environment queries are not implemented for this platform.");
    }
    environment.processorBasis = "Unavailable: no processor-count backend for this platform.";
    environment.resourceMethod = "Unavailable: no process-resource backend for this platform.";
#endif
    return environment;
}

} // namespace acgv::diagnostics
