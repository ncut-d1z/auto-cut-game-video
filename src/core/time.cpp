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
    return makeError(ErrorCode::InvalidArgument, "Timestamp does not fit int64 ticks.");
}

[[nodiscard]] std::uint64_t magnitude(std::int64_t value) noexcept {
    const auto unsignedValue = static_cast<std::uint64_t>(value);
    return value < 0 ? std::uint64_t{0} - unsignedValue : unsignedValue;
}

// Core is independent of FFmpeg, and MSVC does not provide __int128. Each
// absolute source cross product is < 2^125 (|ticks| <= 2^63, two positive int32
// factors < 2^31). Subtraction can add their magnitudes, then multiply by the
// destination denominator: the result is < 2^157. Its denominator is < 2^93.
// Six base-2^32 limbs cover these intermediates without allocation.
struct WideUnsigned {
    std::array<std::uint32_t, 6> limbs{};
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
    WideUnsigned value{};
    value.limbs[0] = static_cast<std::uint32_t>(ticks);
    value.limbs[1] = static_cast<std::uint32_t>(ticks >> 32U);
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

[[nodiscard]] WideUnsigned add(WideUnsigned lhs, WideUnsigned rhs) noexcept {
    std::uint64_t carry = 0;
    for (std::size_t index = 0; index < lhs.limbs.size(); ++index) {
        const auto sum = static_cast<std::uint64_t>(lhs.limbs[index]) + rhs.limbs[index] + carry;
        lhs.limbs[index] = static_cast<std::uint32_t>(sum);
        carry = sum >> 32U;
    }
    return lhs; // The source cross-product sum is < 2^126.
}

// Precondition: lhs >= rhs. Unsigned subtraction below is deliberately modular;
// the low limb and explicit borrow give the exact nonnegative wide difference.
[[nodiscard]] WideUnsigned subtract(WideUnsigned lhs, WideUnsigned rhs) noexcept {
    std::uint64_t borrow = 0;
    for (std::size_t index = 0; index < lhs.limbs.size(); ++index) {
        const auto left = static_cast<std::uint64_t>(lhs.limbs[index]);
        const auto right = static_cast<std::uint64_t>(rhs.limbs[index]) + borrow;
        lhs.limbs[index] = static_cast<std::uint32_t>(left - right);
        borrow = left < right ? 1U : 0U;
    }
    return lhs;
}

void shiftInBit(WideUnsigned& value, std::uint32_t bit) noexcept {
    for (auto& limb : value.limbs) {
        const auto carry = limb >> 31U;
        limb = (limb << 1U) | bit;
        bit = carry;
    }
    // Used only on a remainder < denominator < 2^93, so no high bit is lost.
}

struct Quotient {
    std::uint64_t whole;
    WideUnsigned remainder;
    bool overflow;
};

[[nodiscard]] Quotient divide(WideUnsigned numerator, WideUnsigned denominator) noexcept {
    std::uint64_t whole = 0;
    WideUnsigned remainder{};
    for (std::size_t bit = numerator.limbs.size() * 32U; bit > 0; --bit) {
        const auto offset = bit - 1;
        const auto sourceBit = (numerator.limbs[offset / 32U] >> (offset % 32U)) & 1U;
        shiftInBit(remainder, sourceBit);
        if (compare(remainder, denominator) >= 0) {
            remainder = subtract(remainder, denominator);
            if (offset >= 64U) {
                return Quotient{0, {}, true};
            }
            whole |= std::uint64_t{1} << offset;
        }
    }
    return Quotient{whole, remainder, false};
}

[[nodiscard]] bool validRounding(Rounding rounding) noexcept {
    switch (rounding) {
    case Rounding::TowardZero:
    case Rounding::Floor:
    case Rounding::Ceil:
    case Rounding::NearestAwayFromZero:
    case Rounding::Exact:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] Result<Timestamp> roundedTimestamp(WideUnsigned numerator, WideUnsigned denominator,
    bool negative, Rational destination, Rounding rounding) {
    const auto division = divide(numerator, denominator);
    if (division.overflow) {
        return timestampOverflow();
    }

    const auto limit = negative ? std::uint64_t{1} << 63U
                               : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    auto whole = division.whole;
    if (whole > limit) {
        return timestampOverflow();
    }
    const bool fractional = compare(division.remainder, {}) != 0;
    if (rounding == Rounding::Exact && fractional) {
        return makeError(ErrorCode::InvalidArgument, "Timestamp is not exactly representable in the destination time base.");
    }

    const bool increment = fractional
        && ((rounding == Rounding::Floor && negative)
            || (rounding == Rounding::Ceil && !negative)
            || (rounding == Rounding::NearestAwayFromZero
                && compare(division.remainder, subtract(denominator, division.remainder)) >= 0));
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
    if (!validRounding(rounding)) {
        return makeError(ErrorCode::InvalidArgument, "Unknown timestamp rounding mode.");
    }
    const auto numerator = product(magnitude(source.ticks), source.timeBase.num, destination.den);
    const auto denominator = product(static_cast<std::uint64_t>(source.timeBase.den), destination.num, 1);
    return roundedTimestamp(numerator, denominator, source.ticks < 0, destination, rounding);
}

Result<Timestamp> subtractTimestamps(Timestamp lhs, Timestamp rhs, Rational destination, Rounding rounding) {
    if (!validTimeBase(lhs.timeBase) || !validTimeBase(rhs.timeBase) || !validTimeBase(destination)) {
        return invalidTimeBase();
    }
    if (!validRounding(rounding)) {
        return makeError(ErrorCode::InvalidArgument, "Unknown timestamp rounding mode.");
    }
    const auto left = product(magnitude(lhs.ticks), lhs.timeBase.num, rhs.timeBase.den);
    const auto right = product(magnitude(rhs.ticks), rhs.timeBase.num, lhs.timeBase.den);
    const bool leftNegative = lhs.ticks < 0;
    const bool rightNegative = rhs.ticks < 0;
    WideUnsigned difference{};
    bool negative = false;
    if (leftNegative != rightNegative) {
        difference = add(left, right);
        negative = leftNegative;
    } else {
        const auto order = compare(left, right);
        if (order > 0) {
            difference = subtract(left, right);
            negative = leftNegative;
        } else if (order < 0) {
            difference = subtract(right, left);
            negative = !leftNegative;
        }
    }
    multiply(difference, static_cast<std::uint32_t>(destination.den));
    const auto denominator = product(static_cast<std::uint64_t>(lhs.timeBase.den),
        rhs.timeBase.den, destination.num);
    return roundedTimestamp(difference, denominator, negative, destination, rounding);
}

Result<FrameInterval> makeFrameInterval(FrameIndex start, FrameIndex end) {
    if (start >= end) {
        return makeError(ErrorCode::InvalidArgument, "A half-open clip interval requires start < end.");
    }
    return FrameInterval{start, end};
}

} // namespace acgv
