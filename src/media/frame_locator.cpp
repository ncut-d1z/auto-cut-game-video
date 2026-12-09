#include "acgv/media/frame_locator.hpp"

#include "acgv/media/timeline.hpp"

#include <exception>
#include <new>

namespace acgv::media {

Result<FrameKey> frameAtOrAfter(const FrameIndexStore& index, Timestamp rawMediaTime) {
    try {
        const auto validBase = makeTimeBase(rawMediaTime.timeBase.num, rawMediaTime.timeBase.den);
        if (const auto* error = errorIf(validBase)) return *error;
        if (index.completion() != IndexCompletion::Complete) {
            return makeError(ErrorCode::TimestampUnreliable,
                "Exact time lookup requires a completed sequential index.");
        }
        const auto count = index.count();
        if (count == 0) {
            return makeError(ErrorCode::InvalidArgument,
                "A completed empty index has no displayed frame to locate.");
        }
        if (index.hasTimestampIssues()) {
            return makeError(ErrorCode::TimestampUnreliable,
                "Exact time lookup requires reliable timestamps across the complete sequence.");
        }
        for (FrameIndex position = 0; position < count; ++position) {
            const auto found = index.record(position);
            if (const auto* error = errorIf(found)) return *error;
            const auto& record = std::get<FrameIndexRecord>(found);
            if (record.timeStatus != IndexedTimeStatus::Reliable || !record.reliableStart
                || record.issues != FrameTimeIssue::None) {
                return makeError(ErrorCode::TimestampUnreliable,
                    "An indexed frame has no reliable start for exact time lookup.");
            }
            const auto compared = compareTimestamps(*record.reliableStart, rawMediaTime);
            if (const auto* error = errorIf(compared)) return *error;
            if (std::get<std::strong_ordering>(compared) >= 0) return index.frameKey(position);
        }
        return makeError(ErrorCode::TimestampUnreliable,
            "The request is later than the last indexed frame start; a frame-only lookup cannot return EndOfMedia.");
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted,
            "Allocation failed while returning an indexed frame identity.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError,
            "Unexpected exception during exact indexed time lookup.");
    }
}

Result<FrameBoundary> boundaryAtOrAfter(const FrameIndexStore& index, Timestamp rawMediaTime) {
    try {
        auto frame = frameAtOrAfter(index, rawMediaTime);
        if (const auto* key = std::get_if<FrameKey>(&frame)) return FrameBoundary{*key};
        const auto failure = *errorIf(frame);
        if (failure.code != ErrorCode::TimestampUnreliable
            || index.completion() != IndexCompletion::Complete || index.count() == 0
            || index.hasTimestampIssues()) return failure;
        const auto evidence = index.verifiedVideoEnd();
        if (!evidence) return makeError(ErrorCode::TimestampUnreliable,
            "The request follows the last frame start and the final video boundary is not verified.");
        const auto last = compareTimestamps(rawMediaTime, evidence->lastFrameStart);
        if (const auto* error = errorIf(last)) return *error;
        if (std::get<std::strong_ordering>(last) <= 0) return failure;
        const auto end = compareTimestamps(rawMediaTime, evidence->endExclusive);
        if (const auto* error = errorIf(end)) return *error;
        if (std::get<std::strong_ordering>(end) > 0) return makeError(ErrorCode::InvalidArgument,
            "The request is beyond the verified final video boundary; explicit clipping is required.");
        return FrameBoundary{EndOfMedia{index.origin().sourceId(), index.streamIndex(), index.origin().revision(),
            index.count(), *evidence}};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while returning an indexed frame boundary.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception during exact frame-boundary lookup.");
    }
}

} // namespace acgv::media
