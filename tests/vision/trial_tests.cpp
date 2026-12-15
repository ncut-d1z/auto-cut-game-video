#include "acgv/vision/frame_matcher.hpp"
#include "../media/fixture.hpp"
#include "../profile/profile_fixture.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <span>
#include <stop_token>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace acgv;
using namespace acgv::profile;
using namespace acgv::vision;
using testmedia::check;
using testmedia::expectError;
using testmedia::take;
using testprofile::AssetFixture;
using Frames = std::vector<media::BgrFrame>;

Frames video(const AssetFixture& asset) {
    testmedia::FixtureSpec spec;
    spec.ptsMs = {2000, 2041, 2176};
    const auto source = testmedia::writeFixture(asset.directory.path() / "trial.mkv", spec);
    auto reader = take(media::SequentialVideoReader::open(testmedia::sourceFor(source.path)), "Open FFV1");
    Frames frames;
    for (std::size_t n = 0; n < source.expectedPts.size(); ++n) {
        auto result = take(reader->readNext(), "Decode FFV1");
        auto& frame = std::get<media::BgrFrame>(result);
        check(frame.key.originalPts == source.expectedPts[n] && frame.key.displayIndex == n,
            "VFR truth must match decoded frame identity.");
        frames.push_back(std::move(frame));
    }
    return frames;
}

void authorPng(AssetFixture& asset, bool constant = false) {
    // Independent authoring truth for a 4x3 crop from the first FFV1 frame.
    cv::Mat pixels(asset.height, asset.width, CV_8UC3);
    for (int y = 0; y < asset.height; ++y)
        for (int x = 0; x < asset.width; ++x)
            for (int c = 0; c < 3; ++c)
                pixels.at<cv::Vec3b>(y, x)[c] = constant ? std::uint8_t{70}
                    : testmedia::expectedBgrByte(0, 8 + x, 10 + y, c);
    check(cv::imencode(".png", pixels, asset.encoded), "Encode trial PNG.");
    asset.hash = testprofile::encodedSha256(asset.encoded);
    testprofile::writeBytes(asset.path(), asset.encoded);
}

SearchAnchor region(double x, double y, double w = 4, double h = 3) {
    return {XAnchor::Left, YAnchor::Top, x, y, w, h, AnchorUnits::Pixels, AnchorRegion::Source};
}

GameProfile multiProfile(const AssetFixture& asset) {
    auto game = testprofile::parse(testprofile::profileDocument(asset));
    auto start = game.templates.at(0);
    start.preprocess = Preprocess::Bgr;
    start.method = MatchingMethod::SqdiffNormed;
    start.threshold = .0001;
    start.searchAnchor = region(8, 10);
    auto end = game.templates.at(1);
    end.searchAnchor = start.searchAnchor;
    end.threshold = .99;
    auto disabled = start;
    disabled.templateId = take(TemplateId::parse("disabled"), "Disabled id");
    disabled.enabled = false;
    disabled.searchAnchor = region(300, 200);
    auto otherStart = start;
    otherStart.templateId = take(TemplateId::parse("start-02"), "Start id");
    otherStart.threshold = 1;
    auto otherEnd = start;
    otherEnd.templateId = take(TemplateId::parse("end-02"), "End id");
    otherEnd.eventType = EventType::End;
    otherEnd.searchAnchor = region(44, 20);
    game.templates = {start, disabled, end, otherStart, otherEnd};
    return game;
}

