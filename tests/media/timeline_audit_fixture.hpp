#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace acgv::testmedia {

struct TimelineAuditPcmSpec {
    std::vector<std::int64_t> ptsTicks{1000, 1002, 1004, 1006};
    std::int32_t sampleRate{48000};
    std::int32_t samplesPerPacket{96};
    // Signed Matroska nanoseconds: negative discards leading samples, positive
    // discards trailing samples. Counts must author an exact integral sample.
    // Entries omitted from this vector author no padding declaration.
    std::vector<std::int64_t> discardPaddingNs{};
    std::uint64_t trackNumber{17};
    // Optional raw whole-Block duration, including samples later discarded.
    // Deliberately contradictory declarations remain valid fixture inputs.
    std::optional<std::uint64_t> blockDurationTicks{};
};

struct TimelineAuditSpec {
    std::uint64_t timestampScaleNs{1'000'000};
    std::array<std::int64_t, 6> videoPtsTicks{1000, 1040, 1080, 1120, 1160, 1200};
    std::optional<std::uint64_t> lastVideoDurationTicks{75};
    std::uint64_t videoTrackNumber{9};
    std::vector<TimelineAuditPcmSpec> audio{
        {}, {{950, 952, 954, 956}, 48000, 96, {}, 31}};
    // Pressure variant: violates the recommended Timestamp-before-Block order
    // and demonstrates that decoded timestamps require raw correspondence.
    bool timestampAfterBlocks{false};
};

struct TimelineAuditFixture {
    std::filesystem::path path;
    TimelineAuditSpec specification;
    std::filesystem::path videoSeedPath;
    std::vector<std::vector<std::uint8_t>> videoPayloads;
    // audio stream ordinal -> packet -> signed 16-bit mono samples.
    std::vector<std::vector<std::vector<std::int16_t>>> audioSamples;
};

struct TimelineAuditRawBlock {
    std::uint64_t trackNumber{};
    std::int64_t startTicks{};
    std::uint64_t blockOffset{};
    std::uint64_t packetPosition{};
    std::uint8_t flags{};
    std::optional<std::uint64_t> durationTicks{};
    std::optional<std::int64_t> discardPaddingNs{};
    std::vector<std::uint8_t> payload;
};

struct TimelineAuditRawTrack {
    std::uint64_t number{};
    std::uint64_t type{};
    std::string codecId;
    std::optional<std::int32_t> sampleRate;
    std::optional<std::uint64_t> channels;
    std::optional<std::uint64_t> bitDepth;
};

struct TimelineAuditRawInspection {
    bool finiteSegment{false};
    std::uint64_t timestampScaleNs{};
    std::vector<TimelineAuditRawTrack> tracks;
    std::vector<TimelineAuditRawBlock> blocks;
};

struct TimelineAuditPacketObservation {
    std::int32_t streamIndex{};
    std::optional<std::int64_t> pts;
    std::int64_t duration{};
    std::int64_t position{-1};
    std::uint32_t leadingSkip{};
    std::uint32_t trailingSkip{};
    std::vector<std::uint8_t> payload;
};

struct TimelineAuditFrameObservation {
    std::optional<std::int64_t> pts;
    std::optional<std::int64_t> bestEffortPts;
    std::int64_t duration{};
    std::uint32_t leadingSkip{};
    std::uint32_t trailingSkip{};
    std::int32_t sampleRate{};
    std::vector<std::int16_t> samples;
    bool allPixelsMatchAuthoringTruth{false};
    std::uint64_t pixelBytesChecked{};
    bool corrupt{false};
};

struct TimelineAuditStreamObservation {
    std::int32_t streamIndex{};
    std::string codecName;
    std::int32_t timeBaseNum{};
    std::int32_t timeBaseDen{};
    std::vector<TimelineAuditFrameObservation> frames;
    bool drainedEof{false};
};

struct TimelineAuditDecodeInspection {
    std::vector<TimelineAuditPacketObservation> packets;
    std::vector<TimelineAuditStreamObservation> streams;
    bool demuxEof{false};
    bool sourceBytesUnchanged{false};
    bool allPayloadsMatch{false};
};

// Reuses known all-key FFV1 payloads, then authors finite Matroska with one
// video and the requested mono PCM tracks, unusual TrackNumbers and one Block
// per Cluster. Physical order is video[i], audio0[i], audio1[i], ...; raw times
// may repeat or reverse. No CRC, Cues or stale seek offsets are retained.
[[nodiscard]] TimelineAuditFixture writeTimelineAuditFixture(
    const std::filesystem::path& path, const TimelineAuditSpec& specification = {});

// Independent small-fixture byte walk and direct FFmpeg C API inspection.
// Neither path uses the production native parser, reader, index or collector.
// All audio decoders use manual skip so raw samples remain observable.
[[nodiscard]] TimelineAuditRawInspection inspectTimelineAuditContainer(const std::filesystem::path& path);
[[nodiscard]] TimelineAuditDecodeInspection inspectTimelineAuditFfmpeg(const TimelineAuditFixture& fixture);

} // namespace acgv::testmedia
