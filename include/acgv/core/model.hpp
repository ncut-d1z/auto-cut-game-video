#pragma once

#include "acgv/core/ids.hpp"
#include "acgv/core/time.hpp"

#include <cstdint>
#include <optional>

namespace acgv {

enum class TimestampQuality { Original, BestEffort, Unavailable, Unreliable };

struct FrameKey {
    SourceId sourceId;
    std::int32_t streamIndex;
    TimelineRevision timelineRevision;
    std::optional<FrameIndex> displayIndex;
    std::optional<std::int64_t> originalPts;
    std::optional<std::int64_t> bestEffortPts;
    Rational timeBase;
    TimestampQuality timestampQuality;
};

[[nodiscard]] Status validateFrameKey(const FrameKey& key);
[[nodiscard]] bool sameTimeline(const FrameKey& lhs, const FrameKey& rhs) noexcept;

// This only resolves the producer-declared timestamp quality. It does not
// establish reliability, resolve duplicate PTS, or invent a display index.
[[nodiscard]] Result<Timestamp> resolveTimestamp(const FrameKey& key);

} // namespace acgv
