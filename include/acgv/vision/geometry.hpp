#pragma once

#include "acgv/profile/profile.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace acgv::vision {

enum class Phase { Dense, Coarse, Refine };

struct GeometryLimits {
    std::uint64_t maxAnalysisPixels{128ULL * 1024ULL * 1024ULL};
    std::size_t maxScales{256};
    // Relative width/height scale discrepancy; zero means exact aspect matching.
    // No unvalidated, game-specific tolerance is silently selected here.
    double aspectTolerance{0.0};
};

struct AnalysisGeometry {
    profile::PixelSize sourceSize;
    profile::PixelRect activeRect;
    profile::PixelRect sourceSearchRect;
    profile::PixelSize analysisSize;
    profile::PixelRect analysisSearchRect;
    Phase phase{Phase::Dense};
    std::uint64_t formatEpoch{};
    bool searchClipped{false};
    // Derived from actual integer dimensions, not an ideal MAX_FIT factor.
    double scaleX{}, scaleY{};
};

struct ScaledTemplate {
    std::size_t scaleIndex{};
    double factor{};
    profile::PixelSize sourceSize;
    profile::PixelSize analysisSize;
};

struct RejectedScale {
    std::size_t scaleIndex{};
    std::string reason;
};

struct TemplateGeometry {
    AnalysisGeometry geometry;
    std::vector<ScaledTemplate> candidates;
    std::vector<RejectedScale> rejected;
};

struct Point2d { double x{}, y{}; };
// Coordinates in the content-oriented source raster -> GUI client device pixels.
// This includes presentation scaling, SAR, letterboxing and any affine rotation.
struct Affine2d { double a{1}, b{}, c{}, d{}, e{1}, f{}; };

[[nodiscard]] Result<AnalysisGeometry> makeAnalysisGeometry(
    const profile::GameProfile& game, const profile::TemplateDefinition& templ,
    profile::PixelSize sourceSize, Phase phase, std::uint64_t formatEpoch = 0,
    GeometryLimits limits = {});

[[nodiscard]] Result<TemplateGeometry> planTemplateGeometry(
    const profile::GameProfile& game, const profile::TemplateDefinition& templ,
    profile::PixelSize sourceSize, Phase phase, std::uint64_t formatEpoch = 0,
    GeometryLimits limits = {});

// Conservative half-open mapping. The analysis box is relative to the FULL
// analysis raster (add the cropped search ROI origin before calling).
[[nodiscard]] Result<profile::PixelRect> analysisBBoxToSource(
    const AnalysisGeometry& geometry, profile::PixelRect box);

// GUI ROI corner drag is mapped through the inverse recorded affine transform;
// resulting source box uses left/top floor, right/bottom ceil and full-frame clamp.
[[nodiscard]] Result<profile::PixelRect> guiSelectionToSource(
    profile::PixelSize sourceSize, const Affine2d& sourceToClient,
    Point2d dragStart, Point2d dragEnd);

} // namespace acgv::vision
