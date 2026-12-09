#include "acgv/media/indexed_reader.hpp"
#include "acgv/media/frame_locator.hpp"
#include "acgv/media/start_evidence.hpp"
#include "acgv/media/timeline_evidence.hpp"
#include "acgv/core/checked.hpp"

#include "ffmpeg_internal.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <algorithm>
#include <array>
#include <exception>
#include <new>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace acgv::media {
namespace {

bool identicalKey(const FrameKey& lhs, const FrameKey& rhs) noexcept {
    return sameTimeline(lhs, rhs) && lhs.displayIndex == rhs.displayIndex
        && lhs.originalPts == rhs.originalPts && lhs.bestEffortPts == rhs.bestEffortPts
        && lhs.timeBase == rhs.timeBase && lhs.timestampQuality == rhs.timestampQuality;
}

bool identicalUnanchoredKey(const FrameKey& lhs, const FrameKey& rhs) noexcept {
    return !lhs.displayIndex && sameTimeline(lhs, rhs)
        && lhs.originalPts == rhs.originalPts && lhs.bestEffortPts == rhs.bestEffortPts
        && lhs.timeBase == rhs.timeBase && lhs.timestampQuality == rhs.timestampQuality;
}

Result<std::array<std::uint8_t, 32>> frameDigest(const BgrFrame& frame, std::stop_token stop) {
    if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Frame-proof hashing cancelled.");
    if (!frame.pixels) return makeError(ErrorCode::InternalError, "A replay proof requires owned BGR pixels.");
    const auto release = [](AVSHA* context) { av_free(context); };
    const std::unique_ptr<AVSHA, decltype(release)> hash{av_sha_alloc(), release};
    if (!hash) return makeError(ErrorCode::ResourceExhausted, "Unable to allocate frame-proof digest state.");
    if (av_sha_init(hash.get(), 256) != 0) return makeError(ErrorCode::InternalError, "Unable to initialize SHA-256 frame proof.");
    const auto integer = [&](std::uint64_t value) {
        std::array<std::uint8_t, 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            bytes[bytes.size() - 1 - i] = static_cast<std::uint8_t>(value & 0xffU);
            value >>= 8U;
        }
        av_sha_update(hash.get(), bytes.data(), bytes.size());
    };
    const auto text = [&](std::string_view value) {
        integer(static_cast<std::uint64_t>(value.size()));
        if (!value.empty()) av_sha_update(hash.get(), reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
    };
    text("acgv:bgr-replay-proof:v1");
    integer(static_cast<std::uint64_t>(frame.width));
    integer(static_cast<std::uint64_t>(frame.height));
    integer(static_cast<std::uint64_t>(frame.stride));
    integer(frame.sampleAspectRatio ? 1U : 0U);
    if (frame.sampleAspectRatio) {
        integer(static_cast<std::uint64_t>(frame.sampleAspectRatio->num));
        integer(static_cast<std::uint64_t>(frame.sampleAspectRatio->den));
    }
    text(frame.sourcePixelFormat);
    text(frame.colorMatrix);
    text(frame.colorRange);
    text(frame.colorPrimaries);
    text(frame.colorTransfer);
    text(frame.chromaLocation);
    integer(static_cast<std::uint64_t>(frame.pixels->size()));
    for (std::size_t offset = 0; offset < frame.pixels->size();) {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Frame-proof hashing cancelled.");
        constexpr std::size_t blockBytes = 1024U * 1024U;
        const auto remaining = frame.pixels->size() - offset;
        const auto count = remaining < blockBytes ? remaining : blockBytes;
        av_sha_update(hash.get(), frame.pixels->data() + offset, count);
        offset += count;
    }
    std::array<std::uint8_t, 32> result{};
    av_sha_final(hash.get(), result.data());
    return result;
}

bool identicalPhysicalSnapshot(const MediaInfo& lhs, const MediaInfo& rhs) noexcept {
    return lhs.sourceId == rhs.sourceId
        && lhs.sourcePath == rhs.sourcePath && lhs.fileSize == rhs.fileSize
        && lhs.fileIdentity == rhs.fileIdentity && lhs.lastModified == rhs.lastModified
        && lhs.containerName == rhs.containerName;
}

bool identicalSnapshot(const MediaInfo& lhs, const MediaInfo& rhs) noexcept {
    return lhs.timelineRevision == rhs.timelineRevision && identicalPhysicalSnapshot(lhs, rhs);
}

bool sameOrdinaryInventory(const MediaInfo& lhs, const MediaInfo& rhs) noexcept {
    const auto ordinary = [](const StreamInfo& stream) {
        return !stream.attachedPicture && (stream.type == MediaType::Video || stream.type == MediaType::Audio);
    };
    if (std::count_if(lhs.streams.begin(), lhs.streams.end(), ordinary)
        != std::count_if(rhs.streams.begin(), rhs.streams.end(), ordinary)) return false;
    for (const auto& expected : lhs.streams) {
        if (!ordinary(expected)) continue;
        const auto found = std::find_if(rhs.streams.begin(), rhs.streams.end(), [&](const auto& stream) {
            return ordinary(stream) && stream.index == expected.index;
        });
        if (found == rhs.streams.end() || expected.type != found->type || expected.codecId != found->codecId
            || expected.codecName != found->codecName || expected.timeBase != found->timeBase
            || expected.width != found->width || expected.height != found->height
            || expected.sampleRate != found->sampleRate || expected.channels != found->channels) return false;
    }
    return true;
}

Error replayConflict(const SourceId& source, const char* message) {
    auto error = makeError(ErrorCode::Conflict, message);
    error.sourceId = source.value();
    error.fieldPath = "index.replay";
    return error;
}

} // namespace

