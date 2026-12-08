#include "acgv/media/timeline.hpp"

#include <array>
#include <exception>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

namespace acgv::media {

TimelineOrigin::TimelineOrigin(SourceId sourceId, TimelineRevision revision)
    : sourceId_(std::move(sourceId)), revision_(revision) {}

Result<TimelineOrigin> TimelineOrigin::fromMetadata(const MediaInfo& info) {
    try {
        if (info.sourceId.value().empty()) {
            return makeError(ErrorCode::InvalidArgument, "A timeline origin requires a source identity.");
        }
        TimelineOrigin result{info.sourceId, info.timelineRevision};
        const auto consider = [&](Timestamp candidate, OriginBasis basis,
                                  std::optional<std::int32_t> streamIndex) -> Status {
            const auto timeBase = makeTimeBase(candidate.timeBase.num, candidate.timeBase.den);
            if (const auto* error = errorIf(timeBase)) return *error;
            if (result.candidateCount_ == std::numeric_limits<std::uint64_t>::max()) {
                return makeError(ErrorCode::ResourceExhausted, "Too many media-origin candidates.");
            }
            ++result.candidateCount_;
            bool choose = !result.origin_.has_value();
            if (result.origin_) {
                const auto compared = compareTimestamps(candidate, *result.origin_);
                if (const auto* error = errorIf(compared)) return *error;
                const auto order = std::get<std::strong_ordering>(compared);
                choose = order == std::strong_ordering::less;
                // Ties prefer the container, then the smaller stream index;
                // enumeration order and selected/default video do not decide O.
                if (order == std::strong_ordering::equal && basis == OriginBasis::StreamStart &&
                    result.basis_ == OriginBasis::StreamStart && streamIndex < result.originStreamIndex_) {
                    choose = true;
                }
            }
            if (choose) {
                result.origin_ = candidate;
                result.basis_ = basis;
                result.originStreamIndex_ = streamIndex;
                result.state_ = OriginState::Provisional;
            }
            return success();
        };
        if (info.containerStart) {
            if (const auto status = consider(*info.containerStart, OriginBasis::ContainerStart, {});
                errorIf(status) != nullptr) return *errorIf(status);
        }
        for (const auto& stream : info.streams) {
            if ((stream.type != MediaType::Video && stream.type != MediaType::Audio) || stream.attachedPicture) continue;
            if (stream.index < 0) {
                return makeError(ErrorCode::InvalidArgument, "An ordinary audio/video stream has a negative stream index.");
            }
            if (result.ordinaryAvStreamCount_ == std::numeric_limits<std::uint64_t>::max()) {
                return makeError(ErrorCode::ResourceExhausted, "Too many ordinary audio/video streams.");
            }
            ++result.ordinaryAvStreamCount_;
            if (stream.timeBase) {
                const auto validBase = makeTimeBase(stream.timeBase->num, stream.timeBase->den);
                if (const auto* error = errorIf(validBase)) return *error;
            }
            if (!stream.startPts || !stream.timeBase) {
                ++result.streamsWithoutStart_;
                continue;
            }
            if (const auto status = consider(Timestamp{*stream.startPts, *stream.timeBase}, OriginBasis::StreamStart, stream.index);
                errorIf(status) != nullptr) return *errorIf(status);
        }
        return result;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while selecting a provisional media origin.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while selecting a provisional media origin.");
    }
}

Result<TimelineOrigin> TimelineOrigin::revisedFromMetadata(const MediaInfo& updatedInfo, TimelineRevision nextRevision) const {
    if (updatedInfo.sourceId != sourceId_ || updatedInfo.timelineRevision != nextRevision || nextRevision <= revision_) {
        return makeError(ErrorCode::Conflict, "An origin revision requires the same source and matching, strictly newer timeline revision.");
    }
    return fromMetadata(updatedInfo);
}

Result<Timestamp> TimelineOrigin::relativeTime(Timestamp raw, Rational destination, Rounding rounding) const {
    if (!origin_) {
        return makeError(ErrorCode::TimestampUnreliable, "A relative timestamp cannot be computed without a media-origin candidate.");
    }
    return subtractTimestamps(raw, *origin_, destination, rounding);
}

struct FrameIndexStore::Impl {
    struct Page {
        std::array<FrameIndexRecord, recordsPerPage> records{};
        std::unique_ptr<Page> next{};
    };
    static_assert(std::is_trivially_copyable_v<FrameIndexRecord>);
    static_assert(std::is_nothrow_copy_assignable_v<FrameIndexRecord>);

