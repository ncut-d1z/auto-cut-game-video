#pragma once

#include "acgv/core/error.hpp"

#include <variant>

namespace acgv {

template<class T>
using Result = std::variant<T, Error>;

using Status = Result<std::monostate>;

inline Status success() { return std::monostate{}; }

template<class T>
[[nodiscard]] bool isSuccess(const Result<T>& result) noexcept {
    return std::holds_alternative<T>(result);
}

template<class T>
[[nodiscard]] const Error* errorIf(const Result<T>& result) noexcept {
    return std::get_if<Error>(&result);
}

} // namespace acgv
