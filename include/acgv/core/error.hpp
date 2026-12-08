#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace acgv {

enum class ErrorCode {
    InvalidArgument,
    InvalidConfig,
    InvalidCandidate,
    Unsupported,
    IoError,
    ResourceExhausted,
    DecodeError,
    EncodeError,
    MuxError,
    TimestampUnreliable,
    Conflict,
    NeedsReview,
    Cancelled,
    InternalError
};

// Diagnostic identity is optional; missing identity is never fabricated.
struct Error {
    ErrorCode code;
    std::string message;
    std::optional<std::string> sourceId;
    std::optional<std::string> jobId;
    std::optional<std::int32_t> streamIndex;
    std::optional<std::string> fieldPath;
    std::optional<std::string> library;
    std::optional<std::int64_t> libraryCode;
};

inline Error makeError(ErrorCode code, std::string message) {
    return Error{code, std::move(message), {}, {}, {}, {}, {}, {}};
}

} // namespace acgv