const FrameDetection& detection(const FrameMatches& report, std::size_t index) {
    const auto& item = report.outcomes.at(index);
    const auto& d = std::get<FrameDetection>(item.result);
    const auto& t = report.snapshot->profile().templates.at(item.templateIndex);
    check(t.enabled && d.templateId == t.templateId && d.eventType == t.eventType &&
        d.method == t.method && d.preprocess == t.preprocess && d.purpose == report.snapshot->purpose() &&
        d.analysisId == report.analysisId && d.profileHash == report.snapshot->contentHash(),
        "Detection retains the effective template, snapshot and run.");
    check(sameTimeline(d.key, report.key) && d.key.displayIndex == report.key.displayIndex &&
        d.key.originalPts == report.key.originalPts && d.key.bestEffortPts == report.key.bestEffortPts &&
        d.key.timeBase == report.key.timeBase && d.key.timestampQuality == report.key.timestampQuality &&
        d.geometry.formatEpoch == report.formatEpoch && d.geometry.phase == report.phase,
        "Detection belongs to the reported frame and phase.");
    return d;
}

void positiveAndNegative(const AssetFixture& asset, const Frames& frames) {
    auto game = multiProfile(asset);
    const auto& root = asset.directory.path();
    const auto before = take(serializeGameProfile(game), "Before trial");
    const auto original = take(freezeProfile(game, root), "Freeze automatic");
    const auto draft = take(freezeTrialProfile(game, root), "Freeze draft");
    const auto officialId = take(AnalysisId::parse("official"), "Automatic ID");
    const auto trialId = take(AnalysisId::parse("preview"), "Trial ID");
    check(original->contentHash() == draft->contentHash() &&
        original->purpose() == SnapshotPurpose::Automatic && draft->purpose() == SnapshotPurpose::Trial,
        "Same canonical content does not imply the same purpose.");
    const auto retained = take(matchFrame(officialId, frames[1], original, Phase::Dense), "Retain prior match");
    const auto previousScore = detection(retained, 0).best.value().score;
    const auto pixels = *frames[0].pixels;
    TrialLimits limits;
    limits.maxFrames = 3;
    limits.maxOutcomes = 12;
    const auto reports = take(matchTrial(trialId, frames, draft, Phase::Dense, limits), "Exact trial budget");
    check(reports.size() == frames.size(), "Return the entire interval.");
    constexpr std::array<std::size_t, 4> expected{0, 2, 3, 4};
    for (std::size_t n = 0; n < frames.size(); ++n) {
        const auto& preview = reports[n];
        const auto automatic = take(matchFrame(officialId, frames[n], original, Phase::Dense), "Match automatic");
        check(preview.snapshot == draft && preview.analysisId == trialId &&
            preview.key.originalPts == frames[n].key.originalPts && preview.key.displayIndex == n &&
            preview.outcomes.size() == expected.size() && automatic.outcomes.size() == expected.size(),
            "Trial interval uses the input order, identities and exact enabled count.");
        for (std::size_t i = 0; i < expected.size(); ++i) {
            check(preview.outcomes[i].templateIndex == expected[i] &&
                automatic.outcomes[i].templateIndex == expected[i], "Preserve profile order across a disabled gap.");
            const auto& p = detection(preview, i);
            const auto& a = detection(automatic, i);
            const auto& pattern = game.templates[expected[i]];
            const auto& box = p.best.value().box.source;
            check(p.status == a.status && p.best->score == a.best.value().score &&
                p.effectiveThreshold == pattern.threshold && p.direction == a.direction &&
                p.statistics.positions == 1 && p.statistics.valid == 1 &&
                box.x == pattern.searchAnchor->offsetX && box.y == pattern.searchAnchor->offsetY &&
                box.x == a.best->box.source.x && box.y == a.best->box.source.y &&
                box.width == 4 && box.height == 3, "Automatic and trial scores and boxes must agree.");
        }
        check(preview.outcomes[0].status() == (n == 0 ? DetectionStatus::Hit : DetectionStatus::Miss) &&
            preview.outcomes[2].status() == DetectionStatus::Hit &&
            preview.outcomes[3].status() == DetectionStatus::Miss,
            "Strict and permissive starts and the other END retain independent decisions.");
    }
    check(reports[0].outcomes[1].status() == DetectionStatus::Hit &&
        detection(reports[0], 1).direction == ScoreDirection::HigherIsBetter &&
        detection(reports[0], 0).direction == ScoreDirection::LowerIsBetter,
        "Conflicting START and END hits survive with both score directions.");
    check(take(serializeGameProfile(game), "After trial") == before && *frames[0].pixels == pixels &&
        testmedia::fileBytes(asset.path()) == asset.encoded, "Trial leaves draft, source and PNG unchanged.");

    game.templates[0].threshold = 1;
    game.templates.erase(game.templates.begin() + 1, game.templates.end());
    expectError(freezeProfile(game, root), ErrorCode::InvalidConfig, "Draft lacks END");
    const auto edited = take(freezeTrialProfile(game, root), "Try only START");
    game.templates[0].threshold = 0;
    const auto one = take(matchTrial(trialId, std::span{frames}.subspan(1, 1), edited, Phase::Dense), "Current frame");
    check(one.size() == 1 && one[0].outcomes.size() == 1 && one[0].outcomes[0].status() == DetectionStatus::Hit &&
        detection(one[0], 0).best.value().score == previousScore && edited->contentHash() != original->contentHash() &&
        edited->profile().revision == original->profile().revision && retained.outcomes[0].status() == DetectionStatus::Miss &&
        detection(retained, 0).best.value().score == previousScore && original->profile().templates[0].threshold == .0001,
        "A changed trial threshold affects only the preview and saves no revision.");
}

