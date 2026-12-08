#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace acgv::testmedia {

enum class AdversarialTimelineKind { ReversedMatroska, MissingLacedMatroska, Mpeg2Elementary, Mpeg4Elementary };

struct AdversarialTimelineFixture {
    std::filesystem::path path;
    AdversarialTimelineKind kind;
    std::size_t authoredFrameCount{6};
    std::vector<std::int64_t> expectedPtsMilliseconds{}; // Matroska only.
    std::vector<std::optional<std::int64_t>> expectedFramePtsMilliseconds{};
    std::optional<std::filesystem::path> unmodifiedControl{};
    std::vector<std::uint64_t> changedFileOffsets{};
    bool codedPacketBytesUnchanged{false};
    std::uint64_t crcElementsInMutatedAncestors{0};
};

struct AdversarialPacketObservation {
    std::optional<std::int64_t> pts;
    std::optional<std::int64_t> dts;
    std::int64_t position;
    std::int32_t size;
    bool key;
};

struct AdversarialFrameObservation {
    std::optional<std::int64_t> originalPts;
    std::optional<std::int64_t> bestEffortPts;
    std::optional<std::int64_t> packetDts;
    std::string pixelFormat;
    std::uint8_t pixelId;
    bool allPixelsMatchAuthoringTruth;
    bool corrupt;
};

struct AdversarialTimelineInspection {
    std::string formatName;
    std::string codecName;
    std::int32_t timeBaseNum;
    std::int32_t timeBaseDen;
    bool generatedPtsRequested;
    std::vector<AdversarialPacketObservation> packets;
    std::vector<AdversarialFrameObservation> frames;
};

// Makes a CRC-free Matroska copy using the C API, then changes only the signed
// timestamp field of one non-key SimpleBlock. Every coded packet is compared
// byte-for-byte with the unmodified copy; no coded payload is patched.
[[nodiscard]] AdversarialTimelineFixture writeReversedPtsFixture(
    const std::filesystem::path& path, std::int64_t thirdFramePtsMilliseconds = 1020);

// The third frame is at 900ms, earlier than the first 1000ms frame. Unlike the
// original 1020ms reversal, this proves that the first observed frame need not
// be the minimum presentation time. Coded pictures and their order survive.
[[nodiscard]] AdversarialTimelineFixture writeEarlierThanFirstPtsFixture(const std::filesystem::path& path);

// Repackages adjacent, unmodified FFV1 pictures in a valid Xiph lace. The track
// permits lacing and omits optional DefaultDuration; no BlockDuration is
// supplied. Independent decoding must establish any genuinely missing PTS.
[[nodiscard]] AdversarialTimelineFixture writeMissingPtsFixture(const std::filesystem::path& path);

// Native encoder + raw elementary-stream muxer. Actual timestamp absence or
// parser reconstruction must be established by the independent inspector.
// Raw ES is outside the product's current MP4/Matroska input whitelist.
[[nodiscard]] AdversarialTimelineFixture writeElementaryTimelineFixture(
    const std::filesystem::path& path, AdversarialTimelineKind kind);

// Direct, unmodified FFmpeg demux/CPU-decode results. It does not erase packet
// timestamps, force AVFMT_FLAG_GENPTS, replace frame fields, or call production
// media/index code. All pixel planes are checked against authoring truth.
[[nodiscard]] AdversarialTimelineInspection inspectAdversarialTimeline(
    const AdversarialTimelineFixture& fixture);

} // namespace acgv::testmedia
