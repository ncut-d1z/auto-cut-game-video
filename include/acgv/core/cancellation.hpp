#pragma once

#include "acgv/core/result.hpp"

#include <stop_token>

namespace acgv {

// Used only at safe cancellation points. A caller that has irreversibly
// committed a verified result must apply the job terminal-state contract.
[[nodiscard]] inline Status checkCancellation(std::stop_token token) {
    if (token.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Operation cancelled.");
    }
    return success();
}

} // namespace acgv