struct IndexedVideoReader::Impl {
    MediaInfo information;
    std::unique_ptr<SequentialVideoReader> sequential;
    std::unique_ptr<FrameIndexStore> index;
    SourceSpec source;
    ReaderOptions options;
    std::optional<Error> terminalError{};
    std::optional<EndOfStream> eof{};

    Impl(std::unique_ptr<SequentialVideoReader> reader, std::unique_ptr<FrameIndexStore> store,
        SourceSpec input, ReaderOptions settings)
        : information(reader->info()), sequential(std::move(reader)), index(std::move(store)),
          source(std::move(input)), options(settings) {}

    Result<ReadOutcome> fail(Error error) {
        if (index->completion() == IndexCompletion::Building) {
            const auto terminal = error.code == ErrorCode::Cancelled
                ? IndexCompletion::Cancelled : IndexCompletion::Failed;
            const auto marked = index->markIncomplete(terminal);
            if (const auto* failure = errorIf(marked)) {
                terminalError = *failure;
                sequential.reset();
                return *terminalError;
            }
        }
        terminalError = std::move(error);
        sequential.reset();
        return *terminalError;
    }
};

IndexedVideoReader::IndexedVideoReader(std::unique_ptr<Impl> implementation) : impl_(std::move(implementation)) {}
IndexedVideoReader::~IndexedVideoReader() = default;

Result<std::unique_ptr<IndexedVideoReader>> IndexedVideoReader::open(
    const SourceSpec& source, ReaderOptions readerOptions, IndexBudget indexBudget, std::stop_token stop) {
    try {
        if (stop.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Opening indexed media cancelled.");
        }
        auto opened = SequentialVideoReader::open(source, readerOptions, stop);
        if (const auto* error = errorIf(opened)) return *error;
        auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
        const auto& information = reader->info();
        if (!information.defaultVideoStream) {
            return makeError(ErrorCode::InternalError, "An open sequential reader has no selected video stream.");
        }
        auto selectedOrigin = TimelineOrigin::fromMetadata(information);
        if (const auto* error = errorIf(selectedOrigin)) return *error;
        auto allocated = FrameIndexStore::create(std::get<TimelineOrigin>(selectedOrigin),
            *information.defaultVideoStream, indexBudget);
        if (const auto* error = errorIf(allocated)) return *error;
        auto index = std::get<std::unique_ptr<FrameIndexStore>>(std::move(allocated));
        // Persist the effective stream, not a future default-selection decision.
        readerOptions.videoStreamIndex = *information.defaultVideoStream;
        SourceSpec normalized{information.sourcePath, information.sourceId, information.timelineRevision};
        auto implementation = std::make_unique<Impl>(std::move(reader), std::move(index),
            std::move(normalized), readerOptions);
        return std::unique_ptr<IndexedVideoReader>{new IndexedVideoReader{std::move(implementation)}};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while opening indexed media.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while opening indexed media.");
    }
}

