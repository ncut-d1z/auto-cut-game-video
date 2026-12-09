#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace acgv::testmedia {

inline constexpr std::size_t endBoundaryFrameCount = 6;

struct EndBoundarySpec {
    std::uint64_t timestampScaleNs{1'000'000};
    // Independent raw authoring values. Each unlaced frame has its own Cluster,
    // so nanosecond starts do not overflow the signed 16-bit Block offset.
    std::array<std::int64_t, endBoundaryFrameCount> ptsTicks{1000, 1040, 1080, 1120, 1160, 1200};
    // Written as an original unsigned EBML integer, including zero/oversized
    // negative-test values. It is not derived from FFmpeg packet/frame fields.
    std::optional<std::uint64_t> lastBlockDurationTicks{75};
    // Optional earlier declaration used to expose overlap/contradiction with
    // the immediately following displayed frame's independently authored PTS.
    std::optional<std::uint64_t> firstBlockDurationTicks{};
    std::optional<std::uint64_t> defaultDurationNs{40'000'000};
    std::optional<double> segmentDurationTicks{1240.0};
    bool laceLastTwo{false};
    bool timestampAfterBlocks{false};
    // Deliberately differs from FFmpeg stream index + 1 in the ordinary fixture.
    std::uint64_t trackNumber{9};
};

struct EndBoundaryFixture {
    std::filesystem::path path;
    EndBoundarySpec specification;
    std::filesystem::path seedPath;
    std::vector<std::vector<std::uint8_t>> codedPayloads;
};

struct EndBoundaryRawBlock {
    std::uint64_t trackNumber{};
    std::uint64_t clusterTimestampTicks{};
    std::int16_t relativeTimestampTicks{};
    std::uint8_t flags{};
    bool simple{false};
    std::uint64_t blockPosition{}; // Physical TrackNumber VINT position.
    std::optional<std::uint64_t> durationTicks{};
    std::vector<std::vector<std::uint8_t>> payloads{};
};

struct EndBoundaryRawInspection {
    bool finiteSegment{false};
    std::uint64_t timestampScaleNs{};
    std::uint64_t trackNumber{};
    std::string codecId{};
    bool flagLacing{false};
    std::optional<std::uint64_t> defaultDurationNs{};
    std::optional<double> segmentDurationTicks{};
    std::vector<EndBoundaryRawBlock> blocks{};
};

struct EndBoundaryPacketObservation {
    std::optional<std::int64_t> pts{};
    std::optional<std::int64_t> dts{};
    std::int64_t duration{};
    std::int64_t position{-1};
    bool key{false};
    std::vector<std::uint8_t> payload{};
};

struct EndBoundaryFrameObservation {
    std::optional<std::int64_t> pts{};
    std::optional<std::int64_t> bestEffortPts{};
    std::int64_t duration{};
    std::int32_t timeBaseNum{};
    std::int32_t timeBaseDen{};
    std::string pixelFormat{};
    bool allPixelsMatchAuthoringTruth{false};
    std::uint64_t pixelBytesChecked{};
    bool corrupt{false};
};

struct EndBoundaryDecodeInspection {
    std::string formatName{};
    std::string codecName{};
    std::int32_t timeBaseNum{};
    std::int32_t timeBaseDen{};
    std::vector<EndBoundaryPacketObservation> packets{};
    std::vector<EndBoundaryFrameObservation> frames{};
    bool demuxEof{false};
    bool drainedEof{false};
    bool sourceBytesUnchanged{false};
    bool codedPayloadsMatch{false};
};

// Reuses the existing FFmpeg author solely for six independently identifiable,
// all-key FFV1 BGR pictures. Rebuilds finite raw EBML with the specified timing,
// no stale seek offsets or CRC, and a final BlockGroup containing BlockDuration.
// Missing/zero/oversized durations and lacing are explicit negative variants.
[[nodiscard]] EndBoundaryFixture writeEndBoundaryFixture(
    const std::filesystem::path& path, const EndBoundarySpec& specification = {});

// Independent small-fixture byte walk; no production parser/reader participates.
[[nodiscard]] EndBoundaryRawInspection inspectEndBoundaryContainer(const std::filesystem::path& path);

// Direct FFmpeg C API observations, complete known-pixel comparison, true EOF
// and drain, unchanged source bytes, and payload comparison against the seed.
// Unsupported extreme inputs may throw their actual demux/decode error; the
// caller records that outcome rather than replacing it with authoring truth.
[[nodiscard]] EndBoundaryDecodeInspection inspectEndBoundaryFfmpeg(const EndBoundaryFixture& fixture);

} // namespace acgv::testmedia
