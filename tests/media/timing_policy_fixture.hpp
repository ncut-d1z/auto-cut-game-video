#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace acgv::testmedia {

inline constexpr std::size_t timingPolicyBlockCount = 4;
inline constexpr std::size_t timingPolicySamplesPerBlock = 96;

struct TimingPolicySpec {
    std::int32_t sampleRate{48000};
    std::uint64_t timestampScaleNs{1000000};
    std::uint64_t codecDelayNs{0};
    // Authored signed nanoseconds, written directly on the first BlockGroup.
    // Negative is leading padding; positive is trailing padding. Explicit zero
    // is preserved. No other BlockGroup receives a DiscardPadding element.
    std::int64_t discardPaddingNs{0};
    // Explicit negative-test opt-in. Padding longer than the actual Block is
    // unsupported timing metadata, not a valid priming/presentation example.
    // The sample payload remains valid and authored silence is capped at 96.
    bool allowOversizedPadding{false};
};

struct TimingPolicyFixture {
    std::filesystem::path path;
    TimingPolicySpec authored;
    // The first raw container Block starts at 1s, before any CodecDelay. Later
    // starts are authored on the selected tick grid with nearest rounding.
    // Thus 50kHz/1ms is deliberately not a proof of gapless PCM timestamps.
    std::array<std::uint64_t, timingPolicyBlockCount> authoredBlockTimestampTicks{};
    std::array<std::array<std::int16_t, timingPolicySamplesPerBlock>, timingPolicyBlockCount> authoredSamples{};
    // Enough first-Block samples are zero to cover the authored padding time;
    // all other samples carry independent per-sample markers. This count uses
    // an authoring ceiling, not FFmpeg's observed skip-sample rounding.
    std::uint32_t authoredSilenceSamplesFirstBlock{};
};

struct RawTimingPolicyBlock {
    std::uint64_t trackNumber{};
    std::uint64_t clusterTimestampTicks{};
    std::int16_t relativeTimestampTicks{};
    std::uint8_t flags{};
    std::int64_t blockPosition{-1}; // Physical TrackNumber VINT position.
    std::optional<std::int64_t> discardPaddingNs{};
    std::vector<std::uint8_t> payload{};
};

struct RawTimingPolicyInspection {
    bool finiteSegment{false};
    std::uint64_t timestampScaleNs{};
    std::uint64_t trackNumber{};
    std::uint64_t trackUid{};
    std::string codecId{};
    std::int32_t sampleRate{};
    std::uint64_t channels{};
    std::uint64_t bitDepth{};
    bool flagLacing{false};
    std::optional<std::uint64_t> codecDelayNs{};
    std::vector<RawTimingPolicyBlock> blocks{};
};

struct TimingSkipObservation {
    bool present{false};
    std::size_t byteCount{};
    std::uint32_t leading{};
    std::uint32_t trailing{};
    std::uint8_t leadingReason{};
    std::uint8_t trailingReason{};
};

struct TimingPacketObservation {
    std::optional<std::int64_t> pts{};
    std::optional<std::int64_t> dts{};
    std::int64_t duration{};
    std::int64_t position{-1};
    TimingSkipObservation skip{};
    std::vector<std::uint8_t> payload{};
};

struct TimingFrameObservation {
    std::optional<std::int64_t> pts{};
    std::optional<std::int64_t> bestEffortPts{};
    std::int32_t timeBaseNum{};
    std::int32_t timeBaseDen{};
    std::int32_t sampleRate{};
    TimingSkipObservation skip{};
    std::vector<std::int16_t> samples{};
};

struct TimingPolicyDecodeInspection {
    std::string formatName{};
    std::string codecName{};
    std::int32_t timeBaseNum{};
    std::int32_t timeBaseDen{};
    std::int32_t sampleRate{};
    std::int32_t initialPadding{};
    std::int32_t trailingPadding{};
    std::int32_t seekPreroll{};
    std::int32_t decoderDelay{};
    bool manualSkip{false};
    std::vector<TimingPacketObservation> packets{};
    std::vector<TimingFrameObservation> frames{};
    bool demuxEof{false};
    bool drainedEof{false};
    bool sourceBytesUnchanged{false};
};

// Small, finite, CRC-free Matroska with four unlaced 96-sample mono S16 PCM
// BlockGroups. Raw CodecDelay/DiscardPadding values are direct EBML inputs,
// never reconstructed from FFmpeg's rounded sample fields. No production
// parser, collector, reader or timeline code participates in authoring truth.
// Supported authoring bounds: rate 8k..192k, scale 1ns or 1ms, delay <=1s,
// and absolute first-Block padding no longer than its 96 samples. The explicit
// allowOversizedPadding stress option relaxes only that last bound and keeps
// checked sample arithmetic; such fixtures must be labelled unsupported.
[[nodiscard]] TimingPolicyFixture writeTimingPolicyFixture(
    const std::filesystem::path& path, const TimingPolicySpec& specification = {});

// Independent byte-level walk of the on-disk fixture. Reports original signed
// padding even when the pinned FFmpeg demuxer rounds it to zero samples.
[[nodiscard]] RawTimingPolicyInspection inspectTimingPolicyContainer(const std::filesystem::path& path);

// Direct FFmpeg C API demux/decode, with true EOF + drain and unchanged-source
// checks. Both manual and automatic skip modes retain all actual observations;
// neither mode replaces any PTS, sample or padding value with authoring truth.
[[nodiscard]] TimingPolicyDecodeInspection inspectTimingPolicyFfmpeg(
    const std::filesystem::path& path, bool manualSkip = true);

} // namespace acgv::testmedia
