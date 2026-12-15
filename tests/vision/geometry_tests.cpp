#include "acgv/vision/geometry.hpp"
#include "../profile/profile_fixture.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>

namespace {
using namespace acgv;
using namespace acgv::profile;
using namespace acgv::vision;
using testmedia::check;
using testmedia::expectError;
using testmedia::take;

void rect(PixelRect r, int x, int y, int w, int h) {
    check(r.x == x && r.y == y && r.width == w && r.height == h, "Unexpected half-open bounds.");
}

void sizeIs(PixelSize r, int w, int h) {
    check(r.width == w && r.height == h, "Unexpected raster dimensions.");
}

void searchRegions(GameProfile game) {
    auto& t = game.templates.at(0);
    const auto geometry = [&] { return makeAnalysisGeometry(game, t, {1920, 1080}, Phase::Dense); };
    game.activeRegionNormalized = NormalizedRect{0, .25, 1, .5};
    const auto full = take(geometry(), "No search restriction");
    rect(full.activeRect, 0, 270, 1920, 540);
    rect(full.sourceSearchRect, 0, 0, 1920, 1080);

    t.searchRoiNormalized = NormalizedRect{.25, .25, .5, .5};
    const auto normalized = take(geometry(), "Normalized search");
    rect(normalized.sourceSearchRect, 480, 270, 960, 540);
    rect(normalized.analysisSearchRect, 480, 270, 960, 540);
    rect(take(analysisBBoxToSource(normalized, {480, 270, 40, 30}), "Native box"), 480, 270, 40, 30);
    expectError(analysisBBoxToSource(normalized, {479, 270, 40, 30}), ErrorCode::InvalidConfig,
        "Box outside search region");
    t.searchAnchor = SearchAnchor{XAnchor::Center, YAnchor::Bottom, 0, 0, .5, .5,
        AnchorUnits::Normalized, AnchorRegion::Active};
    expectError(geometry(), ErrorCode::InvalidConfig, "Conflicting ROI fields");
    t.searchRoiNormalized.reset();
    rect(take(geometry(), "Active anchor").sourceSearchRect, 480, 540, 960, 270);
    t.searchAnchor->offsetX = 1.2;
    expectError(geometry(), ErrorCode::InvalidConfig, "Completely outside");
    t.searchAnchor->offsetX = -.5;
    const auto clipped = take(geometry(), "Clipped anchor");
    check(clipped.searchClipped, "Partial overlap reports clipping.");
    rect(clipped.sourceSearchRect, 0, 540, 480, 270);
    t.searchAnchor = SearchAnchor{XAnchor::Right, YAnchor::Top, -4.5, 6.25, 16, 20,
        AnchorUnits::Pixels, AnchorRegion::Source};
    const auto anchored = take(geometry(), "Fractional source offsets");
    rect(anchored.sourceSearchRect, 1899, 6, 17, 21);
    check(!anchored.searchClipped, "Rounding within source is not clipping.");
    t.searchAnchor->offsetX = std::numeric_limits<double>::quiet_NaN();
    expectError(geometry(), ErrorCode::InvalidConfig, "Nonfinite anchor");
}

void spatialModes(GameProfile game) {
    const auto& t = game.templates.at(0);
    const auto native = take(makeAnalysisGeometry(game, t, {1919, 1079}, Phase::Dense, 7), "Native");
    sizeIs(native.analysisSize, 1919, 1079);
    rect(native.sourceSearchRect, 0, 0, 1919, 1079);
    check(native.formatEpoch == 7 && native.phase == Phase::Dense, "Retain epoch and phase.");
    const auto coarse = [&] { return makeAnalysisGeometry(game, t, {3840, 2160}, Phase::Coarse); };
    game.analysis.coarse = {SpatialMode::MaxFit, 1280, 720};
    const auto third = take(coarse(), "Third-size");
    sizeIs(third.analysisSize, 1280, 720);
    rect(take(analysisBBoxToSource(third, {100, 30, 100, 100}), "Reverse"), 300, 90, 300, 300);
    expectError(analysisBBoxToSource(third, {-1, 1, 1, 1}), ErrorCode::InvalidConfig, "Negative box");
    game.analysis.coarse.maxWidth = 1279;
    const auto odd = take(makeAnalysisGeometry(game, t, {3841, 2161}, Phase::Coarse), "Odd size");
    sizeIs(odd.analysisSize, 1279, 719);
    check(odd.scaleX == 1279.0 / 3841 && odd.scaleY == 719.0 / 2161, "Use both actual ratios.");
    sizeIs(take(makeAnalysisGeometry(game, t, {3841, 2161}, Phase::Refine), "Refine").analysisSize,
        3841, 2161);
    game.analysis.coarse = {SpatialMode::MaxFit, 1, 1};
    sizeIs(take(coarse(), "Minimum size").analysisSize, 1, 1);
    game.analysis.coarse = {SpatialMode::MaxFit, {}, {}};
    expectError(coarse(), ErrorCode::InvalidConfig, "Missing bounds");
    game.analysis.coarse = {SpatialMode::Native, 1280, {}};
    expectError(coarse(), ErrorCode::InvalidConfig, "Native with bounds");
    GeometryLimits limits;
    limits.maxAnalysisPixels = 1000;
    expectError(makeAnalysisGeometry(game, t, {1920, 1080}, Phase::Dense, 0, limits),
        ErrorCode::ResourceExhausted, "Pixel budget");
}

void scaleCandidates(GameProfile game) {
    auto& t = game.templates.at(0);
    t.sourceRoiPx = {100, 200, 40, 30};
    game.analysis.coarse = {SpatialMode::MaxFit, 1280, 720};
    game.activeRegionNormalized = NormalizedRect{0, .25, 1, .5};
    const auto plan = [&](int width = 3840) {
        return planTemplateGeometry(game, t, {width, 2160}, Phase::Coarse);
    };
    t.scaleMode = ScaleMode::ReferenceSize;
    const auto doubled = take(plan(), "Reference");
    sizeIs(doubled.candidates.at(0).sourceSize, 80, 60);
    sizeIs(doubled.candidates.at(0).analysisSize, 27, 20);
    t.scaleMode = ScaleMode::MultiScale;
    t.scales = {1, .5, 2, 2.001, 1e-12};
    const auto multi = take(plan(), "Multiscale");
    check(multi.candidates.size() == 3 && multi.candidates.at(2).scaleIndex == 2 &&
        multi.rejected.size() == 2 && multi.rejected[0].scaleIndex == 3 &&
        multi.rejected[1].scaleIndex == 4, "Keep first size and diagnose duplicate/vanishing scales.");
    expectError(plan(3440), ErrorCode::Unsupported, "Aspect ratio mismatch");
    t.scaleMode = ScaleMode::Fixed;
    t.scales = {1};
    sizeIs(take(plan(3440), "Fixed across aspect ratios").candidates.at(0).sourceSize, 40, 30);
    t.scaleMode = ScaleMode::ReferenceSize;
    t.scaleBasis = ScaleBasis::Active;
    t.referenceActiveSize = {1920, 540};
    sizeIs(take(plan(), "Active scale").candidates.at(0).sourceSize, 80, 60);
    t.referenceActiveSize = {};
    expectError(plan(), ErrorCode::InvalidConfig, "Missing active size");
    t.scaleMode = ScaleMode::MultiScale;
    t.scaleBasis = ScaleBasis::Source;
    t.scales = {1e-12};
    expectError(plan(), ErrorCode::Unsupported, "All scales vanish");
}

void displayMapping() {
    constexpr PixelSize source{1920, 1080};
    constexpr Affine2d gui{.5, 0, 100, 0, .5, 50};
    rect(take(guiSelectionToSource(source, gui, {125, 100}, {150, 140}), "Drag"), 50, 100, 50, 80);
    rect(take(guiSelectionToSource(source, gui, {150, 140}, {125, 100}), "Reverse"), 50, 100, 50, 80);
    rect(take(guiSelectionToSource(source, {0, -1, 1080, 1, 0, 0}, {980, 100}, {880, 200}),
        "Rotation"), 100, 100, 100, 100);
    rect(take(guiSelectionToSource(source, gui, {-5, -12}, {105.25, 55.25}), "Letterbox"),
        0, 0, 11, 11);
    expectError(guiSelectionToSource(source, {0, 0, 0, 0, 0, 0}, {0, 0}, {1, 1}),
        ErrorCode::Unsupported, "Singular transform");
    expectError(guiSelectionToSource(source, gui, {-1e20, -1e20}, {-1e18, -1e18}),
        ErrorCode::InvalidConfig, "Outside content");
}
// A downsampled box must cover the continuous projection, but dropping one
// pixel from any side must lose coverage. Check cross-products, independently
// of the implementation's integer division, on both axes in both directions.
void minimalCover(int x, int length, int from, int u, int extent, int to) {
    const auto left = static_cast<std::int64_t>(x) * to;
    const auto right = static_cast<std::int64_t>(x + length) * to;
    const auto lo = static_cast<std::int64_t>(u) * from;
    const auto hi = static_cast<std::int64_t>(u + extent) * from;
    check(lo <= left && left < lo + from && hi - from < right && right <= hi,
        "Expected minimal enclosing half-open interval.");
}

void rasterMatrix(GameProfile game) {
    // R01-R18 are coordinate inputs only. No codec or 8K performance claim.
    constexpr std::array<PixelSize, 18> sizes{{
        {640, 480}, {1280, 720}, {1280, 800}, {1366, 768}, {1920, 1080},
        {1920, 1200}, {2560, 1440}, {2560, 1600}, {3440, 1440}, {3840, 2160},
        {4096, 2160}, {5120, 1440}, {1080, 1920}, {1001, 777}, {7680, 4320},
        {960, 540}, {1080, 1080}, {853, 479}}};
    game.analysis.coarse = {SpatialMode::MaxFit, 641, 359};
    game.analysis.refine = {SpatialMode::MaxFit, {}, 600};
    auto& t = game.templates.at(0);
    t.searchAnchor = SearchAnchor{XAnchor::Right, YAnchor::Bottom, -7, -13, 253, 109,
        AnchorUnits::Pixels, AnchorRegion::Source};
    for (const auto source : sizes) {
        for (const auto phase : {Phase::Dense, Phase::Coarse, Phase::Refine}) {
            const auto g = take(makeAnalysisGeometry(game, t, source, phase), "Matrix phase");
            const auto w = source.width, h = source.height;
            const auto aw = g.analysisSize.width, ah = g.analysisSize.height;
            if (phase == Phase::Dense) sizeIs(g.analysisSize, w, h);
            if (phase == Phase::Coarse) {
                check(aw <= 641 && ah <= 359 && (aw == 641 || ah == 359), "Coarse bounds.");
            }
            if (phase == Phase::Refine) check(ah == std::min(h, 600), "Height cap.");
            check(aw <= w && ah <= h && aw > 0 && ah > 0, "Never upscale.");
            const int residual = aw * h - ah * w;
            check(-h < residual && residual < w, "Fit differs by less than one pixel.");
            const auto a = g.analysisSearchRect;
            rect(g.sourceSearchRect, w - 260, h - 122, 253, 109);
            minimalCover(w - 260, 253, w, a.x, a.width, aw);
            minimalCover(h - 122, 109, h, a.y, a.height, ah);
            for (const auto box : {a, PixelRect{a.x, a.y, 1, 1},
                    PixelRect{a.x + a.width - 1, a.y + a.height - 1, 1, 1}}) {
                const auto back = take(analysisBBoxToSource(g, box), "Enclosing source box");
                minimalCover(box.x, box.width, aw, back.x, back.width, w);
                minimalCover(box.y, box.height, ah, back.y, back.height, h);
            }
        }
    }
}

void edgeCases(GameProfile game) {
    auto& t = game.templates.at(0);
    expectError(guiSelectionToSource({100, 100}, {}, {1.5, 2.5}, {1.5, 12.5}),
        ErrorCode::InvalidConfig, "Zero-width fractional drag");
    expectError(guiSelectionToSource({100, 100}, {}, {1.5, 2.5}, {12.5, 2.5}),
        ErrorCode::InvalidConfig, "Zero-height fractional drag");
    expectError(makeAnalysisGeometry(game, t, {100, 100}, static_cast<Phase>(99)),
        ErrorCode::InvalidConfig, "Unknown phase");
    t.searchAnchor = SearchAnchor{XAnchor::Left, YAnchor::Top, 0, 0, .1, .2,
        AnchorUnits::Normalized, AnchorRegion::Source};
    const auto anchor = take(makeAnalysisGeometry(game, t, {100, 100}, Phase::Dense), "Decimal anchor");
    rect(anchor.sourceSearchRect, 0, 0, 10, 20);
    t.searchAnchor->units = static_cast<AnchorUnits>(99);
    expectError(makeAnalysisGeometry(game, t, {100, 100}, Phase::Dense), ErrorCode::InvalidConfig,
        "Unknown anchor units");
    game.analysis.coarse = {SpatialMode::MaxFit, 10, 10};
    t.searchAnchor = SearchAnchor{XAnchor::Left, YAnchor::Top, 1, 1, 3, 3,
        AnchorUnits::Pixels, AnchorRegion::Source};
    // A 4x3 template is wider than the 3x3 source ROI even if both round to 1x1.
    expectError(planTemplateGeometry(game, t, {40, 40}, Phase::Coarse),
        ErrorCode::Unsupported, "Oversize template after downsampling");
    t.searchAnchor.reset();
    t.scaleMode = static_cast<ScaleMode>(99);
    expectError(planTemplateGeometry(game, t, {1920, 1080}, Phase::Dense),
        ErrorCode::InvalidConfig, "Unknown scale mode");
    t.scaleMode = ScaleMode::Fixed;
    t.scales = {.5};
    expectError(planTemplateGeometry(game, t, {1920, 1080}, Phase::Dense),
        ErrorCode::InvalidConfig, "FIXED requires unit scale");
    t.scaleMode = ScaleMode::MultiScale;
    t.scales = {1, .5};
    GeometryLimits limits;
    limits.maxScales = 1;
    expectError(planTemplateGeometry(game, t, {1920, 1080}, Phase::Dense, 0, limits),
        ErrorCode::ResourceExhausted, "Scale budget");
}
} // namespace

int main() {
    try {
        const testprofile::AssetFixture asset;
        const auto game = testprofile::parse(testprofile::profileDocument(asset));
        searchRegions(game);
        spatialModes(game);
        scaleCandidates(game);
        displayMapping();
        rasterMatrix(game);
        edgeCases(game);
        std::cout << "Geometry checks passed: " << testmedia::checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Geometry failure: " << e.what() << '\n';
        return 1;
    }
}
