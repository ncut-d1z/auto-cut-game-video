#include "acgv/vision/matcher.hpp"
#include "../../src/vision/score.hpp"
#include "../profile/profile_fixture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
#include <stop_token>
#include <utility>
#include <vector>

namespace {
using namespace acgv;
using namespace acgv::profile;
using namespace acgv::vision;
using testmedia::check;
using testmedia::expectError;
using testmedia::take;
using testprofile::AssetFixture;
using Bytes = std::vector<std::uint8_t>;

constexpr double scoreTolerance = 2e-5; // ROADMAP 3.3.3, registered before implementation
constexpr std::array methods{MatchingMethod::CcoeffNormed, MatchingMethod::CcorrNormed,
    MatchingMethod::SqdiffNormed};
double maxError = 0;
std::size_t comparisons = 0;

template<class Generate>
Bytes image(int w, int h, Generate generate) {
    Bytes result;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
                result.push_back(static_cast<std::uint8_t>(generate(x, y, c)));
    return result;
}

void replacePattern(AssetFixture& asset, Bytes pixels) {
    check(pixels.size() == 36, "Expected 4x3 BGR template.");
    asset.expectedBgr = std::move(pixels);
    const cv::Mat view(3, 4, CV_8UC3, asset.expectedBgr.data());
    check(cv::imencode(".png", view, asset.encoded), "Encode alternate pattern.");
    asset.hash = testprofile::encodedSha256(asset.encoded);
    testprofile::writeBytes(asset.path(), asset.encoded);
}

media::BgrFrame frame(int w, int h, Bytes pixels) {
    check(pixels.size() == static_cast<std::size_t>(w * h * 3), "Expected complete frame.");
    FrameKey key{take(SourceId::parse("scene"), "source"), 2, {42}, 17, -100, -99,
        {1, 90000}, TimestampQuality::Original};
    return {key, w, h, w * 3, std::make_shared<const Bytes>(std::move(pixels)),
        {}, {}, 12, "bgr24", "rgb", "full", "bt709", "bt709", "unspecified", {}, false};
}

void embed(Bytes& pixels, int width, int left, int top, const AssetFixture& asset) {
    for (int y = 0; y < 3; ++y)
        std::copy_n(asset.expectedBgr.data() + 12 * y, 12,
            pixels.data() + 3 * ((top + y) * width + left));
}

GameProfile profileFor(const AssetFixture& asset, MatchingMethod method, Preprocess prep = Preprocess::Bgr) {
    auto game = testprofile::parse(testprofile::profileDocument(asset));
    auto& t = game.templates.at(0);
    t.method = method;
    t.preprocess = prep;
    t.threshold = method == MatchingMethod::SqdiffNormed ? .001 : .999;
    return game;
}

AnalysisInput prepare(const AssetFixture& asset, const GameProfile& game,
    const media::BgrFrame& scene, Phase phase = Phase::Dense) {
    auto snapshot = take(freezeProfile(game, asset.directory.path()), "Freeze matcher fixture");
    return take(prepareAnalysisInput(scene, std::move(snapshot), 0, phase), "Prepare matcher input");
}

AnalysisId analysis() { return take(AnalysisId::parse("detector"), "analysis"); }

FrameDetection run(const AnalysisInput& input) {
    const auto id = analysis();
    auto result = take(OpenCvTemplateMatcher{}.match(id, input), "CPU match");
    const auto& s = result.statistics;
    check(s.positions == s.valid + s.degenerateTemplate + s.degenerateWindow + s.invalidResponse,
        "Account for every position.");
    check(result.analysisId == id && sameTimeline(result.key, input.key()) &&
        result.key.originalPts == input.key().originalPts && result.key.displayIndex == input.key().displayIndex &&
        result.geometry.formatEpoch == input.plan().geometry.formatEpoch &&
        result.profileHash == input.snapshot().contentHash() && result.purpose == input.snapshot().purpose() &&
        result.templateId == input.definition().templateId, "Detection identity.");
    return result;
}

// Exhaustive, two-pass per-window reference. No integral image, OpenCV
// matching, or production validity checks. Gray fixtures have B == G == R.
struct Expected {
    std::uint64_t valid{};
    double score{};
    int x{}, y{};
};

Expected reference(const AssetFixture& asset, const media::BgrFrame& scene, PixelRect roi,
    MatchingMethod method, Preprocess prep) {
    const int channels = prep == Preprocess::Grayscale ? 1 : 3;
    const bool lower = method == MatchingMethod::SqdiffNormed;
    Expected best;
    for (int y = roi.y; y <= roi.y + roi.height - 3; ++y) {
        for (int x = roi.x; x <= roi.x + roi.width - 4; ++x) {
            double dot = 0, diff = 0, aa = 0, bb = 0;
            for (int c = 0; c < channels; ++c) {
                std::array<double, 12> a{}, b{};
                double ma = 0, mb = 0;
                for (std::size_t k = 0; k < 12; ++k) {
                    const auto channel = static_cast<std::size_t>(c);
                    a[k] = asset.expectedBgr.at(k * 3 + channel);
                    b[k] = scene.pixels->at(static_cast<std::size_t>(y * scene.stride + x * 3 + c)
                        + (k / 4) * static_cast<std::size_t>(scene.stride) + (k % 4) * 3);
                    if (method == MatchingMethod::CcoeffNormed) {
                        ma += a[k] / 12;
                        mb += b[k] / 12;
                    }
                }
                for (std::size_t k = 0; k < 12; ++k) {
                    const auto u = a[k] - ma, v = b[k] - mb;
                    aa += u * u;
                    bb += v * v;
                    dot += u * v;
                    diff += (u - v) * (u - v);
                }
            }
            if (aa == 0 || bb == 0) continue;
            const auto score = lower ? std::min(1.0, diff / std::sqrt(aa * bb)) : dot / std::sqrt(aa * bb);
            if (!best.valid || (lower ? score < best.score : score > best.score)) {
                best.score = score;
                best.x = x;
                best.y = y;
            }
            ++best.valid;
        }
    }
    return best;
}

void compare(const Expected& expected, const FrameDetection& actual) {
    check(actual.statistics.valid == expected.valid, "Valid count differs from exhaustive reference.");
    check(expected.valid > 0 && actual.best.has_value(), "Expected an observable match or miss.");
    const auto& best = *actual.best;
    const auto& box = best.box.source;
    check(box.x == expected.x && box.y == expected.y && box.width == 4 && box.height == 3,
        "Best box differs from exhaustive reference.");
    const auto error = std::abs(best.score - expected.score);
    ++comparisons;
    maxError = std::max(maxError, error);
    check(error <= scoreTolerance, "Best score differs from double reference.");
}

void scoreAndThreshold() {
    for (const auto prep : {Preprocess::Bgr, Preprocess::Grayscale}) {
        AssetFixture asset;
        const bool gray = prep == Preprocess::Grayscale;
        if (gray) replacePattern(asset, image(4, 3,
            [](int x, int y, int) { return (37 * x + 89 * y + x * y * 11 + 12) % 256; }));
        for (const auto method : methods) {
            auto game = profileFor(asset, method, prep);
            auto& t = game.templates.at(0);
            t.searchAnchor = SearchAnchor{XAnchor::Left, YAnchor::Top, 2, 1, 6, 5,
                AnchorUnits::Pixels, AnchorRegion::Source};
            const bool lower = method == MatchingMethod::SqdiffNormed;
            auto pixels = image(8, 6, [gray](int x, int y, int c) {
                return (29 * x + 61 * y + 71 * x * y + (gray ? 0 : c * 83) + 35) % 256;
            });
            const auto negative = frame(8, 6, pixels);
            const auto miss = run(prepare(asset, game, negative));
            check(miss.status == DetectionStatus::Miss && miss.statistics.positions == 9,
                "Negative search retains a valid miss and its complete coverage.");
            check(miss.direction == (lower ? ScoreDirection::LowerIsBetter : ScoreDirection::HigherIsBetter),
                "Method direction.");
            compare(reference(asset, negative, {2, 1, 6, 5}, method, prep), miss);
            const double score = miss.best->score;
            check(score > (method == MatchingMethod::CcoeffNormed ? -1 : 0) && score < 1,
                "Threshold reference is strictly inside its score domain.");
            for (const auto threshold : {std::nextafter(score, -2.), score, std::nextafter(score, 2.)}) {
                t.threshold = threshold;
                const auto tested = run(prepare(asset, game, negative));
                const bool hit = lower ? score <= threshold : score >= threshold;
                check(tested.best && tested.best->score == score && tested.effectiveThreshold == threshold &&
                    tested.status == (hit ? DetectionStatus::Hit : DetectionStatus::Miss),
                    "Exact threshold and adjacent representable values.");
            }
            t.threshold = lower ? .001 : .999;
            embed(pixels, 8, 4, 3, asset);
            const auto positive = frame(8, 6, std::move(pixels));
            const auto detected = run(prepare(asset, game, positive));
            compare(reference(asset, positive, {2, 1, 6, 5}, method, prep), detected);
            check(detected.status == DetectionStatus::Hit && detected.best->box.source.x == 4 &&
                detected.best->box.source.y == 3, "Known pattern at bottom-right of offset ROI.");
        }
    }
}

void invalidWindows() {
    AssetFixture asset;
    replacePattern(asset, image(4, 3, [](int x, int y, int) { return 20 + 50 * x + 10 * y; }));
    const auto black = frame(8, 6, Bytes(8 * 6 * 3, 0));
    const auto color = frame(8, 6, image(8, 6, [](int, int, int c) { return 16 + 64 * c; }));
    for (const auto method : methods) {
        const auto game = profileFor(asset, method);
        const auto blank = run(prepare(asset, game, black));
        check(blank.status == DetectionStatus::InvalidCandidate && !blank.best &&
            !blank.diagnostic.empty() && blank.statistics.degenerateWindow == 20,
            "All-zero windows have no usable normalization.");
        const auto flat = run(prepare(asset, game, color));
        const bool centered = method == MatchingMethod::CcoeffNormed;
        check(flat.statistics.valid == (centered ? 0U : 20U) && flat.best.has_value() != centered,
            "Different constant channels have energy but zero spatial variance.");
    }
    const auto scene = frame(5, 3, image(5, 3, [](int x, int, int) { return x < 4 ? 192 : 0; }));
    const auto game = profileFor(asset, MatchingMethod::CcoeffNormed);
    const auto mixed = run(prepare(asset, game, scene));
    check(mixed.status == DetectionStatus::Miss && mixed.best && mixed.best->score < 0 &&
        mixed.best->box.source.x == 1 && mixed.statistics.degenerateWindow == 1 &&
        mixed.statistics.valid == 1, "A constant window must not hide a valid negative correlation.");
    compare(reference(asset, scene, {0, 0, 5, 3}, MatchingMethod::CcoeffNormed, Preprocess::Bgr), mixed);
}

void scalesAndTies() {
    AssetFixture asset;
    auto game = profileFor(asset, MatchingMethod::CcoeffNormed);
    auto& t = game.templates.at(0);
    t.referenceFrame.displaySize = {8, 6};
    t.sourceRoiPx = {0, 0, 4, 3};
    t.scaleMode = ScaleMode::MultiScale;
    t.scales = {.25, 1, 1.01, 2};
    auto pixels = image(8, 6, [](int x, int y, int c) { return (21 * x + 67 * y + c) % 256; });
    embed(pixels, 8, 4, 3, asset);
    const auto scene = frame(8, 6, std::move(pixels));
    const auto detected = run(prepare(asset, game, scene));
    check(detected.status == DetectionStatus::Hit && detected.best &&
        detected.best->scale.scaleIndex == 1 && detected.best->box.source.x == 4 &&
        detected.best->box.source.y == 3 && detected.statistics.positions == 69 &&
        detected.statistics.degenerateTemplate == 48 && detected.rejectedScales.size() == 1 &&
        detected.rejectedScales[0].scaleIndex == 2, "All scales evaluated with original ordinals.");
    t.scales = {.25};
    const auto invalid = run(prepare(asset, game, scene));
    check(invalid.status == DetectionStatus::InvalidCandidate && !invalid.best &&
        invalid.statistics.degenerateTemplate == 48 && invalid.statistics.lowTextureScales.size() == 1,
        "An otherwise valid pattern may become constant at an analysis scale.");

    // Constant nonzero patches are legitimate for SQDIFF. Both scales and
    // all locations tie exactly; the first scale, row and column must win.
    replacePattern(asset, Bytes(36, 64));
    auto tied = profileFor(asset, MatchingMethod::SqdiffNormed);
    // Both definitions refer to the same constant PNG. Reject the remaining
    // CCOEFF definition, then use SQDIFF for the independent END as well.
    expectError(freezeProfile(tied, asset.directory.path()), ErrorCode::InvalidConfig,
        "An enabled constant CCOEFF template must block the snapshot");
    const auto trial = take(freezeTrialProfile(tied, asset.directory.path()), "Try constant CCOEFF");
    const auto warning = run(take(prepareAnalysisInput(scene, trial, 1, Phase::Dense), "Trial input"));
    check(warning.purpose == SnapshotPurpose::Trial && !warning.best &&
        warning.status == DetectionStatus::InvalidCandidate &&
        warning.statistics.degenerateTemplate == warning.statistics.positions &&
        warning.statistics.lowTextureScales == std::vector<std::size_t>{0},
        "The editor gets a quality warning and no fabricated hit.");
    tied.templates.at(1).method = MatchingMethod::SqdiffNormed;
    auto& def = tied.templates.at(0);
    def.referenceFrame.displaySize = {8, 6};
    def.sourceRoiPx = {0, 0, 4, 3};
    def.scaleMode = ScaleMode::MultiScale;
    def.scales = {1, .5};
    def.threshold = 0;
    const auto tie = run(prepare(asset, tied, frame(8, 6, Bytes(144, 64))));
    check(tie.status == DetectionStatus::Hit && tie.best && tie.best->score == 0 &&
        tie.best->scale.scaleIndex == 0 && tie.best->box.source.x == 0 && tie.best->box.source.y == 0 &&
        tie.statistics.valid == 55 && tie.statistics.lowTextureScales.size() == 2,
        "Stable same-score order and low-texture warning independent of energy.");
}

void policyAndBudgets() {
    AssetFixture asset;
    auto game = profileFor(asset, MatchingMethod::SqdiffNormed);
    game.analysis.mode = AnalysisMode::CoarseToFine;
    game.analysis.coarseHz = 2;
    game.analysis.refineMarginMs = 100;
    auto& t = game.templates.at(0);
    t.threshold = 0;
    t.coarseThreshold = 1;
    const auto scene = frame(8, 6, Bytes(144, 128));
    const auto input = prepare(asset, game, scene, Phase::Coarse);
    const auto coarse = run(input);
    const auto fine = run(prepare(asset, game, scene, Phase::Refine));
    check(coarse.status == DetectionStatus::Hit && coarse.effectiveThreshold == 1 &&
        fine.status == DetectionStatus::Miss && fine.effectiveThreshold == 0 &&
        coarse.best && fine.best && coarse.best->score == fine.best->score, "Coarse-only threshold.");
    t.coarseThreshold.reset();
    const auto fallback = run(prepare(asset, game, scene, Phase::Coarse));
    check(fallback.status == DetectionStatus::Miss && fallback.effectiveThreshold == 0,
        "Coarse threshold defaults to the regular one.");
    const auto id = analysis();
    OpenCvTemplateMatcher matcher;
    MatchLimits limits;
    limits.maxPositions = 20;
    limits.maxWorkspaceBytes = 2 * 9 * 7 * 3 * 8 + 20 * 4;
    check(coarse.statistics.workspaceBytes == limits.maxWorkspaceBytes &&
        isSuccess(matcher.match(id, input, limits)), "Exact admitted payload.");
    --limits.maxWorkspaceBytes;
    expectError(matcher.match(id, input, limits), ErrorCode::ResourceExhausted, "One byte short");
    ++limits.maxWorkspaceBytes;
    --limits.maxPositions;
    expectError(matcher.match(id, input, limits), ErrorCode::ResourceExhausted, "One position short");
    limits.lowTextureVariance = std::numeric_limits<double>::quiet_NaN();
    expectError(matcher.match(id, input, limits), ErrorCode::InvalidArgument, "Invalid warning level");
    std::stop_source stop;
    stop.request_stop();
    expectError(matcher.match(id, input, {}, stop.get_token()), ErrorCode::Cancelled, "Cancellation");
}

void responseRange() {
    using acgv::vision::detail::normalizedScore;
    constexpr auto epsilon = std::numeric_limits<float>::epsilon();
    for (const auto method : methods) {
        const auto lower = method == MatchingMethod::CcoeffNormed ? -1.F : 0.F;
        check(!normalizedScore(std::numeric_limits<float>::quiet_NaN(), method) &&
            !normalizedScore(std::numeric_limits<float>::infinity(), method) &&
            !normalizedScore(-std::numeric_limits<float>::infinity(), method), "Nonfinite scores.");
        check(normalizedScore(lower - 8 * epsilon, method) == lower &&
            normalizedScore(1 + 8 * epsilon, method) == 1, "Clamp only inside declared range.");
        check(!normalizedScore(lower - 9 * epsilon, method) && !normalizedScore(1 + 9 * epsilon, method),
            "Larger overshoot is invalid.");
    }
}
} // namespace

int main() {
    try {
        scoreAndThreshold();
        invalidWindows();
        scalesAndTies();
        policyAndBudgets();
        responseRange();
        std::cout << "Matcher checks passed: " << testmedia::checks << ", double comparisons: "
                  << comparisons << ", max absolute error: " << maxError << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Matcher failure: " << e.what() << '\n';
        return 1;
    }
}
