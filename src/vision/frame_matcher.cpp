#include "acgv/vision/frame_matcher.hpp"

#include <new>
#include <utility>
#include <variant>

namespace acgv::vision {
namespace {

using Snapshot = std::shared_ptr<const profile::ProfileSnapshot>;

Error cancelled() {
    return makeError(ErrorCode::Cancelled, "Frame matching cancelled.");
}

Result<FrameDetection> matchOne(const AnalysisId& id, const media::BgrFrame& frame,
    const Snapshot& snapshot, std::size_t index, Phase phase,
    const FrameMatchLimits& limits, std::stop_token stop) {
    auto prepared = prepareAnalysisInput(frame, snapshot, index, phase, limits.sampling, stop);
    if (const auto* error = errorIf(prepared)) return *error;
    return OpenCvTemplateMatcher{}.match(id, std::get<AnalysisInput>(prepared), limits.matching, stop);
}

Result<FrameMatches> runFrame(const AnalysisId& id, const media::BgrFrame& frame,
    const Snapshot& snapshot, Phase phase, const FrameMatchLimits& limits, std::stop_token stop) {
    if (stop.stop_requested()) return cancelled();
    if (id.value().empty() || (phase != Phase::Dense && phase != Phase::Coarse && phase != Phase::Refine))
        return makeError(ErrorCode::InvalidArgument, "Missing analysis ID or unknown matching phase.");
    const auto& templates = snapshot->profile().templates;
    FrameMatches report{id, frame.key, frame.formatEpoch, phase, snapshot, {}};
    for (std::size_t index = 0; index < templates.size(); ++index) {
        if (!templates[index].enabled) continue;
        // Only one template's raster and matching workspace are live at once.
        auto result = matchOne(id, frame, snapshot, index, phase, limits, stop);
        if (const auto* error = errorIf(result)) {
            // Sampling validates the frame key, stride, pixel owner and phase.
            // Invalid arguments affect this entire frame, not an individual ROI.
            if (error->code == ErrorCode::Cancelled || error->code == ErrorCode::InvalidArgument)
                return *error;
        }
        report.outcomes.push_back({index, std::move(result)});
    }
    if (stop.stop_requested()) return cancelled();
    return report;
}

} // namespace

Result<FrameMatches> matchFrame(const AnalysisId& id, const media::BgrFrame& frame,
    Snapshot automatic, Phase phase, FrameMatchLimits limits, std::stop_token stop) {
    try {
        if (stop.stop_requested()) return cancelled();
        if (!automatic || automatic->purpose() != profile::SnapshotPurpose::Automatic)
            return makeError(ErrorCode::InvalidArgument, "Automatic matching requires an analysis snapshot.");
        return runFrame(id, frame, automatic, phase, limits, stop);
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Unable to allocate frame results.");
    }
}

Result<std::vector<FrameMatches>> matchTrial(const AnalysisId& id,
    std::span<const media::BgrFrame> frames, Snapshot trial,
    Phase phase, TrialLimits limits, std::stop_token stop) {
    try {
        if (stop.stop_requested()) return cancelled();
        if (!trial || trial->purpose() != profile::SnapshotPurpose::Trial || frames.empty())
            return makeError(ErrorCode::InvalidArgument, "A trial needs a draft snapshot and at least one frame.");
        const auto ready = profile::inspectProfileReadiness(trial->profile());
        const auto count = ready.enabledStarts + ready.enabledEnds;
        if (frames.size() > limits.maxFrames || count > limits.maxOutcomes / frames.size())
            return makeError(ErrorCode::ResourceExhausted, "Trial frame or outcome budget exceeded.");
        for (const auto& frame : frames) {
            if (stop.stop_requested()) return cancelled();
            if (!sameTimeline(frames.front().key, frame.key))
                return makeError(ErrorCode::InvalidArgument, "Trial frames must share a source, stream and timeline.");
        }

        std::vector<FrameMatches> reports;
        reports.reserve(frames.size());
        for (const auto& frame : frames) {
            auto result = runFrame(id, frame, trial, phase, limits.perTemplate, stop);
            if (const auto* error = errorIf(result)) return *error;
            reports.push_back(std::get<FrameMatches>(std::move(result)));
        }
        if (stop.stop_requested()) return cancelled();
        return reports;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Unable to allocate trial results.");
    }
}

} // namespace acgv::vision
