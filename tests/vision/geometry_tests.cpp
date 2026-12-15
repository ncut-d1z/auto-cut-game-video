#include "acgv/vision/geometry.hpp"
#include "../profile/profile_fixture.hpp"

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
} // namespace

int main() {
    try {
        const testprofile::AssetFixture asset;
        const auto game = testprofile::parse(testprofile::profileDocument(asset));
        searchRegions(game);
        spatialModes(game);
        scaleCandidates(game);
        displayMapping();
        std::cout << "Geometry checks passed: " << testmedia::checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Geometry failure: " << e.what() << '\n';
        return 1;
    }
}
