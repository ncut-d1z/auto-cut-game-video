#pragma once

#include "acgv/vision/matcher.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <variant>
#include <vector>

namespace acgv::vision {

struct FrameMatchLimits {
    SamplingLimits sampling;
    MatchLimits matching;
};

struct TrialLimits {
    FrameMatchLimits perTemplate;
    // Bound the returned evidence. The caller owns the decoded input frames.
    std::size_t maxFrames{128};
    std::size_t maxOutcomes{1024};
};

struct TemplateOutcome {
    // Index into the pinned, unfiltered template list, including on failure.
    std::size_t templateIndex;
    Result<FrameDetection> result;

    [[nodiscard]] DetectionStatus status() const noexcept {
        if (const auto* detection = std::get_if<FrameDetection>(&result)) return detection->status;
        return DetectionStatus::Failed;
    }
};

struct FrameMatches {
    AnalysisId analysisId;
    FrameKey key;
    std::uint64_t formatEpoch;
    Phase phase;
    std::shared_ptr<const profile::ProfileSnapshot> snapshot;
    std::vector<TemplateOutcome> outcomes; // enabled templates in profile order
};

// Only automatic snapshots are accepted. An incompatible ROI or a workspace
// failure belongs to its template. A bad call, invalid frame or cancellation
// fails the whole request. No cross-template ranking or event merging.
[[nodiscard]] Result<FrameMatches> matchFrame(const AnalysisId& id, const media::BgrFrame& frame,
    std::shared_ptr<const profile::ProfileSnapshot> automatic, Phase phase,
    FrameMatchLimits limits = {}, std::stop_token stop = {});

// Supply one or more already decoded frames on the same timeline, in caller
// order. Only freezeTrialProfile snapshots are accepted. No writes or automatic
// results are produced. Cancellation never publishes a partial interval.
[[nodiscard]] Result<std::vector<FrameMatches>> matchTrial(const AnalysisId& id,
    std::span<const media::BgrFrame> frames,
    std::shared_ptr<const profile::ProfileSnapshot> trial, Phase phase,
    TrialLimits limits = {}, std::stop_token stop = {});

} // namespace acgv::vision
