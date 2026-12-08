#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace acgv::testmedia {

struct TimelineFixture {
    std::filesystem::path path;
    std::int32_t timeBaseNum;
    std::int32_t timeBaseDen;
    // Authoring intent, rescaled only to the muxer's actual stream time base.
    // A muxer may reject or replace missing/nonmonotonic values. The separate
    // inspector below must establish which anomalies really reached the file.
    std::vector<std::optional<std::int64_t>> authoredPts;
};

struct InspectedTimelineFrame {
    std::optional<std::int64_t> originalPts;
    std::optional<std::int64_t> bestEffortPts;
    std::uint8_t firstBgrByte;
};

struct InspectedTimeline {
    std::int32_t timeBaseNum;
    std::int32_t timeBaseDen;
    std::vector<std::optional<std::int64_t>> packetPts;
    std::vector<InspectedTimelineFrame> frames;
};

// Reuses the lossless FFV1 authoring pattern, then remuxes through the C API
// with the explicitly requested packet timestamps. No CLI is involved.
// Muxer rejection is an exception, never a skipped/passed anomaly test.
[[nodiscard]] TimelineFixture writeTimelineFixture(const std::filesystem::path& path,
    const std::vector<std::optional<std::int64_t>>& ptsMilliseconds);

// Direct FFmpeg demux+CPU decode, independent of production media/index code.
[[nodiscard]] InspectedTimeline inspectTimelineFixture(const std::filesystem::path& path);

} // namespace acgv::testmedia
