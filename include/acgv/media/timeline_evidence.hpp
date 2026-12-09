#pragma once

#include "acgv/media/timeline.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace acgv::media {

enum class StreamTimelineState { Complete, EmptyAtEof, Unknown, Unsupported, BudgetExhausted };

// Original decoded operands and their exact presentation time. Audio offsets
// count samples per channel, including an exclusive end offset when used in
// maximumAudioEnd. Video always has zero sample operands. The raw Block offset
// identifies the A1/A3 element header, not AVPacket.pos.
struct AuditedPresentation {
    std::uint64_t decodedIndex{};
    std::int64_t originalPts{};
    std::optional<std::int64_t> bestEffortPts{};
    Rational timeBase{1, 1};
    std::uint64_t sampleOffset{};
    std::uint64_t decodedSamples{};
    std::int32_t sampleRate{};
    Timestamp time{0, {1, 1}};
    std::uint64_t rawBlockOffset{};
};

struct StreamTimelineEvidence {
    std::int32_t streamIndex{};
    MediaType type{MediaType::Unknown};
    StreamTimelineState state{StreamTimelineState::Unknown};
    std::string reason{};
    // Empty streams need no invented raw track binding. Every nonempty stream
    // is bound by packet position to exactly one actual Matroska TrackNumber.
    std::optional<std::uint64_t> rawTrackNumber{};
    std::uint64_t packetsMatched{};
    std::uint64_t decodedFrames{};
    std::uint64_t validPresentations{};
    std::uint64_t validSamples{};
    std::uint64_t leadingSamplesDiscarded{};
    std::uint64_t trailingSamplesDiscarded{};
    bool demuxEof{false};
    bool decoderDrained{false};
    FrameTimeIssue issues{FrameTimeIssue::None};
    // A later decoded valid interval starts before the earlier maximum end.
    // This flags nonchronological or overlapping intervals; it does not claim
    // that two out-of-order intervals necessarily intersect.
    bool audioIntervalsNotOrdered{false};
    std::optional<AuditedPresentation> firstPresentation{};
    std::optional<AuditedPresentation> minimumPresentation{};
    // Maximum of all valid PCM exclusive ends, not necessarily the end of the
    // last physical Block. No video tail or whole-media end is inferred here.
    std::optional<AuditedPresentation> maximumAudioEnd{};
};

struct TimelineEvidenceBudget {
    std::uint64_t maxOrdinaryStreams{32};
    std::uint64_t maxNativeBlocks{1'000'000};
    // Bounds explicitly allocated fixed-record pages, including linkage and
    // capacity. Excludes allocator overhead, report strings and FFmpeg memory.
    std::uint64_t maxNativeBlockBytes{64ULL * 1024ULL * 1024ULL};
    // Aggregate across independent from-head scans of every ordinary A/V
    // stream, including packets from other streams. Probe and native parser
    // work are separate. One final unadmitted packet/frame may be received to
    // distinguish an exactly exhausted capacity from true EOF/drain.
    std::uint64_t maxPackets{1'000'000};
    std::uint64_t maxPacketBytes{4ULL * 1024ULL * 1024ULL * 1024ULL};
    std::uint64_t maxDecodedFrames{1'000'000};
    // Post-receive observation limit, not a prevention of decoder allocation.
    std::uint64_t maxDecodedFrameBytes{256ULL * 1024ULL * 1024ULL};
};

struct TimelineEvidenceOptions {
    ReaderOptions reader{};
    TimelineEvidenceBudget budget{};
};

struct TimelineEvidenceReport {
    MediaInfo sourceSnapshot;
    std::vector<StreamTimelineEvidence> streams;
    std::uint64_t nativeBlocks{};
    std::uint64_t nativeBlockBytes{};
    std::uint64_t nativeHeadersInspected{};
    std::uint64_t nativeBytesRead{};
    std::uint64_t packetsAdmitted{};
    std::uint64_t packetBytesAdmitted{};
    std::uint64_t decodedFrames{};
    bool nativeQualified{false};
    bool budgetExhausted{false};
    bool allStreamsComplete{false};
    // Present only after every ordinary A/V stream reached true drained EOF
    // with complete raw Block/packet/frame correspondence and at least one
    // valid presentation. Duplicate/reversed times remain explicit issues;
    // knowing the minimum does not make the timeline monotonic or exportable.
    std::optional<Timestamp> commonMinimum{};
};

class CollectedTimelineEvidence {
public:
    CollectedTimelineEvidence(const CollectedTimelineEvidence&) noexcept = default;
    CollectedTimelineEvidence& operator=(const CollectedTimelineEvidence&) noexcept = default;
    CollectedTimelineEvidence(CollectedTimelineEvidence&& other) noexcept : report_(other.report_) {}
    CollectedTimelineEvidence& operator=(CollectedTimelineEvidence&& other) noexcept {
        report_ = other.report_;
        return *this;
    }
    [[nodiscard]] const TimelineEvidenceReport& report() const noexcept { return *report_; }

private:
    explicit CollectedTimelineEvidence(std::shared_ptr<const TimelineEvidenceReport> report) noexcept
        : report_(std::move(report)) {}
    std::shared_ptr<const TimelineEvidenceReport> report_;
    friend Result<CollectedTimelineEvidence> collectTimelineEvidenceSnapshot(
        const SourceSpec&, TimelineEvidenceOptions, std::stop_token);
};

// Finite Matroska, FFV1 video and unlaced PCM S16LE audio with the qualified
// zero-delay native clocks and exact within-Block sample discard semantics.
// An explicit PCM BlockDuration must equal the complete decoded sample extent;
// padding is then applied separately. Conflicting declarations stay Unknown.
// Every ordinary A/V stream participates regardless of selected video/audio.
// Native metadata is stored in bounded pages before independent decode scans;
// scanner callbacks never reenter the scanner's borrowed FILE through AVIO.
// No retained pixels/audio, seek, origin mutation or index mutation.
//
// Unsupported/unknown/work-budget-limited results remain inspectable immutable
// reports without a common minimum. Cancellation, changed sources, malformed
// input, allocation, I/O and decode failures remain structured Errors.
[[nodiscard]] Result<CollectedTimelineEvidence> collectTimelineEvidenceSnapshot(
    const SourceSpec& source, TimelineEvidenceOptions options = {}, std::stop_token stop = {});

} // namespace acgv::media
