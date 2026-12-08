#include "acgv/media/indexed_reader.hpp"

#include "ffmpeg_internal.hpp"

#include <exception>
#include <new>
#include <optional>
#include <utility>

namespace acgv::media {
namespace {

bool identicalKey(const FrameKey& lhs, const FrameKey& rhs) noexcept {
    return sameTimeline(lhs, rhs) && lhs.displayIndex == rhs.displayIndex
        && lhs.originalPts == rhs.originalPts && lhs.bestEffortPts == rhs.bestEffortPts
        && lhs.timeBase == rhs.timeBase && lhs.timestampQuality == rhs.timestampQuality;
}

bool identicalSnapshot(const MediaInfo& lhs, const MediaInfo& rhs) noexcept {
    return lhs.sourceId == rhs.sourceId && lhs.timelineRevision == rhs.timelineRevision
        && lhs.sourcePath == rhs.sourcePath && lhs.fileSize == rhs.fileSize
        && lhs.fileIdentity == rhs.fileIdentity && lhs.lastModified == rhs.lastModified;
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

Result<ReadOutcome> IndexedVideoReader::readNext(std::stop_token stop) {
    try {
        if (impl_->terminalError) return *impl_->terminalError;
        if (impl_->eof) return ReadOutcome{*impl_->eof};
        auto read = impl_->sequential->readNext(stop);
        if (const auto* error = errorIf(read)) return impl_->fail(*error);
        auto outcome = std::get<ReadOutcome>(std::move(read));
        if (const auto* frame = std::get_if<BgrFrame>(&outcome)) {
            const auto appended = impl_->index->append(frame->key, frame->formatEpoch, frame->duration);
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
        auto opened = SequentialVideoReader::open(impl_->source, impl_->options, stop);
        if (const auto* error = errorIf(opened)) return *error;
        auto reader = std::get<std::unique_ptr<SequentialVideoReader>>(std::move(opened));
        if (!identicalSnapshot(info(), reader->info())) {
            return replayConflict(impl_->source.sourceId, "SourceChanged: replay opened a different source snapshot.");
        }
        FrameIndex position = 0;
        for (;;) {
            auto read = reader->readNext(stop);
            if (const auto* error = errorIf(read)) return *error;
            auto& outcome = std::get<ReadOutcome>(read);
            auto* frame = std::get_if<BgrFrame>(&outcome);
            if (frame == nullptr) {
                return replayConflict(impl_->source.sourceId, "Replay reached EOF before the accepted target frame.");
            }
            const auto expectedKey = impl_->index->frameKey(position);
            if (const auto* error = errorIf(expectedKey)) return *error;
            const auto expectedRecord = impl_->index->record(position);
            if (const auto* error = errorIf(expectedRecord)) return *error;
            if (!identicalKey(frame->key, std::get<FrameKey>(expectedKey))
                || frame->formatEpoch != std::get<FrameIndexRecord>(expectedRecord).formatEpoch) {
                return replayConflict(impl_->source.sourceId, "Replay did not reproduce the accepted prefix frame identity or format epoch.");
            }
            if (position == *target.displayIndex) {
                if (const auto valid = detail::verifySourceSnapshot(info()); errorIf(valid) != nullptr) return *errorIf(valid);
                return std::move(*frame);
            }
            ++position;
        }
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed during indexed replay.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception during indexed replay.");
    }
}

} // namespace acgv::media
