#pragma once

#include "acgv/media/probe.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace acgv::media {

enum class StreamStartState { Observed, EmptyAtEof, Unknown, Unsupported, BudgetExhausted };

struct StreamStartEvidence {
    std::int32_t streamIndex{};
    MediaType type{MediaType::Unknown};
    StreamStartState state{StreamStartState::Unknown};
    std::string reason{};
    // The first non-discarded decoded frame's original fields. Missing or
    // contradictory original PTS is never repaired from DTS/FPS or later frames.
    std::optional<std::int64_t> originalPts{};
    std::optional<std::int64_t> bestEffortPts{};
    std::optional<Rational> timeBase{};
    // Exact first-sample time is rawFrameTimestamp + sampleOffset/sampleRate.
    // Video uses offset=0 and sampleRate=0. These operands remain available even
    // when an exact single Timestamp cannot be represented by this core API.
    std::optional<Timestamp> rawFrameTimestamp{};
    std::uint64_t sampleOffset{};
    std::int32_t sampleRate{};
    std::optional<Timestamp> firstPresentation{};
    std::uint64_t decodedFrames{};
    std::uint64_t leadingSamplesDiscarded{};
    std::uint64_t skipSamplesDeclared{};
    std::uint64_t validSamplesInFirstFrame{};
    std::int32_t initialPaddingHint{};
    bool sawFrameSkipData{false};
};

struct StartEvidenceBudget {
    std::uint64_t maxOrdinaryStreams{32};
    // Aggregate across independent from-head scans, including other streams'
    // packets. InputSession's existing header/probe work is outside these
    // counters. FFmpeg internal allocations and process RSS are not bounded.
    std::uint64_t maxPackets{4096};
    std::uint64_t maxPacketBytes{64ULL * 1024ULL * 1024ULL};
    std::uint64_t maxDecodedFrames{1024};
    // Post-receive observation limit for one AVFrame's buf/extended_buf sizes.
    // Independent of ReaderOptions::maxFrameBytes (which is BGR output only).
    // It does not prevent FFmpeg's allocation or bound decoder-internal/RSS use.
    std::uint64_t maxDecodedFrameBytes{256ULL * 1024ULL * 1024ULL};
};

struct StartEvidenceOptions {
    // The selected video is validated by InputSession, but never narrows the
    // set of ordinary audio/video streams whose starts must be examined.
    ReaderOptions reader{};
    StartEvidenceBudget budget{};
};

struct StartEvidenceReport {
    MediaInfo sourceSnapshot;
    std::vector<StreamStartEvidence> streams;
    std::uint64_t packetsRead{};
    // Bytes admitted under the work budget; a final oversized packet can have
    // been read by FFmpeg without being admitted or sent to a decoder.
    std::uint64_t packetBytesAdmitted{};
    std::uint64_t decodedFrames{};
    bool budgetExhausted{false};
    // True only when every ordinary A/V stream is Observed or EmptyAtEof.
    bool allStreamsResolved{false};
    // Requires allStreamsResolved and at least one Observed stream. This is
    // the minimum of first decoded presentation/sample times under the stated
    // support policy, not proof of no later reversed PTS, a global timeline
    // minimum, a verified edit range, or a new TimelineOrigin/revision.
    std::optional<Timestamp> commonCandidate{};
};

// An immutable, in-process record of an actual collection. Public report values
// remain useful for display, but cannot be converted into this handle. Copies
// and moves share the same const record; even a moved-from handle remains valid.
// Collection also applies the limited native timing qualification below. This
// is not proof of global timeline order or general container/priming support.
class CollectedStartEvidence {
public:
    CollectedStartEvidence(const CollectedStartEvidence&) noexcept = default;
    CollectedStartEvidence& operator=(const CollectedStartEvidence&) noexcept = default;
    CollectedStartEvidence(CollectedStartEvidence&& other) noexcept : report_(other.report_) {}
    CollectedStartEvidence& operator=(CollectedStartEvidence&& other) noexcept {
        report_ = other.report_;
        return *this;
    }

    [[nodiscard]] const StartEvidenceReport& report() const noexcept { return *report_; }

private:
    explicit CollectedStartEvidence(std::shared_ptr<const StartEvidenceReport> report) noexcept
        : report_(std::move(report)) {}
    std::shared_ptr<const StartEvidenceReport> report_;
    friend Result<CollectedStartEvidence> collectStartEvidenceSnapshot(
        const SourceSpec&, StartEvidenceOptions, std::stop_token);
};

// Current evidence policy: FFV1/MPEG4 video; Matroska/WebM PCM_S16LE audio with
// explicit within-frame skip semantics. Other codecs and MOV audio/edit-list
// semantics remain Unsupported. Missing/contradictory time, PCM initial padding,
// a skip spanning frames, or padded laces/unknown physical Block positions remain
// Unknown. No BGR/audio output is retained, no seek is performed, and no existing
// origin or index is changed. Each stream uses a fresh native read-only session.
//
// Work-budget exhaustion returns a partial report with no common candidate.
// Invalid options, allocation/IO/decode failure, cancellation and source changes
// return structured errors; they never become an EmptyAtEof or complete report.
[[nodiscard]] Result<StartEvidenceReport> collectStartEvidence(const SourceSpec& source,
    StartEvidenceOptions options = {}, std::stop_token stop = {});

// Runs the actual collector, then qualifies raw finite-Matroska timing fields on
// the same native source. Nonzero raw delay, unverified track clocks, nonintegral
// sample padding and incomplete qualification keep the relevant stream class
// Unknown; other containers are Unsupported for adoption. This deliberately
// has stricter scope than the separate FFmpeg-observation DTO API above.
// The scan has independent bounded header/byte/track work; opening/probing and
// this scan are outside StartEvidenceBudget's explicit decode-loop counters.
// A partial/unsupported report can still be inspected; it cannot establish a
// common observed origin. No overload accepts a caller-supplied report.
[[nodiscard]] Result<CollectedStartEvidence> collectStartEvidenceSnapshot(const SourceSpec& source,
    StartEvidenceOptions options = {}, std::stop_token stop = {});

} // namespace acgv::media