const MediaInfo& IndexedVideoReader::info() const noexcept { return impl_->information; }
const FrameIndexStore& IndexedVideoReader::index() const noexcept { return *impl_->index; }

Result<EndOfMedia> IndexedVideoReader::verifyEndOfMedia(std::stop_token stop) {
    try {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Final video-boundary verification was cancelled.");
        if (const auto status = detail::verifySourceSnapshot(impl_->information); errorIf(status)) return *errorIf(status);
        const auto& index = *impl_->index;
        if (!impl_->eof || impl_->terminalError || impl_->eof->decodedFrames != index.count()
            || !index.canReplayLocally() || index.hasTimestampIssues()) {
            return makeError(ErrorCode::TimestampUnreliable,
                "A final video boundary requires true EOF and a complete ordered original-PTS index with one format epoch and replay proofs.");
        }
        const StreamInfo* selected = nullptr;
        std::uint64_t videos = 0;
        std::uint64_t audios = 0;
        for (const auto& stream : impl_->information.streams) {
            if (stream.type == MediaType::Video && !stream.attachedPicture) {
                ++videos;
                if (stream.index == index.streamIndex()) selected = &stream;
            }
            if (stream.type == MediaType::Audio) ++audios;
        }
        if (videos != 1 || selected == nullptr || selected->codecId != AV_CODEC_ID_FFV1) {
            return makeError(ErrorCode::Unsupported,
                "Native final video-boundary verification currently requires exactly one ordinary FFV1 video stream.");
        }
        auto opened = detail::InputSession::open(impl_->source, impl_->options, stop);
        if (const auto* error = errorIf(opened)) return *error;
        auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
        auto metadata = input->metadata();
        if (const auto* error = errorIf(metadata)) return *error;
        const auto& observed = std::get<MediaInfo>(metadata);
        if (!identicalSnapshot(impl_->information, observed)
            || observed.defaultVideoStream != impl_->information.defaultVideoStream
            || !sameOrdinaryInventory(impl_->information, observed)) {
            return replayConflict(impl_->source.sourceId, "The source snapshot or stream inventory changed during final-boundary verification.");
        }
        FrameIndex matched = 0;
        std::optional<detail::MatroskaVideoBlockTiming> lastBlock;
        const detail::MatroskaVideoBlockVisitor visitor = [&](const detail::MatroskaVideoBlockTiming& block) -> Status {
            if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Matching native video blocks was cancelled.");
            if (!block.unlaced || block.ordinal != matched || matched >= index.count()) {
                return makeError(ErrorCode::TimestampUnreliable,
                    "Native video Blocks do not have a one-to-one ordered correspondence with the decoded index.");
            }
            if (lastBlock && lastBlock->explicitDuration) {
                const auto duration = *lastBlock->explicitDuration;
                if (duration.ticks < 0) return makeError(ErrorCode::TimestampUnreliable,
                    "A previous native video Block has an invalid explicit duration.");
                const auto previousEnd = subtractTimestamps(lastBlock->start,
                    Timestamp{-duration.ticks, duration.timeBase}, block.start.timeBase, Rounding::Exact);
                if (const auto* error = errorIf(previousEnd)) return *error;
                const auto order = compareTimestamps(std::get<Timestamp>(previousEnd), block.start);
                if (const auto* error = errorIf(order)) return *error;
                if (std::get<std::strong_ordering>(order) > 0) return makeError(ErrorCode::TimestampUnreliable,
                    "A previous explicit BlockDuration overlaps the next video start; its presentation semantics are unverified.");
            }
            const auto indexed = index.record(matched);
            if (const auto* error = errorIf(indexed)) return *error;
            const auto& frame = std::get<FrameIndexRecord>(indexed);
            if (frame.timeStatus != IndexedTimeStatus::Reliable || frame.issues != FrameTimeIssue::None
                || !frame.originalPts || frame.timestampQuality != TimestampQuality::Original || !frame.replayProof) {
                return makeError(ErrorCode::TimestampUnreliable, "A decoded frame lacks the original timestamp and proof required by its native Block.");
            }
            const auto compared = compareTimestamps(Timestamp{*frame.originalPts, frame.timeBase}, block.start);
            if (const auto* error = errorIf(compared)) return *error;
            if (std::get<std::strong_ordering>(compared) != 0) {
                return makeError(ErrorCode::TimestampUnreliable, "A native video Block start differs from the original decoded frame timestamp.");
            }
            lastBlock = block;
            ++matched;
            return success();
        };
        auto inspected = input->videoTail(visitor);
        if (const auto* error = errorIf(inspected)) return *error;
        const auto& report = std::get<detail::MatroskaVideoTailReport>(inspected);
        if (!report.qualified || !report.timing.complete || !report.timing.videoClockExact
            || report.timing.ordinaryVideoTracks != videos || report.timing.ordinaryAudioTracks != audios
            || report.videoBlockCount != index.count() || matched != index.count()
            || !lastBlock || !report.lastStart || !report.lastExplicitDuration || !report.endExclusive
            || !report.lastBlockOffset || !lastBlock->explicitDuration) {
            return makeError(ErrorCode::TimestampUnreliable,
                "The final video boundary lacks complete native timing evidence: " + report.reason);
        }
        if (*report.lastStart != lastBlock->start || *report.lastExplicitDuration != *lastBlock->explicitDuration
            || *report.lastBlockOffset != lastBlock->physicalBlockOffset) {
            return makeError(ErrorCode::Conflict, "Native final Block evidence changed during verification.");
        }
        const VideoEndEvidence evidence{*report.endExclusive, *report.lastStart, *report.lastExplicitDuration,
            *report.lastBlockOffset, lastBlock->trackNumber};
        // Allocate the returned identity before committing any index metadata.
        // The commit and subsequent return move are nonthrowing fixed/move work.
        static_assert(std::is_nothrow_move_constructible_v<EndOfMedia>);
        Result<EndOfMedia> result{EndOfMedia{impl_->source.sourceId, index.streamIndex(),
            impl_->source.timelineRevision, index.count(), evidence}};
        if (const auto status = input->checkState(); errorIf(status)) return *errorIf(status);
        if (const auto status = detail::verifySourceSnapshot(impl_->information); errorIf(status)) return *errorIf(status);
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Final video-boundary verification was cancelled.");
        const auto committed = impl_->index->acceptVerifiedVideoEnd(evidence);
        if (const auto* error = errorIf(committed)) return *error;
        return result;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while verifying the final video boundary.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception during final video-boundary verification.");
    }
}

