#pragma once

#include "acgv/profile/profile.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace acgv::vision::detail {

// Permit only a small numerical overshoot of the OpenCV response domain.
// This allowance is never added to a detection threshold or used for ties.
inline std::optional<double> normalizedScore(float response, profile::MatchingMethod method) {
    constexpr double edge = 8.0 * std::numeric_limits<float>::epsilon();
    const double lower = method == profile::MatchingMethod::CcoeffNormed ? -1.0 : 0.0;
    const double score = response;
    if (!std::isfinite(score) || score < lower - edge || score > 1.0 + edge) return {};
    return std::clamp(score, lower, 1.0);
}

} // namespace acgv::vision::detail
