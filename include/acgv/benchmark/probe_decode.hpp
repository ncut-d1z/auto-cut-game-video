#pragma once

#include "acgv/core/result.hpp"
#include "acgv/media/probe.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <stop_token>
#include <string>

namespace acgv::benchmark {

struct ProbeDecodeOptions {
    std::filesystem::path input;
    // Must not already exist. Its parent must exist. Failed batches are retained.
    std::filesystem::path outputDirectory;
    std::uint32_t warmupRuns{1};
    std::uint32_t measuredRuns{5};
    std::uint32_t sampleIntervalMs{200};
    media::ReaderOptions reader{};
};

// UTF-8 argument strings excluding argv[0], beginning with "probe-decode".
// POSIX native path bytes are retained; Windows main converts its wide argv to UTF-8.
[[nodiscard]] Result<ProbeDecodeOptions> parseProbeDecodeArguments(
    std::span<const std::string> arguments);

// Runs the production probe and sequential CPU BGR reader to actual EOF for each
// repetition. Writes batch.json, run-NNNN.json and run-NNNN.resources.jsonl.
// Any failed/cancelled run or postflight source mismatch makes the batch fail.
// Input hashing and report serialization are outside the measured workload;
// sampling and its JSONL IO are included in process CPU and measurement wall.
[[nodiscard]] Status runProbeDecodeBenchmark(const ProbeDecodeOptions& options,
    std::stop_token stop = {});

[[nodiscard]] std::string probeDecodeUsage();

} // namespace acgv::benchmark
