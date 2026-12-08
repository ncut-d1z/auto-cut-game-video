#pragma once

#include "acgv/core/result.hpp"

#include <cstdint>
#include <cstdio>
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

} // namespace acgv::media::detail
