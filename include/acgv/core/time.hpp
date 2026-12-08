#pragma once

#include "acgv/core/ids.hpp"
#include "acgv/core/result.hpp"

#include <compare>
#include <cstdint>

namespace acgv {

struct Rational {
    std::int32_t num;
    std::int32_t den;
    bool operator==(const Rational&) const = default;
};

struct Timestamp {
    std::int64_t ticks;
    Rational timeBase;
    bool operator==(const Timestamp&) const = default;
};

enum class Rounding { TowardZero, Floor, Ceil, NearestAwayFromZero, Exact };

// Both components must be positive. Directly constructed values are validated
// at every public arithmetic boundary too; the factory reduces to lowest terms.
[[nodiscard]] Result<Rational> makeTimeBase(std::int32_t numerator, std::int32_t denominator);
[[nodiscard]] Result<std::strong_ordering> compareTimestamps(Timestamp lhs, Timestamp rhs);

// Computes source.ticks * source.timeBase / destination with checked exact
// integer intermediates; rounding is mandatory. Exact rejects quantization.
// No tick value is a missing-data sentinel: a media adapter must convert its
// library sentinel (e.g. AV_NOPTS_VALUE) to an optional before calling core.
[[nodiscard]] Result<Timestamp> rescaleTimestamp(Timestamp source, Rational destination, Rounding rounding);

// Computes (lhs - rhs) in destination ticks, rounding the complete exact
// difference once. Neither operand is rounded or required to fit separately in
// destination ticks. Exact rejects quantization; only the final rounded result
// must fit int64. All time bases and the rounding mode are validated even when
// the difference is zero. The returned time base preserves destination as given.
[[nodiscard]] Result<Timestamp> subtractTimestamps(
    Timestamp lhs, Timestamp rhs, Rational destination, Rounding rounding);

class FrameInterval {
public:
    [[nodiscard]] FrameIndex start() const noexcept { return start_; }
    [[nodiscard]] FrameIndex end() const noexcept { return end_; }
    [[nodiscard]] FrameIndex size() const noexcept { return end_ - start_; }
    [[nodiscard]] bool contains(FrameIndex index) const noexcept { return index >= start_ && index < end_; }

private:
    FrameInterval(FrameIndex start, FrameIndex end) noexcept : start_(start), end_(end) {}
    friend Result<FrameInterval> makeFrameInterval(FrameIndex start, FrameIndex end);
    FrameIndex start_;
    FrameIndex end_;
};

// Frame-index intervals are [start,end); an empty or reversed clip is invalid.
[[nodiscard]] Result<FrameInterval> makeFrameInterval(FrameIndex start, FrameIndex end);

} // namespace acgv
