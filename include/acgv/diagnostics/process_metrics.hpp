#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace acgv::diagnostics {

struct MissingMetric {
    std::string metric;
    std::string reason;
};

struct ProcessMetrics {
    // Cumulative CPU time for this process's threads, excluding child processes.
    // Zero can be a valid measured value. Failure is null with a missing reason.
    std::optional<std::uint64_t> userCpuNanoseconds{};
    std::optional<std::uint64_t> kernelCpuNanoseconds{};
    std::optional<std::uint64_t> workingSetBytes{};
    // OS process-lifetime high-water mark, never a peak for one benchmark run.
    // Values come from separate OS reads; the snapshot is not atomic.
    std::optional<std::uint64_t> peakWorkingSetBytes{};
    // Windows PrivateUsage (private committed bytes). Linux leaves this null;
    // VmSize, RSS and resident private pages are not substituted for this metric.
    std::optional<std::uint64_t> privateBytes{};
    std::vector<MissingMetric> missing{};
};

struct ProcessEnvironment {
    // Unavailable string fields are empty and carry a missing reason too.
    std::string osName{};
    std::string osVersion{};
    std::string cpuModel{};
    std::string architecture{};
    std::string processorBasis{};
    std::string resourceMethod{};
    // Linux online logical CPUs / Windows active CPUs in all processor groups.
    // This is a declared system denominator, not affinity or container quota.
    std::optional<std::uint32_t> logicalProcessors{};
    // System-reported physical memory, not a process or container memory limit.
    std::optional<std::uint64_t> totalPhysicalMemoryBytes{};
    std::vector<MissingMetric> missing{};
};

// Read-only, independent samples. OS/parse/range failures affect only their
// fields and include reasons; no failure is silently represented as zero.
// Normal C++ allocation failures may propagate to the caller.
[[nodiscard]] ProcessMetrics sampleProcessMetrics();
[[nodiscard]] ProcessEnvironment processEnvironment();

} // namespace acgv::diagnostics
