#pragma once

#include "acgv/media/reader.hpp"
#include "acgv/media/timeline.hpp"

#include <memory>
#include <stop_token>

namespace acgv::media {

enum class FrameLocationMethod { FromStart, RandomAccess };
enum class ReplayFallback {
    None, Disabled, IncompleteIndex, UnverifiedIndex, NoLaterKeyFrame,
    AttemptBudget, SeekRejected, AlignmentRejected
};

struct FrameLocationOptions {
    bool tryRandomAccess{true};
    // Limits only the tentative local decode. Zero requests immediate fallback;
    // from-start fallback can still decode the entire accepted target prefix.
    FrameIndex maxRandomAccessFrames{512};
};

struct LocatedFrame {
    BgrFrame frame;
    FrameLocationMethod method;
    // Successfully produced BGR frames, including a discarded local attempt
    // and fallback. Excludes stream-info probing and failed conversions; this
    // count alone is not an end-to-end decode-work or speedup measurement.
    FrameIndex decodedFrames;
    std::optional<FrameIndex> attemptedAnchor;
    ReplayFallback fallback;
};

// Sequential decoding with an owned, bounded metadata index. Returned pixels
// remain caller-owned; the index retains none of them. A completed scan does
// not promote a provisional origin or a duration hint into a trusted boundary.
// One worker owns this wrapper, including const replay/index queries. Concurrent
// consumers need separate sessions or external synchronization.
class IndexedVideoReader {
public:
    // IndexBudget is capacity: zero permits an empty index, but accepting any
    // frame then fails with ResourceExhausted, as in FrameIndexStore itself.
    [[nodiscard]] static Result<std::unique_ptr<IndexedVideoReader>> open(
        const SourceSpec& source, ReaderOptions readerOptions = {},
        IndexBudget indexBudget = {}, std::stop_token stop = {});
    ~IndexedVideoReader();
    IndexedVideoReader(const IndexedVideoReader&) = delete;
    IndexedVideoReader& operator=(const IndexedVideoReader&) = delete;
    IndexedVideoReader(IndexedVideoReader&&) = delete;
    IndexedVideoReader& operator=(IndexedVideoReader&&) = delete;

    [[nodiscard]] const MediaInfo& info() const noexcept;
    [[nodiscard]] const FrameIndexStore& index() const noexcept;
    // A frame is returned only after its metadata was accepted. An index
    // budget failure is terminal; the accepted prefix remains queryable.
    [[nodiscard]] Result<ReadOutcome> readNext(std::stop_token stop = {});

    // Explicit, independent native audit after true demux EOF and decoder
    // drain. Initial scope: one ordinary FFV1 video in finite Matroska, a
    // complete, ordered original-PTS index with one format epoch and replay
    // proofs, one unlaced raw Block per decoded frame, and a positive explicit
    // final BlockDuration. DefaultDuration, FPS and FFmpeg duration hints do not
    // qualify. Source/revision/inventory and all raw starts must match.
    // Success atomically fills only the last end and its provenance; origin,
    // revision, frame identities and EOF state are unchanged. Failure preserves
    // all previously accepted metadata. Repeated calls revalidate the source.
    [[nodiscard]] Result<EndOfMedia> verifyEndOfMedia(std::stop_token stop = {});

    // Prepare a new independent reader/index with an adopted decoded-start
    // reference and a strictly newer revision. Collection must belong to this
    // exact source/revision. The old reader/index is unchanged on success and
    // failure; the owner explicitly installs the returned reader. Its fresh
    // index rejects old FrameKeys. This does not revoke separately retained
    // historical readers, prove a global minimum, or establish a trusted tail.
    [[nodiscard]] Result<std::unique_ptr<IndexedVideoReader>> reopenWithDecodedOrigin(
        const CollectedStartEvidence& evidence, TimelineRevision nextRevision,
        IndexBudget indexBudget = {}, std::stop_token stop = {}) const;

    // The full audit may adopt VerifiedPresentationMinimum. Reopening still
    // creates a new revision and empty index; no tail, order or old keys are
    // inherited, and the original reader remains unchanged.
    [[nodiscard]] Result<std::unique_ptr<IndexedVideoReader>> reopenWithAuditedOrigin(
        const CollectedTimelineEvidence& evidence, TimelineRevision nextRevision,
        IndexBudget indexBudget = {}, std::stop_token stop = {}) const;

    // Correctness baseline: reopen the same source and replay from the start.
    // Every replayed prefix key/format epoch must agree with the accepted index.
    // This leaves the sequential session and index unchanged and can replay
    // any accepted prefix, including one whose later scan failed or cancelled.
    // Target must carry an indexed displayIndex and exactly matching raw key.
    // Missing/out-of-range index is InvalidArgument; mismatching source/key or
    // changed source snapshot is Conflict; cancellation remains Cancelled.
    // This is linear replay, not an accelerated random-access seek API.
    [[nodiscard]] Result<BgrFrame> replayFrame(
        const FrameKey& target, std::stop_token stop = {}) const;

    // Independent exact frame retrieval. On eligible complete indexes, seek to
    // a recorded key-frame candidate and align original PTS, full keys, format
    // and SHA-256 pixel/provenance digests. Otherwise replay from the beginning.
    // The global displayIndex is assigned only after verification. A successful
    // seek API call alone never establishes frame identity. No original session
    // position changes; this is not the eventual stateful preview cursor API.
    [[nodiscard]] Result<LocatedFrame> locateFrame(const FrameKey& target,
        FrameLocationOptions options = {}, std::stop_token stop = {}) const;

private:
    struct Impl;
    explicit IndexedVideoReader(std::unique_ptr<Impl> implementation);
    std::unique_ptr<Impl> impl_;
};

} // namespace acgv::media
