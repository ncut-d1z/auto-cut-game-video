#pragma once

#include "acgv/media/reader.hpp"
#include "acgv/media/timeline.hpp"

#include <memory>
#include <stop_token>

namespace acgv::media {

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

private:
    struct Impl;
    explicit IndexedVideoReader(std::unique_ptr<Impl> implementation);
    std::unique_ptr<Impl> impl_;
};

} // namespace acgv::media
