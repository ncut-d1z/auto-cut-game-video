#pragma once

#include "acgv/core/result.hpp"

#include <compare>
#include <cstdint>
#include <string>
#include <utility>

namespace acgv {

// IDs are opaque stable values. Parsing does not derive identity from file paths
// or display names, and never generates a replacement for a missing ID.
template<class Tag>
class StableId {
public:
    [[nodiscard]] static Result<StableId> parse(std::string value) {
        if (value.empty()) {
            return makeError(ErrorCode::InvalidArgument, "A stable ID cannot be empty.");
        }
        for (const char character : value) {
            const auto byte = static_cast<unsigned char>(character);
            if (byte < 0x20U || byte == 0x7fU) {
                return makeError(ErrorCode::InvalidArgument, "A stable ID cannot contain control characters.");
            }
        }
        return StableId{std::move(value)};
    }

    [[nodiscard]] const std::string& value() const noexcept { return value_; }
    auto operator<=>(const StableId&) const = default;

private:
    explicit StableId(std::string value) : value_(std::move(value)) {}
    std::string value_;
};

using SourceId = StableId<struct SourceIdTag>;
using ProfileId = StableId<struct ProfileIdTag>;
using AnalysisId = StableId<struct AnalysisIdTag>;
using EventId = StableId<struct EventIdTag>;
using MatchId = StableId<struct MatchIdTag>;
using JobId = StableId<struct JobIdTag>;

struct TimelineRevision {
    std::uint64_t value;
    auto operator<=>(const TimelineRevision&) const = default;
};

using FrameIndex = std::uint64_t;

} // namespace acgv
