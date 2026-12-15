#include "acgv/vision/geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace acgv::vision {
namespace {
using profile::PixelRect;
using profile::PixelSize;

[[nodiscard]] Error invalid(std::string reason) {
    return makeError(ErrorCode::InvalidConfig, std::move(reason));
}
[[nodiscard]] bool validSize(PixelSize s) noexcept {
    return s.width > 0 && s.height > 0;
}
[[nodiscard]] bool validRect(PixelRect r, PixelSize s) noexcept {
    return r.x >= 0 && r.y >= 0 && r.width > 0 && r.height > 0 &&
        static_cast<std::int64_t>(r.x) + r.width <= s.width &&
        static_cast<std::int64_t>(r.y) + r.height <= s.height;
}
[[nodiscard]] bool fullRect(PixelSize s, PixelRect& r) noexcept {
    if (!validSize(s)) return false;
    r = {0, 0, s.width, s.height};
    return true;
}
[[nodiscard]] bool normalizedValid(profile::NormalizedRect r) noexcept {
    return std::isfinite(r.x) && std::isfinite(r.y) &&
        std::isfinite(r.width) && std::isfinite(r.height) &&
        r.x >= 0.0 && r.y >= 0.0 && r.width > 0.0 && r.height > 0.0 &&
        r.x <= 1.0 && r.y <= 1.0 && r.x + r.width <= 1.0 &&
        r.y + r.height <= 1.0;
}
[[nodiscard]] Result<PixelRect> normalizedRect(profile::NormalizedRect r, PixelSize frame) {
    if (!validSize(frame) || !normalizedValid(r)) return invalid("Invalid normalized rectangle");
    const auto x0 = static_cast<std::int64_t>(std::floor(r.x * frame.width));
    const auto y0 = static_cast<std::int64_t>(std::floor(r.y * frame.height));
    const auto x1 = std::min<std::int64_t>(frame.width,
        static_cast<std::int64_t>(std::ceil((r.x + r.width) * frame.width)));
    const auto y1 = std::min<std::int64_t>(frame.height,
        static_cast<std::int64_t>(std::ceil((r.y + r.height) * frame.height)));
    if (x1 <= x0 || y1 <= y0) return invalid("Normalized rectangle maps to zero area");
    return PixelRect{static_cast<std::int32_t>(x0), static_cast<std::int32_t>(y0),
        static_cast<std::int32_t>(x1 - x0), static_cast<std::int32_t>(y1 - y0)};
}
[[nodiscard]] std::int64_t floorRatio(std::int64_t n, std::int64_t d) noexcept {
    return n / d;
}
[[nodiscard]] std::int64_t ceilRatio(std::int64_t n, std::int64_t d) noexcept {
    return n / d + (n % d != 0 ? 1 : 0);
}
[[nodiscard]] Result<PixelRect> mapRect(PixelRect r, PixelSize from, PixelSize to) {
    if (!validSize(from) || !validSize(to) || !validRect(r, from))
        return invalid("Invalid raster rectangle or dimensions");
    const std::int64_t l = floorRatio(static_cast<std::int64_t>(r.x) * to.width, from.width);
    const std::int64_t t = floorRatio(static_cast<std::int64_t>(r.y) * to.height, from.height);
    const std::int64_t rr = ceilRatio((static_cast<std::int64_t>(r.x) + r.width) * to.width, from.width);
    const std::int64_t bb = ceilRatio((static_cast<std::int64_t>(r.y) + r.height) * to.height, from.height);
    if (rr <= l || bb <= t || rr > to.width || bb > to.height)
        return invalid("Mapped rectangle has invalid bounds");
    return PixelRect{static_cast<std::int32_t>(l), static_cast<std::int32_t>(t),
        static_cast<std::int32_t>(rr - l), static_cast<std::int32_t>(bb - t)};
}
[[nodiscard]] Result<PixelRect> anchoredRect(
    const profile::SearchAnchor& a, PixelSize source, PixelRect active, bool& clipped) {
    if (!std::isfinite(a.offsetX) || !std::isfinite(a.offsetY) ||
        !std::isfinite(a.width) || !std::isfinite(a.height) ||
        a.width <= 0.0 || a.height <= 0.0) return invalid("Invalid searchAnchor values");
    if ((a.region != profile::AnchorRegion::Source && a.region != profile::AnchorRegion::Active) ||
        (a.units != profile::AnchorUnits::Normalized && a.units != profile::AnchorUnits::Pixels) ||
        (a.xAnchor != profile::XAnchor::Left && a.xAnchor != profile::XAnchor::Center &&
            a.xAnchor != profile::XAnchor::Right) ||
        (a.yAnchor != profile::YAnchor::Top && a.yAnchor != profile::YAnchor::Center &&
            a.yAnchor != profile::YAnchor::Bottom)) return invalid("Unknown search anchor setting");
    const PixelRect region = a.region == profile::AnchorRegion::Active ? active :
        PixelRect{0, 0, source.width, source.height};
    // Use the same binary64 products as normalizedRect on every platform.
    // Promoting a binary64 0.1 before multiplying by 100 makes ceil return
    // 11 on extended-precision hosts, but 10 where long double == double.
    const double rw = static_cast<double>(region.width);
    const double rh = static_cast<double>(region.height);
    const bool normalized = a.units == profile::AnchorUnits::Normalized;
    const double w = normalized ? a.width * rw : a.width;
    const double h = normalized ? a.height * rh : a.height;
    const double dx = normalized ? a.offsetX * rw : a.offsetX;
    const double dy = normalized ? a.offsetY * rh : a.offsetY;
    const auto ax = a.xAnchor == profile::XAnchor::Left ? 0.0 :
        (a.xAnchor == profile::XAnchor::Center ? 0.5 : 1.0);
    const auto ay = a.yAnchor == profile::YAnchor::Top ? 0.0 :
        (a.yAnchor == profile::YAnchor::Center ? 0.5 : 1.0);
    const double x = region.x + ax * (rw - w) + dx;
    const double y = region.y + ay * (rh - h) + dy;
    const double rawL = std::floor(x), rawT = std::floor(y);
    const double rawR = std::ceil(x + w), rawB = std::ceil(y + h);
    if (!std::isfinite(rawL) || !std::isfinite(rawT) ||
        !std::isfinite(rawR) || !std::isfinite(rawB))
        return invalid("SearchAnchor produces non-finite bounds");
    const double left = std::max(rawL, static_cast<double>(region.x));
    const double top = std::max(rawT, static_cast<double>(region.y));
    const double right = std::min(rawR, static_cast<double>(region.x) + region.width);
    const double bottom = std::min(rawB, static_cast<double>(region.y) + region.height);
    if (right <= left || bottom <= top) return invalid("SearchAnchor is outside its region");
    clipped = left != rawL || top != rawT || right != rawR || bottom != rawB;
    return PixelRect{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
        static_cast<std::int32_t>(right - left), static_cast<std::int32_t>(bottom - top)};
}
[[nodiscard]] Result<PixelSize> spatialSize(PixelSize source, profile::SpatialSettings settings,
    GeometryLimits limits) {
    if (!validSize(source) || limits.maxAnalysisPixels == 0)
        return invalid("Invalid source dimensions or pixel budget");
    std::int64_t w = source.width, h = source.height;
    if (settings.mode == profile::SpatialMode::Native) {
        if (settings.maxWidth || settings.maxHeight)
            return invalid("NATIVE cannot carry MAX_FIT bounds");
    } else if (settings.mode == profile::SpatialMode::MaxFit) {
        if ((!settings.maxWidth && !settings.maxHeight) ||
            (settings.maxWidth && *settings.maxWidth <= 0) ||
            (settings.maxHeight && *settings.maxHeight <= 0))
            return invalid("MAX_FIT requires positive bounds");
        // Select the smallest constrained rational factor, capped at one.
        std::int64_t numerator = 1, denominator = 1;
        if (settings.maxWidth && *settings.maxWidth < source.width) {
            numerator = *settings.maxWidth; denominator = source.width;
        }
        if (settings.maxHeight &&
            static_cast<std::int64_t>(*settings.maxHeight) * denominator <
                static_cast<std::int64_t>(source.height) * numerator) {
            numerator = *settings.maxHeight; denominator = source.height;
        }
        w = std::max<std::int64_t>(1, static_cast<std::int64_t>(source.width) * numerator / denominator);
        h = std::max<std::int64_t>(1, static_cast<std::int64_t>(source.height) * numerator / denominator);
    } else return invalid("Unknown spatial mode");
    if (static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) > limits.maxAnalysisPixels)
        return makeError(ErrorCode::ResourceExhausted, "Analysis pixel budget exceeded");
    return PixelSize{static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
}
[[nodiscard]] Result<PixelSize> nearestSourceScale(PixelSize original, double factor) {
    if (!std::isfinite(factor) || factor <= 0.0)
        return invalid("Non-positive or non-finite template factor");
    const double w = static_cast<double>(original.width) * factor;
    const double h = static_cast<double>(original.height) * factor;
    if (!std::isfinite(w) || !std::isfinite(h) ||
        w > std::numeric_limits<std::int32_t>::max() ||
        h > std::numeric_limits<std::int32_t>::max() || w < 0.5 || h < 0.5)
        return invalid("Scaled template cannot be represented");
    const auto wi = static_cast<std::int32_t>(std::floor(w + 0.5));
    const auto hi = static_cast<std::int32_t>(std::floor(h + 0.5));
    if (wi <= 0 || hi <= 0) return invalid("Scaled template rounded to zero");
    return PixelSize{wi, hi};
}
[[nodiscard]] Result<PixelSize> nearestAnalysisScale(PixelSize candidate, PixelSize source,
    PixelSize analysis) {
    // int32 products fit signed int64. Round halves up, no floating point drift.
    const std::int64_t w = (static_cast<std::int64_t>(candidate.width) * analysis.width + source.width / 2) / source.width;
    const std::int64_t h = (static_cast<std::int64_t>(candidate.height) * analysis.height + source.height / 2) / source.height;
    if (w < 1 || h < 1 || w > analysis.width || h > analysis.height)
        return invalid("Template cannot be represented in analysis raster");
    return PixelSize{static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
}
} // namespace

Result<AnalysisGeometry> makeAnalysisGeometry(const profile::GameProfile& game,
    const profile::TemplateDefinition& templ, PixelSize sourceSize, Phase phase,
    std::uint64_t formatEpoch, GeometryLimits limits) {
    if (!validSize(sourceSize) || !std::isfinite(limits.aspectTolerance) ||
        limits.aspectTolerance < 0.0 || limits.maxScales == 0)
        return invalid("Invalid source size or geometry limits");
    if (phase != Phase::Dense && phase != Phase::Coarse && phase != Phase::Refine)
        return invalid("Unknown analysis phase");
    PixelRect active;
    if (!fullRect(sourceSize, active)) return invalid("Invalid source dimensions");
    if (game.activeRegionNormalized) {
        auto r = normalizedRect(*game.activeRegionNormalized, sourceSize);
        if (!isSuccess(r)) return std::get<Error>(r);
        active = std::get<PixelRect>(r);
    }
    if (templ.searchRoiNormalized && templ.searchAnchor)
        return invalid("searchRoiNormalized conflicts with searchAnchor");
    PixelRect search{0, 0, sourceSize.width, sourceSize.height};
    bool clipped = false;
    if (templ.searchRoiNormalized) {
        auto r = normalizedRect(*templ.searchRoiNormalized, sourceSize);
        if (!isSuccess(r)) return std::get<Error>(r);
        search = std::get<PixelRect>(r);
    } else if (templ.searchAnchor) {
        auto r = anchoredRect(*templ.searchAnchor, sourceSize, active, clipped);
        if (!isSuccess(r)) return std::get<Error>(r);
        search = std::get<PixelRect>(r);
    }
    const auto& spatial = phase == Phase::Dense ? game.analysis.dense :
        (phase == Phase::Coarse ? game.analysis.coarse : game.analysis.refine);
    auto dimensions = spatialSize(sourceSize, spatial, limits);
    if (!isSuccess(dimensions)) return std::get<Error>(dimensions);
    const PixelSize analysis = std::get<PixelSize>(dimensions);
    auto mapped = mapRect(search, sourceSize, analysis);
    if (!isSuccess(mapped)) return std::get<Error>(mapped);
    return AnalysisGeometry{sourceSize, active, search, analysis, std::get<PixelRect>(mapped),
        phase, formatEpoch, clipped, static_cast<double>(analysis.width) / sourceSize.width,
        static_cast<double>(analysis.height) / sourceSize.height};
}

Result<TemplateGeometry> planTemplateGeometry(const profile::GameProfile& game,
    const profile::TemplateDefinition& templ, PixelSize sourceSize, Phase phase,
    std::uint64_t formatEpoch, GeometryLimits limits) {
    auto g = makeAnalysisGeometry(game, templ, sourceSize, phase, formatEpoch, limits);
    if (!isSuccess(g)) return std::get<Error>(g);
    TemplateGeometry plan;
    plan.geometry = std::get<AnalysisGeometry>(g);
    const PixelRect sourceRoi = templ.sourceRoiPx;
    if (!validSize(templ.referenceFrame.displaySize) ||
        !validRect(sourceRoi, templ.referenceFrame.displaySize))
        return invalid("Invalid original template sourceRoiPx");
    const PixelSize original{sourceRoi.width, sourceRoi.height};
    if ((templ.scaleBasis != profile::ScaleBasis::Source &&
            templ.scaleBasis != profile::ScaleBasis::Active) ||
        (templ.scaleMode != profile::ScaleMode::Fixed &&
            templ.scaleMode != profile::ScaleMode::ReferenceSize &&
            templ.scaleMode != profile::ScaleMode::MultiScale))
        return invalid("Unknown template scale setting");
    double base = 1.0;
    if (templ.scaleMode != profile::ScaleMode::Fixed) {
        const PixelSize reference = templ.scaleBasis == profile::ScaleBasis::Active ?
            templ.referenceActiveSize : templ.referenceFrame.displaySize;
        const PixelSize target = templ.scaleBasis == profile::ScaleBasis::Active ?
            PixelSize{plan.geometry.activeRect.width, plan.geometry.activeRect.height} : sourceSize;
        if (!validSize(reference)) return invalid("Missing valid referenceActiveSize");
        const double sx = static_cast<double>(target.width) / reference.width;
        const double sy = static_cast<double>(target.height) / reference.height;
        if (std::abs(sx - sy) > limits.aspectTolerance * std::max(sx, sy))
            return makeError(ErrorCode::Unsupported, "Reference/target aspect mismatch; explicit tolerance or variant required");
        base = sx;
    }
    if (templ.scales.size() > limits.maxScales)
        return makeError(ErrorCode::ResourceExhausted, "Scale candidate budget exceeded");
    if (templ.scales.empty() || (templ.scaleMode != profile::ScaleMode::MultiScale &&
        (templ.scales.size() != 1 || templ.scales.front() != 1.0)))
        return invalid("Invalid scale candidate list");
    const auto search = plan.geometry.analysisSearchRect;
    for (std::size_t i = 0; i < templ.scales.size(); ++i) {
        const double factor = templ.scaleMode == profile::ScaleMode::Fixed ? 1.0 :
            base * (templ.scaleMode == profile::ScaleMode::MultiScale ? templ.scales[i] : 1.0);
        auto native = nearestSourceScale(original, factor);
        if (!isSuccess(native)) {
            plan.rejected.push_back({i, std::get<Error>(native).message});
            continue;
        }
        // The enclosing analysis ROI may gain edge pixels. It cannot turn a
        // template that never fit the native search area into a legal scale.
        const auto physical = std::get<PixelSize>(native);
        if (physical.width > plan.geometry.sourceSearchRect.width ||
            physical.height > plan.geometry.sourceSearchRect.height) {
            plan.rejected.push_back({i, "Template larger than source search ROI"});
            continue;
        }
        auto reduced = nearestAnalysisScale(physical, sourceSize, plan.geometry.analysisSize);
        if (!isSuccess(reduced)) {
            plan.rejected.push_back({i, std::get<Error>(reduced).message});
            continue;
        }
        const auto candidate = std::get<PixelSize>(reduced);
        if (candidate.width > search.width || candidate.height > search.height) {
            plan.rejected.push_back({i, "Template larger than analysis search ROI"});
            continue;
        }
        const bool duplicate = std::any_of(plan.candidates.begin(), plan.candidates.end(),
            [&](const ScaledTemplate& prior) {
                return prior.analysisSize.width == candidate.width &&
                    prior.analysisSize.height == candidate.height;
            });
        if (duplicate) {
            plan.rejected.push_back({i, "Duplicate analysis-raster dimensions"});
            continue;
        }
        plan.candidates.push_back({i, factor, physical, candidate});
        if (templ.scaleMode != profile::ScaleMode::MultiScale) break;
    }
    if (plan.candidates.empty())
        return makeError(ErrorCode::Unsupported, "No template scale fits both source and analysis search ROIs");
    return plan;
}

Result<profile::PixelRect> analysisBBoxToSource(const AnalysisGeometry& g, PixelRect box) {
    if (!validRect(g.sourceSearchRect, g.sourceSize) ||
        !validRect(g.analysisSearchRect, g.analysisSize) ||
        !validRect(box, g.analysisSize)) return invalid("Invalid analysis bbox or geometry");
    const std::int64_t right = static_cast<std::int64_t>(box.x) + box.width;
    const std::int64_t bottom = static_cast<std::int64_t>(box.y) + box.height;
    const auto roi = g.analysisSearchRect;
    if (box.x < roi.x || box.y < roi.y ||
        right > static_cast<std::int64_t>(roi.x) + roi.width ||
        bottom > static_cast<std::int64_t>(roi.y) + roi.height)
        return invalid("Analysis bbox exceeds mapped search ROI");
    return mapRect(box, g.analysisSize, g.sourceSize);
}

Result<profile::PixelRect> guiSelectionToSource(PixelSize source, const Affine2d& m,
    Point2d p, Point2d q) {
    const std::array<double, 10> values{m.a, m.b, m.c, m.d, m.e, m.f,
        p.x, p.y, q.x, q.y};
    if (!validSize(source) || !std::all_of(values.begin(), values.end(),
        [](double x) { return std::isfinite(x); }))
        return invalid("Invalid GUI affine or coordinates");
    if (p.x == q.x || p.y == q.y)
        return invalid("GUI selection must have positive area before rounding");
    const double determinant = m.a * m.e - m.b * m.d;
    if (!std::isfinite(determinant) || determinant == 0.0)
        return makeError(ErrorCode::Unsupported, "Non-invertible display transform");
    const double x0 = std::min(p.x, q.x), x1 = std::max(p.x, q.x);
    const double y0 = std::min(p.y, q.y), y1 = std::max(p.y, q.y);
    const std::array<Point2d, 4> corners{{{x0, y0}, {x0, y1}, {x1, y0}, {x1, y1}}};
    double left = std::numeric_limits<double>::infinity();
    double top = left, right = -left, bottom = -left;
    for (const auto& c : corners) {
        const double u = c.x - m.c, v = c.y - m.f;
        const double x = (m.e * u - m.b * v) / determinant;
        const double y = (-m.d * u + m.a * v) / determinant;
        if (!std::isfinite(x) || !std::isfinite(y))
            return makeError(ErrorCode::Unsupported, "Display inverse overflows");
        left = std::min(left, x); top = std::min(top, y);
        right = std::max(right, x); bottom = std::max(bottom, y);
    }
    // Clamp before integer conversion: very large GUI coordinates must not
    // overflow a signed integer or turn an out-of-view box into an in-view box.
    left = std::clamp(std::floor(left), 0.0, static_cast<double>(source.width));
    top = std::clamp(std::floor(top), 0.0, static_cast<double>(source.height));
    right = std::clamp(std::ceil(right), 0.0, static_cast<double>(source.width));
    bottom = std::clamp(std::ceil(bottom), 0.0, static_cast<double>(source.height));
    if (right <= left || bottom <= top) return invalid("GUI selection has no in-frame area");
    return PixelRect{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
        static_cast<std::int32_t>(right - left), static_cast<std::int32_t>(bottom - top)};
}
} // namespace acgv::vision
