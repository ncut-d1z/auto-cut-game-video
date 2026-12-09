#pragma once

#include "acgv/core/model.hpp"
#include "acgv/media/probe.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>

namespace acgv::media {

enum class OriginState { Unknown, Provisional, ObservedFirstPresentation, VerifiedPresentationMinimum };
enum class OriginBasis { ContainerStart, StreamStart, DecodedFirstPresentations, CompletePresentations };

class CollectedStartEvidence;
class CollectedTimelineEvidence;

// All ordinary audio/video streams participate, independent of selected/export
// tracks. ObservedFirstPresentation only adopts actual FFmpeg-decoded start
// evidence: it does not verify native container timing/priming, a global minimum,
// full timeline order, final duration, or export eligibility. This immutable
// value retains the exact chosen Timestamp without floating-point quantization.
class TimelineOrigin {
public:
    [[nodiscard]] static Result<TimelineOrigin> fromMetadata(const MediaInfo& info);

    // updatedInfo must belong to this source and carry nextRevision itself.
    // nextRevision must be strictly greater even if the resulting hint is equal.
    [[nodiscard]] Result<TimelineOrigin> revisedFromMetadata(
        const MediaInfo& updatedInfo, TimelineRevision nextRevision) const;

    // Requires a real collection for this exact source/revision, matching native
    // snapshot and complete ordinary A/V inventory. Recomputes the candidate
    // from per-stream observations; public DTO summary flags are not authority.
    // nextRevision must be strictly newer even if the numerical origin is equal.
    // Synthetic/unbound metadata cannot adopt observations. Failure leaves this
    // origin unchanged; successful adoption does not rewrite an existing index.
    [[nodiscard]] Result<TimelineOrigin> revisedFromDecodedStarts(
        const CollectedStartEvidence& evidence, TimelineRevision nextRevision,
        std::stop_token stop = {}) const;

    // Complete raw/decoded evidence for every ordinary A/V stream can establish
    // the minimum presentation time. This state does not certify monotonic
    // ordering, video tail boundaries or export eligibility. The same native
    // binding and strictly newer revision rules apply as above.
    [[nodiscard]] Result<TimelineOrigin> revisedFromTimelineEvidence(
        const CollectedTimelineEvidence& evidence, TimelineRevision nextRevision,
        std::stop_token stop = {}) const;

    [[nodiscard]] const SourceId& sourceId() const noexcept { return sourceId_; }
    [[nodiscard]] TimelineRevision revision() const noexcept { return revision_; }
    [[nodiscard]] OriginState state() const noexcept { return state_; }
    [[nodiscard]] std::optional<Timestamp> origin() const noexcept { return origin_; }
    [[nodiscard]] std::optional<OriginBasis> basis() const noexcept { return basis_; }
    [[nodiscard]] std::optional<std::int32_t> originStreamIndex() const noexcept { return originStreamIndex_; }
    [[nodiscard]] std::uint64_t candidateCount() const noexcept { return candidateCount_; }
    [[nodiscard]] std::uint64_t ordinaryAvStreamCount() const noexcept { return ordinaryAvStreamCount_; }
    [[nodiscard]] std::uint64_t streamsWithoutStart() const noexcept { return streamsWithoutStart_; }

