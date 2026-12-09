#include "acgv/media/timeline.hpp"
#include "acgv/media/start_evidence.hpp"
#include "acgv/media/timeline_evidence.hpp"
#include "ffmpeg_internal.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

namespace acgv::media {
namespace {

bool ordinaryAv(const StreamInfo& stream) noexcept {
    return !stream.attachedPicture && (stream.type == MediaType::Video || stream.type == MediaType::Audio);
}

bool completeNativeBinding(const MediaInfo& info) noexcept {
    return !info.sourcePath.empty() && info.sourcePath.is_absolute()
        && info.fileIdentity.has_value() && info.lastModified.has_value();
}

bool samePhysicalBinding(const MediaInfo& lhs, const MediaInfo& rhs) noexcept {
    return completeNativeBinding(lhs) && completeNativeBinding(rhs)
        && lhs.sourceId == rhs.sourceId && lhs.sourcePath == rhs.sourcePath
        && lhs.fileSize == rhs.fileSize && lhs.fileIdentity == rhs.fileIdentity
        && lhs.lastModified == rhs.lastModified && lhs.containerName == rhs.containerName;
}

bool sameStreamBinding(const StreamInfo& lhs, const StreamInfo& rhs) noexcept {
    return lhs.index == rhs.index && lhs.type == rhs.type && lhs.attachedPicture == rhs.attachedPicture
        && lhs.codecId == rhs.codecId && lhs.codecName == rhs.codecName && lhs.timeBase == rhs.timeBase
        && lhs.width == rhs.width && lhs.height == rhs.height
        && lhs.sampleRate == rhs.sampleRate && lhs.channels == rhs.channels;
}

Status sameOrdinaryInventory(const MediaInfo& bound, const MediaInfo& captured) {
    const auto ordinaryCount = std::count_if(bound.streams.begin(), bound.streams.end(), ordinaryAv);
    if (ordinaryCount != std::count_if(captured.streams.begin(), captured.streams.end(), ordinaryAv)) {
        return makeError(ErrorCode::Conflict, "Decoded-start evidence has a different ordinary audio/video stream inventory.");
    }
    for (std::size_t i = 0; i < bound.streams.size(); ++i) {
        const auto& expected = bound.streams[i];
        if (!ordinaryAv(expected)) continue;
        for (std::size_t j = 0; j < i; ++j) {
            if (ordinaryAv(bound.streams[j]) && bound.streams[j].index == expected.index) {
                return makeError(ErrorCode::Conflict, "The origin binding has duplicate ordinary stream identities.");
            }
        }
        const auto found = std::find_if(captured.streams.begin(), captured.streams.end(), [&](const auto& stream) {
            return ordinaryAv(stream) && stream.index == expected.index;
        });
        if (found == captured.streams.end() || !sameStreamBinding(expected, *found)) {
            return makeError(ErrorCode::Conflict, "Decoded-start evidence does not match the bound ordinary stream parameters.");
        }
    }
    return success();
}

Status verifyBindingNow(const MediaInfo& info, std::stop_token stop) {
    if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Decoded-start origin adoption was cancelled.");
    const auto status = detail::verifySourceSnapshot(info);
    if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Decoded-start origin adoption was cancelled.");
    return status;
}

Result<Timestamp> observedPresentation(const StreamStartEvidence& evidence, const StreamInfo& stream) {
    if (evidence.decodedFrames == 0 || !evidence.originalPts || !evidence.timeBase || !stream.timeBase
        || !evidence.rawFrameTimestamp || !evidence.firstPresentation
        || evidence.rawFrameTimestamp->ticks != *evidence.originalPts
        || evidence.rawFrameTimestamp->timeBase != *evidence.timeBase || evidence.timeBase != stream.timeBase
        || (evidence.bestEffortPts && evidence.bestEffortPts != evidence.originalPts)) {
        return makeError(ErrorCode::TimestampUnreliable, "Observed start lacks consistent original frame time evidence.");
    }
    const auto raw = *evidence.rawFrameTimestamp;
    if (stream.type == MediaType::Video) {
        if (evidence.sampleOffset != 0 || evidence.sampleRate != 0 || evidence.validSamplesInFirstFrame != 0) {
            return makeError(ErrorCode::TimestampUnreliable, "Observed video start has inconsistent audio sample operands.");
        }
    } else if (evidence.sampleRate <= 0 || evidence.sampleRate != stream.sampleRate
        || evidence.validSamplesInFirstFrame == 0
        || evidence.sampleOffset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return makeError(ErrorCode::TimestampUnreliable, "Observed audio start has invalid sample offset/rate evidence.");
    }
    if (evidence.sampleOffset == 0) {
        const auto compared = compareTimestamps(raw, *evidence.firstPresentation);
        if (errorIf(compared) || std::get<std::strong_ordering>(compared) != 0) {
            return makeError(ErrorCode::TimestampUnreliable, "Observed presentation disagrees with the original frame timestamp.");
        }
        return raw;
    }
    // Recompute the whole exact sum in the recorded result's validated time
    // base. No intermediate operand is quantized into the stream's ticks.
    const auto combined = subtractTimestamps(raw,
        Timestamp{-static_cast<std::int64_t>(evidence.sampleOffset), {1, evidence.sampleRate}},
        evidence.firstPresentation->timeBase, Rounding::Exact);
    if (errorIf(combined) || std::get<Timestamp>(combined) != *evidence.firstPresentation) {
        return makeError(ErrorCode::TimestampUnreliable, "Observed presentation disagrees with the exact frame-plus-sample time.");
    }
    return std::get<Timestamp>(combined);
}

} // namespace

TimelineOrigin::TimelineOrigin(SourceId sourceId, TimelineRevision revision)
    : sourceId_(std::move(sourceId)), revision_(revision) {}

Result<TimelineOrigin> TimelineOrigin::fromMetadata(const MediaInfo& info) {
    try {
        if (info.sourceId.value().empty()) {
            return makeError(ErrorCode::InvalidArgument, "A timeline origin requires a source identity.");
        }
        TimelineOrigin result{info.sourceId, info.timelineRevision};
        if (completeNativeBinding(info)) result.sourceBinding_ = std::make_shared<const MediaInfo>(info);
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

Result<TimelineOrigin> TimelineOrigin::revisedFromDecodedStarts(
    const CollectedStartEvidence& evidence, TimelineRevision nextRevision, std::stop_token stop) const {
    try {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Decoded-start origin adoption was cancelled.");
        const auto& report = evidence.report();
        const auto& captured = report.sourceSnapshot;
        if (captured.sourceId != sourceId_ || captured.timelineRevision != revision_ || nextRevision <= revision_) {
            return makeError(ErrorCode::Conflict, "Decoded-start adoption requires this source/revision and a strictly newer revision.");
        }
        if (!sourceBinding_ || !samePhysicalBinding(*sourceBinding_, captured)) {
            return makeError(ErrorCode::Conflict, "Decoded-start adoption requires the same complete native source binding.");
        }
        if (const auto status = sameOrdinaryInventory(*sourceBinding_, captured); errorIf(status)) return *errorIf(status);
        if (const auto status = verifyBindingNow(captured, stop); errorIf(status)) return *errorIf(status);
        const auto ordinaryCount = static_cast<std::uint64_t>(std::count_if(
            captured.streams.begin(), captured.streams.end(), ordinaryAv));
        if (ordinaryCount != report.streams.size()) {
            return makeError(ErrorCode::TimestampUnreliable, "Decoded-start evidence does not cover every ordinary audio/video stream.");
        }

        std::optional<Timestamp> candidate;
        std::optional<std::int32_t> candidateStream;
        std::uint64_t observedCount = 0;
        std::uint64_t emptyCount = 0;
        for (std::size_t i = 0; i < report.streams.size(); ++i) {
            if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Decoded-start origin adoption was cancelled.");
            const auto& observation = report.streams[i];
            for (std::size_t j = 0; j < i; ++j) {
                if (report.streams[j].streamIndex == observation.streamIndex) {
                    return makeError(ErrorCode::Conflict, "Decoded-start evidence repeats an ordinary stream identity.");
                }
            }
            const auto found = std::find_if(captured.streams.begin(), captured.streams.end(), [&](const auto& stream) {
                return ordinaryAv(stream) && stream.index == observation.streamIndex && stream.type == observation.type;
            });
            if (found == captured.streams.end()) {
                return makeError(ErrorCode::Conflict, "Decoded-start evidence contains an unknown ordinary stream identity.");
            }
            if (observation.state == StreamStartState::EmptyAtEof) {
                if (observation.firstPresentation) {
                    return makeError(ErrorCode::TimestampUnreliable, "Presentation-empty evidence contains a conflicting start.");
                }
                ++emptyCount;
                continue;
            }
            if (observation.state != StreamStartState::Observed) {
                auto error = makeError(ErrorCode::TimestampUnreliable,
                    "An ordinary audio/video stream has unresolved first-presentation evidence.");
                error.sourceId = sourceId_.value();
                error.streamIndex = observation.streamIndex;
                return error;
            }
            const auto recomputed = observedPresentation(observation, *found);
            if (const auto* error = errorIf(recomputed)) return *error;
            const auto start = std::get<Timestamp>(recomputed);
            ++observedCount;
            bool choose = !candidate;
            if (candidate) {
                const auto compared = compareTimestamps(start, *candidate);
                if (const auto* error = errorIf(compared)) return *error;
                const auto order = std::get<std::strong_ordering>(compared);
                choose = order < 0 || (order == 0 && observation.streamIndex < *candidateStream);
            }
            if (choose) {
                candidate = start;
                candidateStream = observation.streamIndex;
            }
        }
        if (!candidate) {
            return makeError(ErrorCode::TimestampUnreliable, "No ordinary stream provides an observed first-presentation candidate.");
        }
        TimelineOrigin revised = *this;
        revised.revision_ = nextRevision;
        revised.state_ = OriginState::ObservedFirstPresentation;
        revised.origin_ = candidate;
        revised.basis_ = OriginBasis::DecodedFirstPresentations;
        revised.originStreamIndex_ = candidateStream;
        revised.candidateCount_ = observedCount;
        revised.ordinaryAvStreamCount_ = ordinaryCount;
        revised.streamsWithoutStart_ = emptyCount;
        if (const auto status = verifyBindingNow(captured, stop); errorIf(status)) return *errorIf(status);
        return revised;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while adopting decoded-start evidence.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while adopting decoded-start evidence.");
    }
}

Result<TimelineOrigin> TimelineOrigin::revisedFromTimelineEvidence(
    const CollectedTimelineEvidence& evidence, TimelineRevision nextRevision, std::stop_token stop) const {
    try {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Complete timeline origin adoption was cancelled.");
        const auto& report = evidence.report();
        const auto& captured = report.sourceSnapshot;
        if (captured.sourceId != sourceId_ || captured.timelineRevision != revision_ || nextRevision <= revision_) {
            return makeError(ErrorCode::Conflict, "Complete timeline adoption requires this source/revision and a strictly newer revision.");
        }
        if (!sourceBinding_ || !samePhysicalBinding(*sourceBinding_, captured)) {
            return makeError(ErrorCode::Conflict, "Complete timeline adoption requires the same complete native source binding.");
        }
        if (const auto status = sameOrdinaryInventory(*sourceBinding_, captured); errorIf(status)) return *errorIf(status);
        if (const auto status = verifyBindingNow(captured, stop); errorIf(status)) return *errorIf(status);
        const auto ordinaryCount = static_cast<std::uint64_t>(std::count_if(captured.streams.begin(), captured.streams.end(), ordinaryAv));
        if (!report.nativeQualified || report.budgetExhausted || !report.allStreamsComplete
            || report.streams.size() != ordinaryCount) {
            return makeError(ErrorCode::TimestampUnreliable, "Complete timeline evidence does not resolve every ordinary audio/video stream.");
        }
        std::optional<Timestamp> candidate;
        std::optional<std::int32_t> candidateStream;
        std::uint64_t presentCount = 0;
        std::uint64_t emptyCount = 0;
        for (std::size_t i = 0; i < report.streams.size(); ++i) {
            if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Complete timeline origin adoption was cancelled.");
            const auto& observation = report.streams[i];
            for (std::size_t j = 0; j < i; ++j) {
                if (report.streams[j].streamIndex == observation.streamIndex) {
                    return makeError(ErrorCode::Conflict, "Complete timeline evidence repeats an ordinary stream identity.");
                }
            }
            const auto found = std::find_if(captured.streams.begin(), captured.streams.end(), [&](const auto& stream) {
                return ordinaryAv(stream) && stream.index == observation.streamIndex && stream.type == observation.type;
            });
            if (found == captured.streams.end()) return makeError(ErrorCode::Conflict, "Complete timeline evidence contains an unknown stream.");
            if (!observation.demuxEof || !observation.decoderDrained
                || observation.packetsMatched != observation.decodedFrames) {
                return makeError(ErrorCode::TimestampUnreliable, "A timeline stream lacks true EOF/drain or complete Block/frame correspondence.");
            }
            if (observation.state == StreamTimelineState::EmptyAtEof) {
                if (observation.validPresentations != 0 || observation.validSamples != 0
                    || observation.minimumPresentation || observation.firstPresentation || observation.maximumAudioEnd) {
                    return makeError(ErrorCode::TimestampUnreliable, "A presentation-empty timeline stream contains conflicting evidence.");
                }
                ++emptyCount;
                continue;
            }
            if (observation.state != StreamTimelineState::Complete || !observation.minimumPresentation
                || !observation.rawTrackNumber || observation.validPresentations == 0) {
                return makeError(ErrorCode::TimestampUnreliable, "An ordinary stream lacks a complete presentation minimum.");
            }
            const auto& minimum = *observation.minimumPresentation;
            if (minimum.decodedIndex >= observation.decodedFrames || minimum.rawBlockOffset >= captured.fileSize
                || (observation.type == MediaType::Audio && minimum.sampleOffset >= minimum.decodedSamples)) {
                return makeError(ErrorCode::TimestampUnreliable, "A presentation minimum has invalid decoded frame or sample provenance.");
            }
            // Reuse the exact raw-frame-plus-sample validation. This local DTO
            // is derived only from the immutable, actually collected audit.
            StreamStartEvidence point;
            point.decodedFrames = observation.decodedFrames;
            point.originalPts = minimum.originalPts;
            point.bestEffortPts = minimum.bestEffortPts;
            point.timeBase = minimum.timeBase;
            point.rawFrameTimestamp = Timestamp{minimum.originalPts, minimum.timeBase};
            point.firstPresentation = minimum.time;
            point.sampleOffset = minimum.sampleOffset;
            point.sampleRate = minimum.sampleRate;
            point.validSamplesInFirstFrame = minimum.decodedSamples - minimum.sampleOffset;
            const auto recomputed = observedPresentation(point, *found);
            if (errorIf(recomputed)) return *errorIf(recomputed);
            const auto start = std::get<Timestamp>(recomputed);
            ++presentCount;
            bool choose = !candidate;
            if (candidate) {
                const auto compared = compareTimestamps(start, *candidate);
                if (errorIf(compared)) return *errorIf(compared);
                const auto order = std::get<std::strong_ordering>(compared);
                choose = order < 0 || (order == 0 && observation.streamIndex < *candidateStream);
            }
            if (choose) { candidate = start; candidateStream = observation.streamIndex; }
        }
        if (!candidate) return makeError(ErrorCode::TimestampUnreliable, "No ordinary stream provides a nonempty presentation minimum.");
        TimelineOrigin revised = *this;
        revised.revision_ = nextRevision;
        revised.state_ = OriginState::VerifiedPresentationMinimum;
        revised.origin_ = candidate;
        revised.basis_ = OriginBasis::CompletePresentations;
        revised.originStreamIndex_ = candidateStream;
        revised.candidateCount_ = presentCount;
        revised.ordinaryAvStreamCount_ = ordinaryCount;
        revised.streamsWithoutStart_ = emptyCount;
        if (const auto status = verifyBindingNow(captured, stop); errorIf(status)) return *errorIf(status);
        return revised;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while adopting complete timeline evidence.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while adopting complete timeline evidence.");
    }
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
    std::optional<VideoEndEvidence> verifiedVideoEnd{};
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

Status FrameIndexStore::acceptVerifiedVideoEnd(const VideoEndEvidence& evidence) {
    if (!canReplayLocally() || impl_->hasTimestampIssues || impl_->lastRecord == nullptr
        || !impl_->lastRecord->reliableStart) {
        return makeError(ErrorCode::TimestampUnreliable,
            "A verified final video boundary requires a complete ordered original-PTS index with replay proofs.");
    }
    const auto start = compareTimestamps(evidence.lastFrameStart, *impl_->lastRecord->reliableStart);
    if (const auto* error = errorIf(start)) return *error;
    if (std::get<std::strong_ordering>(start) != 0 || evidence.explicitDuration.ticks <= 0
        || evidence.rawTrackNumber == 0 || evidence.basis != VideoEndBasis::ExplicitMatroskaBlockDuration) {
        return makeError(ErrorCode::Conflict, "Final video evidence does not describe the accepted last frame.");
    }
    const auto calculated = subtractTimestamps(evidence.lastFrameStart,
        Timestamp{-evidence.explicitDuration.ticks, evidence.explicitDuration.timeBase},
        evidence.endExclusive.timeBase, Rounding::Exact);
    if (const auto* error = errorIf(calculated)) return *error;
    if (std::get<Timestamp>(calculated) != evidence.endExclusive) {
        return makeError(ErrorCode::Conflict, "Final video evidence has an inconsistent exact duration.");
    }
    if (impl_->verifiedVideoEnd && *impl_->verifiedVideoEnd != evidence) {
        return makeError(ErrorCode::Conflict, "A verified final video boundary cannot be replaced with different evidence.");
    }
    // Both assignments are fixed values and cannot throw. No public duration
    // hint or synthetic completed index can invoke this private commit.
    impl_->lastRecord->endExclusive = evidence.endExclusive;
    impl_->verifiedVideoEnd = evidence;
    return success();
}

const TimelineOrigin& FrameIndexStore::origin() const noexcept { return impl_->origin; }
std::int32_t FrameIndexStore::streamIndex() const noexcept { return impl_->streamIndex; }
FrameIndex FrameIndexStore::count() const noexcept { return impl_->count; }
std::uint64_t FrameIndexStore::allocatedBytes() const noexcept { return impl_->allocatedBytes; }
IndexCompletion FrameIndexStore::completion() const noexcept { return impl_->completion; }
bool FrameIndexStore::hasTimestampIssues() const noexcept { return impl_->hasTimestampIssues; }
std::optional<VideoEndEvidence> FrameIndexStore::verifiedVideoEnd() const noexcept { return impl_->verifiedVideoEnd; }
bool FrameIndexStore::canReplayLocally() const noexcept {
    return impl_->completion == IndexCompletion::Complete && impl_->count != 0 && impl_->localReplayEvidence;
}

} // namespace acgv::media