Result<std::unique_ptr<IndexedVideoReader>> IndexedVideoReader::reopenWithDecodedOrigin(
    const CollectedStartEvidence& evidence, TimelineRevision nextRevision,
    IndexBudget indexBudget, std::stop_token stop) const {
    try {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Preparing a revised indexed reader was cancelled.");
        if (!identicalSnapshot(impl_->information, evidence.report().sourceSnapshot)) {
            return replayConflict(impl_->source.sourceId, "Decoded-origin evidence belongs to a different source snapshot or revision.");
        }
        auto adopted = impl_->index->origin().revisedFromDecodedStarts(evidence, nextRevision, stop);
        if (const auto* error = errorIf(adopted)) return *error;
        SourceSpec revisedSource{impl_->source.path, impl_->source.sourceId, nextRevision};
        auto opened = SequentialVideoReader::open(revisedSource, impl_->options, stop);
        if (const auto* error = errorIf(opened)) return *error;
        auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
        const auto& information = reader->info();
        if (information.timelineRevision != nextRevision || !identicalPhysicalSnapshot(impl_->information, information)
            || information.defaultVideoStream != impl_->information.defaultVideoStream
            || !sameOrdinaryInventory(impl_->information, information)) {
            return replayConflict(impl_->source.sourceId, "Source snapshot, selected video or ordinary stream inventory changed while reopening.");
        }
        auto allocated = FrameIndexStore::create(std::get<TimelineOrigin>(adopted), impl_->index->streamIndex(), indexBudget);
        if (const auto* error = errorIf(allocated)) return *error;
        auto store = std::get<std::unique_ptr<FrameIndexStore>>(std::move(allocated));
        if (const auto status = detail::verifySourceSnapshot(information); errorIf(status)) return *errorIf(status);
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Preparing a revised indexed reader was cancelled.");
        auto implementation = std::make_unique<Impl>(std::move(reader), std::move(store),
            std::move(revisedSource), impl_->options);
        return std::unique_ptr<IndexedVideoReader>{new IndexedVideoReader{std::move(implementation)}};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while preparing a revised indexed reader.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while preparing a revised indexed reader.");
    }
}

