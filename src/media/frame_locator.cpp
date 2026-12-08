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
            "The request is later than the last indexed frame start; the final time is unknown.");
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted,
            "Allocation failed while returning an indexed frame identity.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError,
            "Unexpected exception during exact indexed time lookup.");
    }
}

} // namespace acgv::media