void errorsAndWarnings(const AssetFixture& asset, const Frames& frames) {
    auto game = multiProfile(asset);
    game.templates[2].searchAnchor = region(8, 10, 3, 3);
    game.templates[3].searchAnchor = region(8, 10, 5, 3);
    game.templates[4].searchAnchor = region(-1, 0, 5, 3);
    const auto id = take(AnalysisId::parse("diagnostics"), "Diagnostic ID");
    const auto draft = take(freezeTrialProfile(game, asset.directory.path()), "Try incompatible geometry");
    TrialLimits limits;
    limits.perTemplate.matching.maxPositions = 1;
    const auto reports = take(matchTrial(id, frames, draft, Phase::Dense, limits), "Individual failures");
    const auto& report = reports.at(0);
    check(report.outcomes.size() == 4 && report.outcomes[0].status() == DetectionStatus::Hit &&
        report.outcomes[1].status() == DetectionStatus::Failed && report.outcomes[1].templateIndex == 2 &&
        report.outcomes[2].status() == DetectionStatus::Failed && report.outcomes[2].templateIndex == 3,
        "An incompatible ROI and a budget failure retain their template identities.");
    expectError(report.outcomes[1].result, ErrorCode::Unsupported, "Pattern wider than ROI");
    expectError(report.outcomes[2].result, ErrorCode::ResourceExhausted, "Independent response budget");
    const auto& clipped = detection(report, 3);
    check(clipped.geometry.searchClipped && clipped.geometry.sourceSearchRect.x == 0 &&
        clipped.geometry.sourceSearchRect.width == 4 && clipped.best.has_value(),
        "A clipped search retains its geometry and score after two other failures.");

    AssetFixture constant;
    authorPng(constant, true);
    auto flat = testprofile::parse(testprofile::profileDocument(constant));
    flat.templates[1].method = MatchingMethod::CcorrNormed;
    const auto warning = take(freezeTrialProfile(flat, constant.directory.path()), "Constant image draft");
    const auto preview = take(matchTrial(id, std::span{frames}.first(1), warning, Phase::Dense), "Texture warnings");
    const auto& invalid = detection(preview[0], 0);
    const auto& valid = detection(preview[0], 1);
    check(invalid.status == DetectionStatus::InvalidCandidate && !invalid.best && !invalid.diagnostic.empty() &&
        invalid.statistics.lowTextureScales.size() == 1 && invalid.statistics.degenerateTemplate > 0 &&
        valid.statistics.lowTextureScales.size() == 1 && valid.best && valid.statistics.valid > 0,
        "A warning cannot manufacture a CCOEFF hit or remove valid nonzero CCORR energy.");
}

