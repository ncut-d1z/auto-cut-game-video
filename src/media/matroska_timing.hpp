#pragma once

#include "acgv/core/result.hpp"
#include "acgv/core/time.hpp"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>

namespace acgv::media::detail {

// Work limits for this optional evidence qualification pass, not limits on
// ordinary decoding. Bytes count actual native reads (including repeated
// headers and recurring-element comparisons), not skipped coded payloads.
inline constexpr std::uint64_t kMaxMatroskaTimingHeaders = 1'048'576;
inline constexpr std::uint64_t kMaxMatroskaTimingReadBytes = 64ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kMaxMatroskaTimingTracks = 4'096;

struct MatroskaTimingReport {
    // Conservative whole-source gates: one unqualified ordinary stream also
    // disables evidence for the other streams of its media type. A type with
    // no ordinary tracks is false. These flags only exclude the specific raw
    // clock/quantization risks inspected here; they do not prove an origin,
    // a first presentation, a final boundary, or the complete timeline.
    bool audioClockExact{false};
    bool videoClockExact{false};
    // The finite declaration traversal completed; not payload/CRC integrity.
    bool complete{false};
    bool budgetExhausted{false};
    std::uint64_t inspectedHeaders{0};
    std::uint64_t inspectedBytes{0};
    std::uint64_t ordinaryAudioTracks{0};
    std::uint64_t ordinaryVideoTracks{0};
    // First qualification limitation, from fixed implementation text.
    std::string reason{};
};

struct MatroskaVideoBlockTiming {
    // Ordinal counts raw video Blocks, not presumed decoded display frames.
    // The caller must establish the one-Block/one-frame correspondence.
    std::uint64_t ordinal{};
    std::uint64_t trackNumber{};
    // Offset of the A1 Block or A3 SimpleBlock element header, not AVPacket.pos.
    std::uint64_t physicalBlockOffset{};
    Timestamp start{0, {1, 1}};
    std::optional<Timestamp> explicitDuration{};
    bool unlaced{false};
};

using MatroskaVideoBlockVisitor = std::function<Status(const MatroskaVideoBlockTiming&)>;

struct MatroskaVideoTailReport {
    MatroskaTimingReport timing{};
    bool qualified{false};
    std::uint64_t videoBlockCount{};
    std::optional<Timestamp> lastStart{};
    std::optional<Timestamp> lastExplicitDuration{};
    std::optional<Timestamp> endExclusive{};
    std::optional<std::uint64_t> lastBlockOffset{};
    std::string reason{};
};

enum class MatroskaTimelineTrackType { Video, Audio };

struct MatroskaTimelineBlock {
    // Ordinal counts all ordinary A/V Blocks in physical order, including
    // Blocks that produce no valid samples after discarding padding.
    std::uint64_t ordinal{};
    std::uint64_t trackNumber{};
    MatroskaTimelineTrackType type{MatroskaTimelineTrackType::Video};
    std::uint64_t physicalBlockOffset{};
    // The first byte of the Block's TrackNumber VINT, matching AVPacket.pos
    // in the supported demuxer. Payload size excludes that VINT, time and flags.
    std::uint64_t packetPosition{};
    std::uint64_t payloadBytes{};
    Timestamp start{0, {1, 1}};
    std::optional<Timestamp> explicitDuration{};
    // Audio fields describe raw PCM S16LE, not decoder observations. Video
    // leaves them zero. The caller must check payload/sample correspondence.
    std::int32_t sampleRate{};
    std::int32_t channels{};
    std::uint32_t leadingDiscardSamples{};
    std::uint32_t trailingDiscardSamples{};
};

using MatroskaTimelineVisitor = std::function<Status(const MatroskaTimelineBlock&)>;

struct MatroskaTimelineReport {
    MatroskaTimingReport timing{};
    bool qualified{false};
    std::uint64_t blockCount{};
    std::string reason{};
};

// Internal, read-only qualification for an already identified Matroska/WebM
// ordinary file. The caller serializes access and verifies its native source
// snapshot before and after the call. No AVIO cache/state is changed.
//
// Supported clocks use one finite Segment, finite inspected descendants,
// TimestampScale in [1, INT32_MAX] nanoseconds, TrackTimestampScale exactly 1,
// and no nonzero raw CodecDelay/TrackOffset/SeekPreRoll. PCM audio additionally
// requires A_PCM/INT/LIT, 16-bit samples, an exact positive integer sampling
// frequency (the Matroska 8000-Hz default is recognized), and an equal output
// sampling frequency. Raw signed DiscardPadding is checked against the true
// TrackNumber's rate and the uint32 skip-samples range, before FFmpeg can round
// or narrow it into samples. Nonzero video padding, invisible/optionally
// discarded blocks, and negative absolute Block timestamps are unqualified
// presentation semantics. Cluster timestamps above 2^53 are outside the
// supported demuxer's exact integer conversion range. Negative times relative
// to a separately chosen origin are unaffected by this raw timestamp check.
//
// Unsupported/ambiguous declarations and work-budget exhaustion return a
// successful report with affected gates false; unknown traversal extent also
// leaves complete false. True allocation/IO/cancellation/malformed finite
// boundary failures are Errors. No duration field is promoted to a tail proof.
// The original stdio position is restored on every outcome; restore failure is
// IoError. Seeking may clear a preexisting FILE EOF indicator.
[[nodiscard]] Result<MatroskaTimingReport> inspectMatroskaTiming(
    std::FILE* borrowedFile, std::uint64_t physicalSize, std::stop_token stop = {});

// Additional opt-in evidence for a single ordinary video track. Reuses the
// parser, work budgets and position restoration above; the legacy inspection
// does not perform this extra pass or change its result/counters. A Cluster
// prepass resolves its Timestamp even when it follows the Blocks physically.
//
// Visits supported unlaced video Blocks in physical order without retaining a
// Block array. The last must have an explicit positive BlockDuration; track
// DefaultDuration and Info.Duration are never promoted to tail evidence.
// Lacing, reference/dependency declarations, ambiguous durations, unsupported
// presentation semantics and non-increasing raw starts prevent qualification.
// TimestampScale/1e9 is retained exactly with a reduced positive time base;
// stored durations and the final start+duration must fit signed 64-bit ticks.
//
// The visitor is required. Its Error is propagated unchanged, and partial
// visits never constitute proof: the caller must require qualified, validate
// native source identity, a supported codec, true decoder EOF and complete
// one-to-one correspondence with the actual display index before adoption.
// Audio tracks may coexist; this function establishes no audio end or common
// media end. An unsupported/unknown result has no endExclusive candidate.
[[nodiscard]] Result<MatroskaVideoTailReport> inspectMatroskaVideoTail(
    std::FILE* borrowedFile, std::uint64_t physicalSize,
    const MatroskaVideoBlockVisitor& visitor, std::stop_token stop = {});

// Optional whole-source raw timing inventory. It uses the same finite input,
// work budgets and position restoration, without changing either older entry
// point. All ordinary A/V Blocks must be unlaced and free of virtual references,
// ambiguous duration declarations, hidden/discardable presentation and the
// unsupported clocks above. PCM Channels must be a positive supported integer
// (the default is one). Signed raw padding is emitted as exact sample counts.
//
// Multiple tracks, duplicate/reversed starts, absent durations and empty tracks
// are allowed. Timestamp is resolved before visiting a Cluster's Blocks even
// when physically later. No duration is inferred and no decoded evidence is
// established. The caller must require qualified, verify native source identity
// and match every Block, packet and decoded frame/sample before adopting a
// common origin or an audio extent. Partial callbacks are never proof.
// Ordinary ReferenceBlock dependencies are permitted only because the caller
// must decode completely from the beginning; no random-access or independent-
// frame qualification is granted by this inventory.
[[nodiscard]] Result<MatroskaTimelineReport> inspectMatroskaTimeline(
    std::FILE* borrowedFile, std::uint64_t physicalSize,
    const MatroskaTimelineVisitor& visitor, std::stop_token stop = {});

} // namespace acgv::media::detail