Result<std::unique_ptr<IndexedVideoReader>> IndexedVideoReader::reopenWithAuditedOrigin(
    const CollectedTimelineEvidence& evidence, TimelineRevision nextRevision,
    IndexBudget indexBudget, std::stop_token stop) const {
    try {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Preparing a revised indexed reader was cancelled.");
        if (!identicalSnapshot(impl_->information, evidence.report().sourceSnapshot)) {
            return replayConflict(impl_->source.sourceId, "Complete timeline evidence belongs to a different source snapshot or revision.");
        }
        auto adopted = impl_->index->origin().revisedFromTimelineEvidence(evidence, nextRevision, stop);
        if (const auto* error = errorIf(adopted)) return *error;
        SourceSpec revisedSource{impl_->source.path, impl_->source.sourceId, nextRevision};
        auto opened = SequentialVideoReader::open(revisedSource, impl_->options, stop);
        if (const auto* error = errorIf(opened)) return *error;
        auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
        const auto& information = reader->info();
        if (information.timelineRevision != nextRevision || !identicalPhysicalSnapshot(impl_->information, information)
            || information.defaultVideoStream != impl_->information.defaultVideoStream
            || !sameOrdinaryInventory(impl_->information, information)) {
            return replayConflict(impl_->source.sourceId, "Source snapshot, selected video or ordinary stream inventory changed while reopening.");
        }
        auto allocated = FrameIndexStore::create(std::get<TimelineOrigin>(adopted), impl_->index->streamIndex(), indexBudget);
        if (const auto* error = errorIf(allocated)) return *error;
        auto store = std::get<std::unique_ptr<FrameIndexStore>>(std::move(allocated));
        if (const auto status = detail::verifySourceSnapshot(information); errorIf(status)) return *errorIf(status);
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Preparing a revised indexed reader was cancelled.");
        auto implementation = std::make_unique<Impl>(std::move(reader), std::move(store),
            std::move(revisedSource), impl_->options);
        return std::unique_ptr<IndexedVideoReader>{new IndexedVideoReader{std::move(implementation)}};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while preparing a revised indexed reader.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while preparing a revised indexed reader.");
    }
}

