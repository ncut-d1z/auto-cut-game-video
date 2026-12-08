#pragma once

#include "acgv/core/result.hpp"

#include <concepts>
#include <limits>
#include <type_traits>

namespace acgv {

template<class T>
concept CheckedInteger = std::integral<T> && !std::same_as<T, bool>;

template<CheckedInteger T>
[[nodiscard]] Result<T> checkedAdd(T a, T b) {
    constexpr T lo = std::numeric_limits<T>::min();
    constexpr T hi = std::numeric_limits<T>::max();
    if constexpr (std::is_unsigned_v<T>) {
        if (a > hi - b) {
            return makeError(ErrorCode::InvalidArgument, "Integer addition overflows.");
        }
    } else if ((b > 0 && a > hi - b) || (b < 0 && a < lo - b)) {
        return makeError(ErrorCode::InvalidArgument, "Integer addition overflows.");
    }
    return static_cast<T>(a + b);
}

template<CheckedInteger T>
[[nodiscard]] Result<T> checkedSubtract(T a, T b) {
    constexpr T lo = std::numeric_limits<T>::min();
    constexpr T hi = std::numeric_limits<T>::max();
    if constexpr (std::is_unsigned_v<T>) {
        if (a < b) {
            return makeError(ErrorCode::InvalidArgument, "Integer subtraction underflows.");
        }
    } else if ((b > 0 && a < lo + b) || (b < 0 && a > hi + b)) {
        return makeError(ErrorCode::InvalidArgument, "Integer subtraction overflows.");
    }
    return static_cast<T>(a - b);
}

template<CheckedInteger T>
[[nodiscard]] Result<T> checkedMultiply(T a, T b) {
    constexpr T lo = std::numeric_limits<T>::min();
    constexpr T hi = std::numeric_limits<T>::max();
    bool overflow = false;
    if constexpr (std::is_unsigned_v<T>) {
        overflow = b != 0 && a > hi / b;
    } else if (a > 0) {
        overflow = b > 0 ? a > hi / b : b < lo / a;
    } else if (a < 0) {
        overflow = b > 0 ? a < lo / b : b < 0 && a < hi / b;
    }
    if (overflow) {
        return makeError(ErrorCode::InvalidArgument, "Integer multiplication overflows.");
    }
    return static_cast<T>(a * b);
}

} // namespace acgv
