#pragma once

#include "acgv/core/result.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace acgv::profile {

using Json = nlohmann::json;

struct JsonLimits {
    // These are admitted input/output and DOM-content budgets, not a process
    // memory guarantee. The upstream lexer may allocate one token up to the
    // input-byte limit before reporting its decoded string to our SAX handler.
    std::size_t maxInputBytes{4U * 1024U * 1024U};
    // Root value has depth 1. Object keys do not count as separate nodes.
    std::size_t maxDepth{64};
    std::size_t maxNodes{100'000};
    // Decoded UTF-8 bytes, counting both object keys and string values.
    std::size_t maxStringBytes{1024U * 1024U};
    std::size_t maxTotalStringBytes{4U * 1024U * 1024U};
};

// Strict JSON text and UTF-8; duplicate decoded keys are rejected at every
// level. Integer tokens must fit int64/uint64 without a floating fallback.
// Floating tokens use binary64; nonfinite results and nonzero underflow to 0
// are rejected. Raw NUL bytes cannot terminate parsing early. Escaped U+0000
// is a valid string value. Error.fieldPath is a JSON Pointer; "" is the root.
[[nodiscard]] Result<Json> parseJsonDocument(std::string_view input,
    JsonLimits limits = {});

// Project canonical JSON v1, not RFC 8785: UTF-8 lexicographic object-key order,
// array order unchanged, compact escaping, exact int64/uint64 decimal output,
// finite binary64 serialization from pinned nlohmann/json, and -0.0 -> 0.0.
// Integer and floating types remain distinct (1 versus 1.0). Extension DOM
// values are preserved; their original byte spelling is not preserved.
// maxInputBytes also bounds the serialized output. Caller DOM is not mutated.
[[nodiscard]] Result<std::string> canonicalJsonDocument(const Json& value,
    JsonLimits limits = {});

} // namespace acgv::profile
