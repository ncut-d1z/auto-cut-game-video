#include "acgv/core/model.hpp"

namespace acgv {

Status validateFrameKey(const FrameKey& key) {
    if (key.sourceId.value().empty() || key.streamIndex < 0) {
        return makeError(ErrorCode::InvalidArgument, "Frame identity requires a source ID and a nonnegative stream index.");
    }
    const auto timeBase = makeTimeBase(key.timeBase.num, key.timeBase.den);
    if (const auto* error = errorIf(timeBase)) {
        return *error;
    }
    switch (key.timestampQuality) {
    case TimestampQuality::Original:
        if (!key.originalPts) {
            return makeError(ErrorCode::InvalidArgument, "Original timestamp quality requires original PTS.");
        }
        break;
    case TimestampQuality::BestEffort:
        if (!key.bestEffortPts) {
            return makeError(ErrorCode::InvalidArgument, "Best-effort timestamp quality requires best-effort PTS.");
        }
        break;
    case TimestampQuality::Unavailable:
        if (key.originalPts || key.bestEffortPts) {
            return makeError(ErrorCode::InvalidArgument, "Unavailable timestamp quality contradicts present PTS values.");
        }
        break;
    case TimestampQuality::Unreliable:
        break; // Preserve raw anomalous PTS for diagnosis without declaring it reliable.
    default:
        return makeError(ErrorCode::InvalidArgument, "Unknown timestamp quality.");
    }
    return success();
}

bool sameTimeline(const FrameKey& lhs, const FrameKey& rhs) noexcept {
    return lhs.sourceId == rhs.sourceId && lhs.streamIndex == rhs.streamIndex
        && lhs.timelineRevision == rhs.timelineRevision;
}

Result<Timestamp> resolveTimestamp(const FrameKey& key) {
    const auto validation = validateFrameKey(key);
    if (const auto* error = errorIf(validation)) {
        return *error;
    }
    if (key.timestampQuality == TimestampQuality::Original) {
        return Timestamp{*key.originalPts, key.timeBase};
    }
    if (key.timestampQuality == TimestampQuality::BestEffort) {
        return Timestamp{*key.bestEffortPts, key.timeBase};
    }
    return makeError(ErrorCode::TimestampUnreliable, "Frame has no reliable declared timestamp; no FPS-based value is inferred.");
}

} // namespace acgv