void boundaries(const AssetFixture& asset, const Frames& frames) {
    const auto game = multiProfile(asset);
    const auto automatic = take(freezeProfile(game, asset.directory.path()), "Automatic for negatives");
    const auto draft = take(freezeTrialProfile(game, asset.directory.path()), "Draft for negatives");
    const auto id = take(AnalysisId::parse("boundary"), "Boundary ID");
    constexpr auto dense = Phase::Dense;
    constexpr auto invalid = ErrorCode::InvalidArgument;
    expectError(matchFrame(id, frames[0], draft, dense), invalid, "Trial used as official evidence");
    expectError(matchFrame(id, frames[0], {}, dense), invalid, "No automatic snapshot");
    expectError(matchTrial(id, frames, automatic, dense), invalid, "Automatic used as draft");
    expectError(matchTrial(id, frames, {}, dense), invalid, "No draft snapshot");
    expectError(matchTrial(id, {}, draft, dense), invalid, "No frames");
    expectError(matchTrial(id, frames, draft, Phase::Coarse), invalid, "Conflicting phase");
    expectError(matchTrial(id, frames, draft, static_cast<Phase>(87)), invalid, "Unknown phase");
    TrialLimits limits;
    limits.maxOutcomes = 11;
    expectError(matchTrial(id, frames, draft, dense, limits), ErrorCode::ResourceExhausted, "Short outcome budget");
    limits.maxOutcomes = 12;
    limits.maxFrames = 2;
    expectError(matchTrial(id, frames, draft, dense, limits), ErrorCode::ResourceExhausted, "Short frame budget");
    auto changed = frames;
    ++changed.back().key.timelineRevision.value;
    expectError(matchTrial(id, changed, draft, dense), invalid, "Mixed revisions");
    changed.back() = frames.back();
    ++changed.back().key.streamIndex;
    expectError(matchTrial(id, changed, draft, dense), invalid, "Mixed streams");
    changed.back() = frames.back();
    changed.back().key.sourceId = take(SourceId::parse("elsewhere"), "Other source");
    expectError(matchTrial(id, changed, draft, dense), invalid, "Mixed sources");
    changed.back() = frames.back();
    changed.back().key.originalPts.reset();
    expectError(matchTrial(id, changed, draft, dense), invalid, "Corrupt frame key");
    changed.back() = frames.back();
    changed.back().pixels.reset();
    expectError(matchTrial(id, changed, draft, dense), invalid, "No partial interval on invalid frame");
    changed.back() = frames.back();
    ++changed.back().formatEpoch;
    changed.back().key.originalPts.reset();
    changed.back().key.bestEffortPts.reset();
    changed.back().key.timestampQuality = TimestampQuality::Unavailable;
    const auto reports = take(matchTrial(id, changed, draft, dense), "Untimed frame");
    check(reports.back().formatEpoch == changed.back().formatEpoch &&
        !detection(reports.back(), 0).key.originalPts && !reports.back().key.bestEffortPts,
        "Report the actual format epoch without inventing timestamps.");
    std::stop_source stop;
    stop.request_stop();
    expectError(matchFrame(id, frames[0], automatic, dense, {}, stop.get_token()), ErrorCode::Cancelled,
        "Cancel automatic frame");
    expectError(matchTrial(id, frames, draft, dense, {}, stop.get_token()), ErrorCode::Cancelled,
        "Cancel trial");
}

} // namespace

int main() {
    try {
        AssetFixture asset;
        const auto frames = video(asset);
        authorPng(asset);
        positiveAndNegative(asset, frames);
        errorsAndWarnings(asset, frames);
        boundaries(asset, frames);
        std::cout << "Trial checks passed: " << testmedia::checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Trial failure: " << e.what() << '\n';
        return 1;
    }
}
