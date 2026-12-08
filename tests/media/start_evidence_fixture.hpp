#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace acgv::testmedia {

struct PcmStartSpec {
    std::int64_t startMilliseconds{1000};
    std::int32_t sampleRate{48000};
    std::int32_t samplesPerPacket{96};
    std::uint32_t packetCount{4};
    // Per-block leading discard. The writer emits a same-width positive
    // DiscardPadding with the C API, then changes only its signed payload to
    // negative. CRC writing is disabled; element/file lengths stay unchanged.
    std::vector<std::uint32_t> leadingSkips{};
    std::vector<std::uint32_t> trailingSkips{};
    std::int32_t initialPadding{0};
    bool pcm24{false};
};

struct InspectedPcmPacket {
    std::optional<std::int64_t> pts;
    std::uint32_t leadingSkip;
    std::uint32_t trailingSkip;
    std::int64_t position{-1};
};

struct InspectedPcmFrame {
    std::optional<std::int64_t> pts;
    std::optional<std::int64_t> bestEffortPts;
    std::uint32_t leadingSkip;
    std::uint32_t trailingSkip;
    std::vector<std::int16_t> samples;
};

struct InspectedPcm {
    std::int32_t timeBaseNum;
    std::int32_t timeBaseDen;
    std::int32_t sampleRate;
    std::int32_t initialPadding;
    std::vector<InspectedPcmPacket> packets;
    std::vector<InspectedPcmFrame> frames;
    bool drainedEof;
};

[[nodiscard]] std::int16_t pcmMarker(std::uint32_t absoluteSample) noexcept;
void writePcmStartFixture(const std::filesystem::path& path, const PcmStartSpec& specification = {});
// One legal BlockGroup with two fixed laces of 96 mono PCM samples each.
// DiscardPadding belongs to the whole 192-sample Block; it is not per lace.
// Both counts are limited to 0..96 and cannot be nonzero simultaneously.
// The explicitly silent padding and all remaining pcmMarker samples are
// authored before remuxing; only the container grouping is rewritten.
void writeLacedPcmStartFixture(const std::filesystem::path& path,
    std::uint32_t leadingSkip = 96, std::uint32_t trailingSkip = 0);
// Uses only direct FFmpeg C API; no production reader/evidence helpers.
[[nodiscard]] InspectedPcm inspectPcmStartFixture(const std::filesystem::path& path, bool manualSkip);

// One unlaced 192-sample PCM Block, TimestampScale=1 ns, original PTS=1e9,
// and 17 leading samples. Independent authoring truth is 1 + 17/48000 s.
void writeNanosecondPcmStartFixture(const std::filesystem::path& path);

} // namespace acgv::testmedia