    TimelineOrigin origin;
    std::int32_t streamIndex;
    IndexBudget budget;
    std::unique_ptr<Page> first{};
    Page* last{nullptr}; // Non-owning; pages are owned by first/next.
    FrameIndexRecord* lastRecord{nullptr}; // Non-owning; page storage never moves.
    mutable const Page* queryPage{nullptr}; // Non-owning, single-worker lookup hint.
    mutable std::uint64_t queryPageIndex{0};
    FrameIndex count{0};
    std::uint64_t allocatedBytes{0};
    IndexCompletion completion{IndexCompletion::Building};
    bool hasTimestampIssues{false};
    bool localReplayEvidence{true};
    std::optional<FrameIndex> precedingRandomAccess{};
    // Conservative high-water timestamp. Missing values never clear it, and
    // a reversed timestamp cannot make later values below it look ordered.
    std::optional<Timestamp> latestKnownTime{};

    Impl(TimelineOrigin selectedOrigin, std::int32_t selectedStream, IndexBudget limits)
        : origin(std::move(selectedOrigin)), streamIndex(selectedStream), budget(limits) {}

    ~Impl() {
        // Detach each next pointer before deletion; a long recording cannot
        // produce a recursive unique_ptr destruction chain on the stack.
        while (first) {
            auto next = std::move(first->next);
            first = std::move(next);
        }
    }