Result<ReadOutcome> IndexedVideoReader::readNext(std::stop_token stop) {
    try {
        if (impl_->terminalError) return *impl_->terminalError;
        if (impl_->eof) return ReadOutcome{*impl_->eof};
        auto read = impl_->sequential->readNext(stop);
        if (const auto* error = errorIf(read)) return impl_->fail(*error);
        auto outcome = std::get<ReadOutcome>(std::move(read));
        if (const auto* frame = std::get_if<BgrFrame>(&outcome)) {
            const auto digest = frameDigest(*frame, stop);
            if (const auto* error = errorIf(digest)) return impl_->fail(*error);
            const FrameReplayProof proof{std::get<std::array<std::uint8_t, 32>>(digest), frame->randomAccessCandidate};
            const auto appended = impl_->index->append(frame->key, frame->formatEpoch, frame->duration, proof);
            if (const auto* error = errorIf(appended)) return impl_->fail(*error);
        } else {
            const auto end = std::get<EndOfStream>(outcome);
            const auto finished = impl_->index->finish(end.decodedFrames);
            if (const auto* error = errorIf(finished)) return impl_->fail(*error);
            impl_->eof = end;
            impl_->sequential.reset();
        }
        return outcome;
    } catch (const std::bad_alloc&) {
        return impl_->fail(makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while indexing a frame."));
    } catch (const std::exception&) {
        return impl_->fail(makeError(ErrorCode::InternalError, "Unexpected exception while indexing a frame."));
    }
}

Result<BgrFrame> IndexedVideoReader::replayFrame(const FrameKey& target, std::stop_token stop) const {
    try {
        auto located = locateFrame(target, FrameLocationOptions{false, 0}, stop);
        if (const auto* error = errorIf(located)) return *error;
        return std::move(std::get<LocatedFrame>(located).frame);
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed during indexed replay.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception during indexed replay.");
    }
}

Result<LocatedFrame> IndexedVideoReader::locateFrame(
    const FrameKey& target, FrameLocationOptions options, std::stop_token stop) const {
    try {
        if (stop.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Indexed frame replay cancelled.");
        }
        if (const auto validation = validateFrameKey(target); errorIf(validation) != nullptr) return *errorIf(validation);
        if (target.sourceId != impl_->source.sourceId || target.timelineRevision != impl_->source.timelineRevision
            || target.streamIndex != impl_->index->streamIndex()) {
            return replayConflict(impl_->source.sourceId, "Replay target belongs to another source, stream, or timeline revision.");
        }
        if (!target.displayIndex) {
            return makeError(ErrorCode::InvalidArgument, "Indexed replay requires a known display index.");
        }
        const auto stored = impl_->index->frameKey(*target.displayIndex);
        if (const auto* error = errorIf(stored)) return *error;
        if (!identicalKey(target, std::get<FrameKey>(stored))) {
            return replayConflict(impl_->source.sourceId, "Replay target differs from the accepted index's raw frame identity.");
        }
        if (const auto valid = detail::verifySourceSnapshot(info()); errorIf(valid) != nullptr) return *errorIf(valid);
        const auto openIndependent = [&]() -> Result<std::unique_ptr<SequentialVideoReader>> {
            auto opened = SequentialVideoReader::open(impl_->source, impl_->options, stop);
            if (const auto* error = errorIf(opened)) return *error;
            auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
            if (!identicalSnapshot(info(), reader->info())) {
                return replayConflict(impl_->source.sourceId, "SourceChanged: replay opened a different source snapshot.");
            }
            return reader;
        };
        FrameIndex attemptedFrames = 0;
        std::optional<FrameIndex> attemptedAnchor;
        const auto fromStart = [&](ReplayFallback reason) -> Result<LocatedFrame> {
            const auto total = checkedAdd(attemptedFrames, *target.displayIndex + 1);
            if (errorIf(total)) return makeError(ErrorCode::ResourceExhausted, "Frame-location work counter exhausted.");
            auto opened = openIndependent();
            if (const auto* error = errorIf(opened)) return *error;
            auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
            for (FrameIndex position = 0;; ++position) {
                auto read = reader->readNext(stop);
                if (const auto* error = errorIf(read)) return *error;
                auto* frame = std::get_if<BgrFrame>(&std::get<ReadOutcome>(read));
                if (frame == nullptr) return replayConflict(impl_->source.sourceId, "Replay reached EOF before the accepted target frame.");
                const auto expectedKey = impl_->index->frameKey(position);
                if (const auto* error = errorIf(expectedKey)) return *error;
                const auto expectedRecord = impl_->index->record(position);
                if (const auto* error = errorIf(expectedRecord)) return *error;
                const auto& record = std::get<FrameIndexRecord>(expectedRecord);
                const auto digest = frameDigest(*frame, stop);
                if (const auto* error = errorIf(digest)) return *error;
                if (!identicalKey(frame->key, std::get<FrameKey>(expectedKey)) || frame->formatEpoch != record.formatEpoch
                    || !record.replayProof || std::get<std::array<std::uint8_t, 32>>(digest) != record.replayProof->contentDigest) {
                    return replayConflict(impl_->source.sourceId, "Replay did not reproduce the accepted frame identity, format, or pixel proof.");
                }
                if (position == *target.displayIndex) {
                    if (const auto valid = detail::verifySourceSnapshot(info()); errorIf(valid) != nullptr) return *errorIf(valid);
                    return LocatedFrame{std::move(*frame), FrameLocationMethod::FromStart,
                        std::get<FrameIndex>(total), attemptedAnchor, reason};
                }
            }
        };
        if (!options.tryRandomAccess) return fromStart(ReplayFallback::Disabled);
        if (impl_->index->completion() != IndexCompletion::Complete) return fromStart(ReplayFallback::IncompleteIndex);
        if (!impl_->index->canReplayLocally()) return fromStart(ReplayFallback::UnverifiedIndex);
        const auto targetRecord = impl_->index->record(*target.displayIndex);
        if (const auto* error = errorIf(targetRecord)) return *error;
        const auto anchor = std::get<FrameIndexRecord>(targetRecord).precedingRandomAccess;
        if (!anchor || *anchor == 0) return fromStart(ReplayFallback::NoLaterKeyFrame);
        if (options.maxRandomAccessFrames == 0) return fromStart(ReplayFallback::AttemptBudget);
        const auto anchorRecord = impl_->index->record(*anchor);
        if (const auto* error = errorIf(anchorRecord)) return *error;
        const auto anchorTime = std::get<FrameIndexRecord>(anchorRecord).reliableStart;
        if (!anchorTime) return fromStart(ReplayFallback::UnverifiedIndex);
        attemptedAnchor = anchor;
        auto opened = openIndependent();
        if (const auto* error = errorIf(opened)) return *error;
        auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
        const auto fallback = [&](ReplayFallback reason) -> Result<LocatedFrame> {
            // Release every tentative decoder/packet before reopening fallback.
            reader.reset();
            return fromStart(reason);
        };
        if (const auto sought = reader->seekForReplay(*anchorTime, stop); errorIf(sought) != nullptr) {
            const auto* error = errorIf(sought);
            if (error->code != ErrorCode::Unsupported) return *error;
            return fallback(ReplayFallback::SeekRejected);
        }
        std::optional<FrameIndex> position;
        while (attemptedFrames < options.maxRandomAccessFrames) {
            auto read = reader->readNext(stop);
            if (const auto* error = errorIf(read)) {
                if (error->code == ErrorCode::DecodeError || error->code == ErrorCode::TimestampUnreliable
                    || error->code == ErrorCode::Unsupported) return fallback(ReplayFallback::AlignmentRejected);
                return *error;
            }
            auto* frame = std::get_if<BgrFrame>(&std::get<ReadOutcome>(read));
            if (frame == nullptr) return fallback(ReplayFallback::AlignmentRejected);
            ++attemptedFrames;
            if (!position) {
                if (!frame->key.originalPts) return fallback(ReplayFallback::AlignmentRejected);
                const auto aligned = frameAtOrAfter(*impl_->index, Timestamp{*frame->key.originalPts, frame->key.timeBase});
                if (const auto* error = errorIf(aligned)) {
                    if (error->code == ErrorCode::ResourceExhausted || error->code == ErrorCode::InternalError) return *error;
                    return fallback(ReplayFallback::AlignmentRejected);
                }
                const auto& key = std::get<FrameKey>(aligned);
                if (!key.displayIndex || *key.displayIndex > *anchor) return fallback(ReplayFallback::AlignmentRejected);
                position = key.displayIndex;
            }
            const auto expectedKey = impl_->index->frameKey(*position);
            if (const auto* error = errorIf(expectedKey)) return *error;
            const auto expectedRecord = impl_->index->record(*position);
            if (const auto* error = errorIf(expectedRecord)) return *error;
            const auto& record = std::get<FrameIndexRecord>(expectedRecord);
            const auto digest = frameDigest(*frame, stop);
            if (const auto* error = errorIf(digest)) return *error;
            if (!identicalUnanchoredKey(frame->key, std::get<FrameKey>(expectedKey))
                || frame->formatEpoch != record.formatEpoch || !record.replayProof
                || std::get<std::array<std::uint8_t, 32>>(digest) != record.replayProof->contentDigest) {
                return fallback(ReplayFallback::AlignmentRejected);
            }
            if (*position == *target.displayIndex) {
                if (const auto valid = detail::verifySourceSnapshot(info()); errorIf(valid) != nullptr) return *errorIf(valid);
                frame->key = std::get<FrameKey>(expectedKey);
                return LocatedFrame{std::move(*frame), FrameLocationMethod::RandomAccess,
                    attemptedFrames, attemptedAnchor, ReplayFallback::None};
            }
            ++*position;
        }
        return fallback(ReplayFallback::AttemptBudget);
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed during indexed replay.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception during indexed replay.");
    }
}

} // namespace acgv::media
