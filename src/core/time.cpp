#include "acgv/core/time.hpp"

#include <array>
#include <cstddef>
#include <limits>
#include <numeric>

namespace acgv {
namespace {

[[nodiscard]] bool validTimeBase(Rational value) noexcept {
    return value.num > 0 && value.den > 0;
}

[[nodiscard]] Error invalidTimeBase() {
    return makeError(ErrorCode::InvalidArgument, "Time-base numerator and denominator must be positive.");
}

[[nodiscard]] Error timestampOverflow() {
    return makeError(ErrorCode::InvalidArgument, "Rescaled timestamp does not fit int64 ticks.");
}

[[nodiscard]] std::uint64_t magnitude(std::int64_t value) noexcept {
    const auto unsignedValue = static_cast<std::uint64_t>(value);
    return value < 0 ? std::uint64_t{0} - unsignedValue : unsignedValue;
}

// Core is independent of FFmpeg, and MSVC does not provide __int128. Four
// base-2^32 limbs suffice: |ticks| <= 2^63 and each positive int32 factor < 2^31,
// so the largest numerator/cross product is strictly less than 2^125.
struct WideUnsigned {
    std::array<std::uint32_t, 4> limbs{};
};

void multiply(WideUnsigned& value, std::uint32_t factor) noexcept {
    std::uint64_t carry = 0;
    for (auto& limb : value.limbs) {
        const auto product = static_cast<std::uint64_t>(limb) * factor + carry;
        limb = static_cast<std::uint32_t>(product);
        carry = product >> 32U;
    }
    // The bound above guarantees no carry escapes the most significant limb.
}

[[nodiscard]] WideUnsigned product(std::uint64_t ticks, std::int32_t factor1, std::int32_t factor2) noexcept {
    WideUnsigned value{{static_cast<std::uint32_t>(ticks), static_cast<std::uint32_t>(ticks >> 32U), 0, 0}};
    multiply(value, static_cast<std::uint32_t>(factor1));
    multiply(value, static_cast<std::uint32_t>(factor2));
    return value;
}

[[nodiscard]] std::strong_ordering compare(WideUnsigned lhs, WideUnsigned rhs) noexcept {
    for (std::size_t i = lhs.limbs.size(); i > 0; --i) {
        if (lhs.limbs[i - 1] < rhs.limbs[i - 1]) {
            return std::strong_ordering::less;
        }
        if (lhs.limbs[i - 1] > rhs.limbs[i - 1]) {
            return std::strong_ordering::greater;
        }
    }
    return std::strong_ordering::equal;
}

struct Quotient {
    std::uint64_t whole;
    std::uint64_t remainder;
    bool overflow;
};

[[nodiscard]] Quotient divide(WideUnsigned numerator, std::uint64_t denominator) noexcept {
    std::uint64_t whole = 0;
    std::uint64_t remainder = 0;
    for (int bit = 127; bit >= 0; --bit) {
        const auto offset = static_cast<unsigned int>(bit);
        const auto sourceBit = (numerator.limbs[offset / 32U] >> (offset % 32U)) & 1U;
        // denominator is a product of two positive int32 components (< 2^62).
        // remainder < denominator before the shift, so this cannot overflow.
        remainder = (remainder << 1U) | sourceBit;
        if (remainder >= denominator) {
            remainder -= denominator;
            if (bit >= 64) {
                return Quotient{0, 0, true};
            }
            whole |= std::uint64_t{1} << offset;
        }
    }
    return Quotient{whole, remainder, false};
}

} // namespace

Result<Rational> makeTimeBase(std::int32_t numerator, std::int32_t denominator) {
    if (numerator <= 0 || denominator <= 0) {
        return invalidTimeBase();
    }
    const auto divisor = std::gcd(numerator, denominator);
    return Rational{numerator / divisor, denominator / divisor};
}

Result<std::strong_ordering> compareTimestamps(Timestamp lhs, Timestamp rhs) {
    if (!validTimeBase(lhs.timeBase) || !validTimeBase(rhs.timeBase)) {
        return invalidTimeBase();
    }
    if ((lhs.ticks < 0) != (rhs.ticks < 0)) {
        return lhs.ticks < 0 ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    const auto left = product(magnitude(lhs.ticks), lhs.timeBase.num, rhs.timeBase.den);
    const auto right = product(magnitude(rhs.ticks), rhs.timeBase.num, lhs.timeBase.den);
    const auto order = compare(left, right);
    return lhs.ticks < 0 ? 0 <=> order : order;
}

Result<Timestamp> rescaleTimestamp(Timestamp source, Rational destination, Rounding rounding) {
    if (!validTimeBase(source.timeBase) || !validTimeBase(destination)) {
        return invalidTimeBase();
    }
    switch (rounding) {
    case Rounding::TowardZero:
    case Rounding::Floor:
    case Rounding::Ceil:
    case Rounding::NearestAwayFromZero:
    case Rounding::Exact:
        break;
    default:
        return makeError(ErrorCode::InvalidArgument, "Unknown timestamp rounding mode.");
    }

    const auto numerator = product(magnitude(source.ticks), source.timeBase.num, destination.den);
    const auto denominator = static_cast<std::uint64_t>(source.timeBase.den)
        * static_cast<std::uint64_t>(destination.num);
    const auto division = divide(numerator, denominator);
    if (division.overflow) {
        return timestampOverflow();
    }

    const bool negative = source.ticks < 0;
    const auto limit = negative ? std::uint64_t{1} << 63U
                               : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    auto whole = division.whole;
    if (whole > limit) {
        return timestampOverflow();
    }
    if (rounding == Rounding::Exact && division.remainder != 0) {
        return makeError(ErrorCode::InvalidArgument, "Timestamp is not exactly representable in the destination time base.");
    }

    const bool increment = division.remainder != 0
        && ((rounding == Rounding::Floor && negative)
            || (rounding == Rounding::Ceil && !negative)
            || (rounding == Rounding::NearestAwayFromZero
                && division.remainder >= denominator - division.remainder));
    if (increment) {
        if (whole == limit) {
            return timestampOverflow();
        }
        ++whole;
    }

    std::int64_t ticks = 0;
    if (negative && whole == (std::uint64_t{1} << 63U)) {
        ticks = std::numeric_limits<std::int64_t>::min();
    } else {
        ticks = static_cast<std::int64_t>(whole);
        if (negative) {
            ticks = -ticks;
        }
    }
    return Timestamp{ticks, destination};
}

Result<FrameInterval> makeFrameInterval(FrameIndex start, FrameIndex end) {
    if (start >= end) {
        return makeError(ErrorCode::InvalidArgument, "A half-open clip interval requires start < end.");
    }
    return FrameInterval{start, end};
}

} // namespace acgv