    // Computing a relative time does not upgrade the origin's evidence scope or
    // establish a trusted edit/export boundary. Unknown origin is an error.
    [[nodiscard]] Result<Timestamp> relativeTime(Timestamp raw, Rational destination, Rounding rounding) const;

private:
    TimelineOrigin(SourceId sourceId, TimelineRevision revision);
    SourceId sourceId_;
    TimelineRevision revision_;
    OriginState state_{OriginState::Unknown};
    std::optional<Timestamp> origin_{};
    std::optional<OriginBasis> basis_{};
    std::optional<std::int32_t> originStreamIndex_{};
    std::uint64_t candidateCount_{0};
    std::uint64_t ordinaryAvStreamCount_{0};
    std::uint64_t streamsWithoutStart_{0};
    // Full immutable metadata captured with the native identity. Its stored
    // revision records capture provenance; revision_ governs the current value.
    // A decoded-start revision can share the same unchanged physical binding.
    std::shared_ptr<const MediaInfo> sourceBinding_{};
};

enum class FrameTimeIssue : std::uint32_t {
    None = 0,
    Missing = 1U << 0U,
    ProducerUnreliable = 1U << 1U,
    ConflictingTimestamps = 1U << 2U,
    Duplicate = 1U << 3U,
    Reversed = 1U << 4U
};

[[nodiscard]] constexpr FrameTimeIssue operator|(FrameTimeIssue lhs, FrameTimeIssue rhs) noexcept {
    return static_cast<FrameTimeIssue>(static_cast<std::uint32_t>(lhs) | static_cast<std::uint32_t>(rhs));
}
[[nodiscard]] constexpr bool hasIssue(FrameTimeIssue issues, FrameTimeIssue flag) noexcept {
    return (static_cast<std::uint32_t>(issues) & static_cast<std::uint32_t>(flag)) != 0;
}

enum class IndexedTimeStatus { Reliable, Missing, Unreliable };

struct FrameReplayProof {
    // SHA-256 over BGR pixels and the explicit output-format provenance.
    // Fixed metadata, not retained pixels; local replay must match it.
    std::array<std::uint8_t, 32> contentDigest{};
    bool randomAccessCandidate{false};
};

// Fixed metadata only. Source/stream/revision are stored once by the index.
// timestampQuality and both raw PTS fields preserve the producer's evidence;
// timeStatus/reliableStart express the index's additional conservative checks.
struct FrameIndexRecord {
    FrameIndex displayIndex{0};
    std::optional<std::int64_t> originalPts{};
    std::optional<std::int64_t> bestEffortPts{};
    Rational timeBase{1, 1};
    TimestampQuality timestampQuality{TimestampQuality::Unavailable};
    IndexedTimeStatus timeStatus{IndexedTimeStatus::Missing};
    FrameTimeIssue issues{FrameTimeIssue::None};
    std::optional<Timestamp> reliableStart{};
    // The immediately following reliable, strictly later display start fills
    // this half-open end. Only a separate verified native-tail audit may fill
    // the final frame's end. No interval is bridged across missing PTS.
    std::optional<Timestamp> endExclusive{};
    std::optional<Timestamp> durationHint{};
    std::uint64_t formatEpoch{0};
    std::optional<FrameReplayProof> replayProof{};
    std::optional<FrameIndex> precedingRandomAccess{};
};

struct IndexBudget {
    // Bounds explicitly requested Page allocations, including record capacity
    // and page linkage. Excludes the index object, its origin/native-snapshot
    // binding, general allocator bookkeeping and caller values; not an RSS promise.
    std::uint64_t maxBytes{64ULL * 1024ULL * 1024ULL};
    std::uint64_t maxRecords{1'000'000};
};

enum class IndexCompletion { Building, Complete, Cancelled, Failed };

enum class VideoEndBasis { ExplicitMatroskaBlockDuration };

// Fixed-value evidence for the selected video's final display boundary. Raw
// source times are retained; this does not verify the common origin, audio
// tails, every codec/container, or the remaining export prerequisites.
struct VideoEndEvidence {
    Timestamp endExclusive;
    Timestamp lastFrameStart;
    Timestamp explicitDuration;
    std::uint64_t rawBlockOffset;
    std::uint64_t rawTrackNumber;
    VideoEndBasis basis{VideoEndBasis::ExplicitMatroskaBlockDuration};
    bool operator==(const VideoEndEvidence&) const = default;
};

// A query result, not a token accepted by any evidence-adoption API. The index
// is one past the last displayed frame, never a decodable FrameKey.
struct EndOfMedia {
    SourceId sourceId;
    std::int32_t streamIndex;
    TimelineRevision timelineRevision;
    FrameIndex endExclusiveIndex;
    VideoEndEvidence evidence;
};

// Single-worker append-only sequential metadata index. Pages own no pixels,
// strings, or FFmpeg resources. Record queries return independent fixed values.
class FrameIndexStore {
public:
    static constexpr std::uint64_t recordsPerPage = 256;
    [[nodiscard]] static std::uint64_t pageAllocationBytes() noexcept;
    [[nodiscard]] static Result<std::unique_ptr<FrameIndexStore>> create(
        const TimelineOrigin& origin, std::int32_t streamIndex, IndexBudget budget = {});
    ~FrameIndexStore();
    FrameIndexStore(const FrameIndexStore&) = delete;
    FrameIndexStore& operator=(const FrameIndexStore&) = delete;
    FrameIndexStore(FrameIndexStore&&) = delete;
    FrameIndexStore& operator=(FrameIndexStore&&) = delete;

    // Requires matching source/stream/revision and the next displayIndex (0 at
    // creation). All validation/allocation precedes commit, including the prior
    // frame's end update; failure leaves the accepted index unchanged.
    [[nodiscard]] Status append(const FrameKey& key, std::uint64_t formatEpoch,
        std::optional<Timestamp> durationHint = {}, std::optional<FrameReplayProof> replayProof = {});
    // Const queries may update a constant-size page-location hint; callers keep
    // the same single-worker ownership as append. Returned records stay values.
    [[nodiscard]] Result<FrameIndexRecord> record(FrameIndex displayIndex) const;
    [[nodiscard]] Result<FrameKey> frameKey(FrameIndex displayIndex) const;
    // A count mismatch or repeated/invalid terminal transition is Conflict.
    // Successful completion never manufactures a final timestamp from a hint.
    [[nodiscard]] Status finish(FrameIndex decodedFrames);
    [[nodiscard]] Status markIncomplete(IndexCompletion terminal);

    [[nodiscard]] const TimelineOrigin& origin() const noexcept;
    [[nodiscard]] std::int32_t streamIndex() const noexcept;
    [[nodiscard]] FrameIndex count() const noexcept;
    [[nodiscard]] std::uint64_t allocatedBytes() const noexcept;
    [[nodiscard]] IndexCompletion completion() const noexcept;
    [[nodiscard]] bool hasTimestampIssues() const noexcept;
    [[nodiscard]] std::optional<VideoEndEvidence> verifiedVideoEnd() const noexcept;
    // A conservative prerequisite, not proof that any demuxer seek succeeds:
    // complete, strictly ordered original PTS, one format epoch, all digests.
    [[nodiscard]] bool canReplayLocally() const noexcept;

private:
    // Only the owning real reader may install independently collected native
    // evidence after matching it against the entire completed decoded index.
    // Public DTOs and finish()/duration hints cannot certify a final boundary.
    [[nodiscard]] Status acceptVerifiedVideoEnd(const VideoEndEvidence& evidence);
    friend class IndexedVideoReader;
    struct Impl;
    explicit FrameIndexStore(std::unique_ptr<Impl> implementation);
    std::unique_ptr<Impl> impl_;
};

} // namespace acgv::media