    const FrameIndexRecord* find(FrameIndex index) const noexcept {
        if (index >= count) return nullptr;
        const auto wantedPage = index / recordsPerPage;
        const auto slot = static_cast<std::size_t>(index % recordsPerPage);
        const bool forward = queryPage != nullptr && wantedPage >= queryPageIndex;
        const Page* page = forward ? queryPage : first.get();
        const auto firstPage = forward ? queryPageIndex : 0;
        for (std::uint64_t current = firstPage; current < wantedPage; ++current) page = page->next.get();
        queryPage = page;
        queryPageIndex = wantedPage;
        return &page->records[slot];
    }
};

FrameIndexStore::FrameIndexStore(std::unique_ptr<Impl> implementation) : impl_(std::move(implementation)) {}
FrameIndexStore::~FrameIndexStore() = default;

std::uint64_t FrameIndexStore::pageAllocationBytes() noexcept { return static_cast<std::uint64_t>(sizeof(Impl::Page)); }

Result<std::unique_ptr<FrameIndexStore>> FrameIndexStore::create(
    const TimelineOrigin& origin, std::int32_t streamIndex, IndexBudget budget) {
    try {
        if (origin.sourceId().value().empty() || streamIndex < 0) {
            return makeError(ErrorCode::InvalidArgument, "A frame index requires a source identity and a nonnegative stream index.");
        }
        auto implementation = std::make_unique<Impl>(origin, streamIndex, budget);
        return std::unique_ptr<FrameIndexStore>{new FrameIndexStore{std::move(implementation)}};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while creating a frame index.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while creating a frame index.");
    }
}

Status FrameIndexStore::append(const FrameKey& key, std::uint64_t formatEpoch,
    std::optional<Timestamp> durationHint, std::optional<FrameReplayProof> replayProof) {
    try {
        if (impl_->completion != IndexCompletion::Building) {
            return makeError(ErrorCode::Conflict, "A terminal frame index cannot accept additional frames.");
        }
        if (key.sourceId != impl_->origin.sourceId() || key.streamIndex != impl_->streamIndex ||
            key.timelineRevision != impl_->origin.revision() || !key.displayIndex || *key.displayIndex != impl_->count) {
            return makeError(ErrorCode::Conflict, "A sequential index requires matching identity/revision and the next display index.");
        }
        if (const auto status = validateFrameKey(key); errorIf(status) != nullptr) return *errorIf(status);
        if (durationHint) {
            if (durationHint->ticks < 0) {
                return makeError(ErrorCode::InvalidArgument, "A frame duration hint cannot be negative.");
            }
            const auto validBase = makeTimeBase(durationHint->timeBase.num, durationHint->timeBase.den);
            if (const auto* error = errorIf(validBase)) return *error;
        }
        if (impl_->count >= impl_->budget.maxRecords || impl_->count == std::numeric_limits<FrameIndex>::max()) {
            return makeError(ErrorCode::ResourceExhausted, "The sequential frame-index record budget was exhausted.");
        }
        const bool needsPage = impl_->count % recordsPerPage == 0;
        const auto pageBytes = pageAllocationBytes();
        if (needsPage && (impl_->allocatedBytes > impl_->budget.maxBytes ||
            pageBytes > impl_->budget.maxBytes - impl_->allocatedBytes)) {
            return makeError(ErrorCode::ResourceExhausted, "The sequential frame-index page-allocation budget was exhausted.");
        }

        FrameIndexRecord accepted;
        accepted.displayIndex = impl_->count;
        accepted.originalPts = key.originalPts;
        accepted.bestEffortPts = key.bestEffortPts;
        accepted.timeBase = key.timeBase;
        accepted.timestampQuality = key.timestampQuality;
        accepted.durationHint = durationHint;
        accepted.formatEpoch = formatEpoch;
        accepted.replayProof = replayProof;
        accepted.precedingRandomAccess = replayProof && replayProof->randomAccessCandidate
            ? std::optional<FrameIndex>{impl_->count} : impl_->precedingRandomAccess;
        std::optional<Timestamp> candidate;
        if (key.timestampQuality == TimestampQuality::BestEffort && key.bestEffortPts) {
            candidate = Timestamp{*key.bestEffortPts, key.timeBase};
        } else if (key.originalPts) {
            candidate = Timestamp{*key.originalPts, key.timeBase};
        } else if (key.bestEffortPts) {
            candidate = Timestamp{*key.bestEffortPts, key.timeBase};
        }
        if (key.timestampQuality == TimestampQuality::Unreliable) accepted.issues = accepted.issues | FrameTimeIssue::ProducerUnreliable;
        if (key.originalPts && key.bestEffortPts && key.originalPts != key.bestEffortPts) {
            accepted.issues = accepted.issues | FrameTimeIssue::ConflictingTimestamps;
        }
        auto latestKnown = impl_->latestKnownTime;
        if (!candidate) {
            accepted.issues = accepted.issues | FrameTimeIssue::Missing;
            accepted.timeStatus = IndexedTimeStatus::Missing;
        } else {
            if (latestKnown) {
                const auto compared = compareTimestamps(*candidate, *latestKnown);
                if (const auto* error = errorIf(compared)) return *error;
                const auto order = std::get<std::strong_ordering>(compared);
                if (order == std::strong_ordering::equal) accepted.issues = accepted.issues | FrameTimeIssue::Duplicate;
                else if (order == std::strong_ordering::less) accepted.issues = accepted.issues | FrameTimeIssue::Reversed;
                else latestKnown = candidate;
            } else {
                latestKnown = candidate;
            }
            accepted.timeStatus = accepted.issues == FrameTimeIssue::None ? IndexedTimeStatus::Reliable : IndexedTimeStatus::Unreliable;
            if (accepted.timeStatus == IndexedTimeStatus::Reliable) accepted.reliableStart = candidate;
        }

        std::optional<Timestamp> previousEnd;
        if (impl_->lastRecord != nullptr && impl_->lastRecord->reliableStart && accepted.reliableStart) {
            const auto compared = compareTimestamps(*impl_->lastRecord->reliableStart, *accepted.reliableStart);
            if (const auto* error = errorIf(compared)) return *error;
            if (std::get<std::strong_ordering>(compared) == std::strong_ordering::less) previousEnd = accepted.reliableStart;
        }
        std::unique_ptr<Impl::Page> pendingPage;
        if (needsPage) pendingPage = std::make_unique<Impl::Page>();

        // Commit is nonthrowing: fixed-value assignment and unique_ptr moves.
        // No accepted record/end/count is changed before all checks/allocation.
        if (pendingPage) {
            auto* nextLast = pendingPage.get();
            if (impl_->last != nullptr) impl_->last->next = std::move(pendingPage);
            else impl_->first = std::move(pendingPage);
            impl_->last = nextLast;
            impl_->allocatedBytes += pageBytes;
        }
        auto& slot = impl_->last->records[static_cast<std::size_t>(impl_->count % recordsPerPage)];
        slot = accepted;
        if (previousEnd) impl_->lastRecord->endExclusive = previousEnd;
        impl_->lastRecord = &slot;
        impl_->latestKnownTime = latestKnown;
        impl_->hasTimestampIssues = impl_->hasTimestampIssues || accepted.issues != FrameTimeIssue::None;
        impl_->localReplayEvidence = impl_->localReplayEvidence && replayProof.has_value()
            && formatEpoch == 1 && accepted.timeStatus == IndexedTimeStatus::Reliable
            && key.timestampQuality == TimestampQuality::Original && key.originalPts.has_value();
        impl_->precedingRandomAccess = accepted.precedingRandomAccess;
        ++impl_->count;
        return success();
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while appending sequential frame-index metadata.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while appending sequential frame-index metadata.");
    }
}

Result<FrameIndexRecord> FrameIndexStore::record(FrameIndex displayIndex) const {
    if (const auto* value = impl_->find(displayIndex)) return *value;
    return makeError(ErrorCode::InvalidArgument, "The requested display index has no accepted frame record.");
}

Result<FrameKey> FrameIndexStore::frameKey(FrameIndex displayIndex) const {
    try {
        const auto found = record(displayIndex);
        if (const auto* error = errorIf(found)) return *error;
        const auto& value = std::get<FrameIndexRecord>(found);
        return FrameKey{impl_->origin.sourceId(), impl_->streamIndex, impl_->origin.revision(), value.displayIndex,
            value.originalPts, value.bestEffortPts, value.timeBase, value.timestampQuality};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while reconstructing a frame identity.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while reconstructing a frame identity.");
    }
}

Status FrameIndexStore::finish(FrameIndex decodedFrames) {
    if (impl_->completion != IndexCompletion::Building || decodedFrames != impl_->count) {
        return makeError(ErrorCode::Conflict, "Completing a frame index requires its exact accepted count and a building state.");
    }
    impl_->completion = IndexCompletion::Complete;
    return success();
}

Status FrameIndexStore::markIncomplete(IndexCompletion terminal) {
    if (impl_->completion != IndexCompletion::Building ||
        (terminal != IndexCompletion::Cancelled && terminal != IndexCompletion::Failed)) {
        return makeError(ErrorCode::Conflict, "An incomplete index can transition once from building to cancelled or failed.");
    }
    impl_->completion = terminal;
    return success();
}

const TimelineOrigin& FrameIndexStore::origin() const noexcept { return impl_->origin; }
std::int32_t FrameIndexStore::streamIndex() const noexcept { return impl_->streamIndex; }
FrameIndex FrameIndexStore::count() const noexcept { return impl_->count; }
std::uint64_t FrameIndexStore::allocatedBytes() const noexcept { return impl_->allocatedBytes; }
IndexCompletion FrameIndexStore::completion() const noexcept { return impl_->completion; }
bool FrameIndexStore::hasTimestampIssues() const noexcept { return impl_->hasTimestampIssues; }
bool FrameIndexStore::canReplayLocally() const noexcept {
    return impl_->completion == IndexCompletion::Complete && impl_->count != 0 && impl_->localReplayEvidence;
}

} // namespace acgv::media
