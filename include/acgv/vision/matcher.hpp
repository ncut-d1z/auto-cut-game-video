#pragma once

#include "acgv/vision/sampling.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace acgv::vision {

enum class DetectionStatus { Hit, Miss, InvalidCandidate, Failed };
enum class ScoreDirection { HigherIsBetter, LowerIsBetter };

struct MatchLimits {
    std::uint64_t maxPositions{128ULL * 1024ULL * 1024ULL};
    // Controlled extra matrices: two integrals, the optional gray search and
    // pattern, and one response. Excludes sampling, metadata and OpenCV scratch.
    std::uint64_t maxWorkspaceBytes{512ULL * 1024ULL * 1024ULL};
    double lowTextureVariance{1.0}; // warning only, squared 8-bit levels per channel
};

struct MatchStatistics {
    std::uint64_t positions{};
    std::uint64_t valid{};
    std::uint64_t degenerateTemplate{};
    std::uint64_t degenerateWindow{};
    std::uint64_t invalidResponse{};
    std::uint64_t workspaceBytes{}; // peak admitted matrix payload
    std::vector<std::size_t> lowTextureScales; // original scale indices
};

struct BestMatch {
    double score;
    ScaledTemplate scale;
    Interpolation interpolation;
    MappedBox box;
};

struct FrameDetection {
    AnalysisId analysisId;
    FrameKey key;
    std::string profileHash;
    profile::SnapshotPurpose purpose;
    profile::TemplateId templateId;
    profile::EventType eventType;
    profile::MatchingMethod method;
    profile::Preprocess preprocess;
    AnalysisGeometry geometry; // includes phase and formatEpoch
    ScoreDirection direction;
    double effectiveThreshold;
    DetectionStatus status;
    std::optional<BestMatch> best;
    MatchStatistics statistics;
    std::vector<RejectedScale> rejectedScales;
    std::string diagnostic;
};

class OpenCvTemplateMatcher final {
public:
    // The input pins one enabled template, its frame and the matching profile.
    // Preconditions, cancellation and library errors remain distinct from
    // valid searches for which all candidate normalizations were degenerate.
    [[nodiscard]] Result<FrameDetection> match(const AnalysisId&, const AnalysisInput&,
        MatchLimits limits = {}, std::stop_token stop = {}) const;
};

} // namespace acgv::vision
