#include "acgv/vision/sampling.hpp"
#include "../media/fixture.hpp"
#include "../profile/profile_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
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
using Snapshot = std::shared_ptr<const ProfileSnapshot>;

Snapshot frozen(const testprofile::AssetFixture& asset, bool coarse, bool multi = false, int maxWidth = 32) {
    auto doc = testprofile::profileDocument(asset);
    auto& t = doc["templates"][0];
    t["preprocess"] = "BGR";
    t["searchAnchor"] = {{"xAnchor", "LEFT"}, {"yAnchor", "TOP"}, {"offsetX", 5},
        {"offsetY", 7}, {"width", 51}, {"height", 33}, {"region", "SOURCE"}, {"units", "PIXELS"}};
    if (coarse) {
        doc["analysis"] = {{"mode", "COARSE_TO_FINE"}, {"coarseHz", 2}, {"refineMarginMs", 80},
            {"spatial", {{"coarse", {{"mode", "MAX_FIT"}, {"maxWidth", maxWidth}}},
                         {"refine", {{"mode", "NATIVE"}}}}}};
    }
    if (multi) {
        t["referenceFrame"]["displaySize"] = {{"width", 65}, {"height", 49}};
        t["scaleMode"] = "MULTI_SCALE";
        t["scales"] = Json::array({.5, 1, 1.01, 2, 20});
    }
    auto disabled = t;
    disabled["enabled"] = false;
    disabled["id"] = "disabled";
    doc["templates"].push_back(std::move(disabled));
    return take(freezeProfile(testprofile::parse(doc), asset.directory.path()), "Freeze parsed profile");
}

media::BgrFrame read(media::SequentialVideoReader& reader) {
    auto outcome = take(reader.readNext(), "Decode authored FFV1 frame");
    check(std::holds_alternative<media::BgrFrame>(outcome), "Expected a frame, not EOF.");
    return std::get<media::BgrFrame>(std::move(outcome));
}

void verifyIdentity(const AnalysisInput& input, const media::BgrFrame& frame) {
    const auto& a = frame.key;
    const auto& b = input.key();
    check(a.sourceId == b.sourceId && a.streamIndex == b.streamIndex &&
        a.timelineRevision == b.timelineRevision && a.displayIndex == b.displayIndex &&
        a.originalPts == b.originalPts && a.bestEffortPts == b.bestEffortPts &&
        a.timeBase == b.timeBase && a.timestampQuality == b.timestampQuality,
        "All eight original frame identity fields must be preserved.");
    const auto& g = input.plan().geometry;
    check(g.formatEpoch == frame.formatEpoch && g.sourceSize.width == frame.width &&
        g.sourceSize.height == frame.height, "Geometry belongs to the decoded format.");
}

void rect(PixelRect r, int x, int y, int w, int h) {
    check(r.x == x && r.y == y && r.width == w && r.height == h, "Incorrect mapped box.");
}

int pixel(const BgrRaster& image, int x, int y, int channel) {
    return image.data.get()[y * image.stride + x * 3 + channel];
}

// Independent integer overlap integral for these small rasters. Express both
// grids in common units so each output cell has area srcWidth * srcHeight.
// The acceptance interval is exactly half a byte (either rounding on ties).
template<class ReadByte>
void verifyArea(const BgrRaster& target, int srcWidth, int srcHeight, ReadByte source) {
    const auto [width, height] = target.size;
    check(target.data && target.stride >= width * 3 && width > 0 && height > 0,
        "Valid BGR output layout.");
    const auto area = srcWidth * srcHeight;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int l = x * srcWidth, r = l + srcWidth;
            const int t = y * srcHeight, b = t + srcHeight;
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int j = t / height; j * height < b; ++j) {
                    const int dy = std::min(b, (j + 1) * height) - std::max(t, j * height);
                    for (int i = l / width; i * width < r; ++i) {
                        const int dx = std::min(r, (i + 1) * width) - std::max(l, i * width);
                        sum += dx * dy * source(i, j, c);
                    }
                }
                check(2 * std::abs(pixel(target, x, y, c) * area - sum) <= area,
                    "BGR sample differs from independently weighted source pixels.");
            }
        }
    }
}

void decodedFrames(const testprofile::AssetFixture& asset, const Snapshot& dense, const Snapshot& twoPhase) {
    testmedia::FixtureSpec spec;
    spec.ptsMs = {2000, 2041, 2176};
    spec.sampleAspectRatioNum = 4;
    spec.sampleAspectRatioDen = 3;
    const auto fixture = testmedia::writeFixture(asset.directory.path() / "vfr.mkv", spec);
    auto reader = take(media::SequentialVideoReader::open(testmedia::sourceFor(fixture.path)), "Open VFR");
    for (std::size_t n = 0; n < spec.ptsMs.size(); ++n) {
        const auto frame = read(*reader);
        check(frame.key.originalPts == fixture.expectedPts[n] && frame.key.displayIndex == n &&
            frame.sampleAspectRatio == Rational{4, 3}, "VFR truth and SAR survived mux/decode.");
        const auto native = take(prepareAnalysisInput(frame, dense, 0, Phase::Dense), "Native dense");
        const auto reduced = take(prepareAnalysisInput(frame, twoPhase, 0, Phase::Coarse), "Coarse");
        const auto refined = take(prepareAnalysisInput(frame, twoPhase, 0, Phase::Refine), "Refine");
        for (const auto* input : {&native, &reduced, &refined}) {
            verifyIdentity(*input, frame);
            check(input->definition().templateId.value() == "start-01", "Snapshot template selection.");
            rect(input->plan().geometry.sourceSearchRect, 5, 7, 51, 33);
        }
        check(reduced.snapshot().contentHash() == twoPhase->contentHash(), "Preserve profile identity.");
        check(native.raster().data.get() == frame.pixels->data() &&
            refined.raster().data.get() == frame.pixels->data() &&
            native.raster().interpolation == Interpolation::Native, "Native rasters share immutable data.");
        const auto& coarse = reduced.raster();
        check(coarse.size.width == 32 && coarse.size.height == 24 &&
            coarse.interpolation == Interpolation::Area, "Odd frame uses the configured full grid.");
        const auto truth = [n](int x, int y, int c) { return testmedia::expectedBgrByte(n, x, y, c); };
        verifyArea(native.raster(), 65, 49, truth);
        verifyArea(coarse, 65, 49, truth);
        rect(reduced.plan().geometry.analysisSearchRect, 2, 3, 26, 17);
        const auto first = take(reduced.mapCandidate(0, 0, 0), "First local match");
        rect(first.analysis, 2, 3, 2, 1);
        rect(first.source, 4, 6, 5, 3);
        const auto last = take(reduced.mapCandidate(0, 24, 16), "Last local match");
        rect(last.analysis, 26, 19, 2, 1);
        rect(last.source, 52, 38, 5, 3);
        expectError(reduced.mapCandidate(0, 25, 16), ErrorCode::InvalidArgument, "One past right edge");
        expectError(reduced.mapCandidate(0, 24, 17), ErrorCode::InvalidArgument, "One past bottom");
        expectError(reduced.mapCandidate(0, -1, 0), ErrorCode::InvalidArgument, "Negative local x");
        expectError(reduced.mapCandidate(0, 0, std::numeric_limits<int>::max()),
            ErrorCode::InvalidArgument, "Offset overflow guard");
        const auto pattern = take(reduced.sampleTemplate(0), "Reduced template");
        check(pattern.size.width == 2 && pattern.size.height == 1 &&
            pattern.interpolation == Interpolation::Area, "Sample template at planned dimensions.");
        verifyArea(pattern, 4, 3, [&](int x, int y, int c) {
            return asset.expectedBgr.at(static_cast<std::size_t>((y * 4 + x) * 3 + c));
        });
        const auto original = take(refined.sampleTemplate(0), "Native template");
        check(original.data.get() == twoPhase->assets()[0]->bgrPixels().data() &&
            std::equal(asset.expectedBgr.begin(), asset.expectedBgr.end(), original.data.get()),
            "Resizing leaves the asset unchanged.");
    }
    check(std::holds_alternative<media::EndOfStream>(take(reader->readNext(), "Finish FFV1")),
        "Read exactly the authored frames.");
}

void largeFrames(const testprofile::AssetFixture& asset) {
    for (const auto size : {PixelSize{3840, 2160}, PixelSize{1001, 777}}) {
        const bool uhd = size.width == 3840;
        testmedia::FixtureSpec spec;
        spec.width = size.width;
        spec.height = size.height;
        spec.ptsMs = {3321};
        const auto fixture = testmedia::writeFixture(asset.directory.path() / (uhd ? "uhd.mkv" : "odd.mkv"),
            spec, {4096, 1});
        auto reader = take(media::SequentialVideoReader::open(testmedia::sourceFor(fixture.path)), "Open large input");
        const auto frame = read(*reader);
        check(frame.key.originalPts == fixture.expectedPts[0] && frame.width == size.width &&
            frame.height == size.height, "No padding or implicit crop on decode.");
        const auto profile = frozen(asset, true, false, uhd ? 1280 : 500);
        const auto coarse = take(prepareAnalysisInput(frame, profile, 0, Phase::Coarse), "Large coarse");
        const auto native = take(prepareAnalysisInput(frame, profile, 0, Phase::Refine), "Large native");
        verifyIdentity(coarse, frame);
        verifyIdentity(native, frame);
        const auto& raster = coarse.raster();
        check(raster.size.width == (uhd ? 1280 : 500) && raster.size.height == (uhd ? 720 : 388),
            "Use configured dimensions on actual large frames.");
        check(pixel(native.raster(), size.width - 1, size.height - 1, 2) ==
            testmedia::expectedBgrByte(0, size.width - 1, size.height - 1, 2), "Last decoded source pixel.");
        if (uhd) {
            // Every 3x3 cell, including discontinuities in the authored colour ramp.
            bool correct = true;
            for (int y = 0; y < 720; ++y) {
                for (int x = 0; x < 1280; ++x) {
                    for (int c = 0; c < 3; ++c) {
                        int sum = 0;
                        for (int j = 0; j < 3; ++j)
                            for (int i = 0; i < 3; ++i)
                                sum += testmedia::expectedBgrByte(0, 3 * x + i, 3 * y + j, c);
                        correct = correct && pixel(raster, x, y, c) == (sum + 4) / 9;
                    }
                }
            }
            check(correct, "4K to 720p agrees with integer 3x3 block averages.");
            rect(take(coarse.mapCandidate(0, 0, 0), "UHD local origin").source, 3, 6, 3, 3);
        } else {
            // 63388822/777777 = 81.4999955... . Float weights can flip the
            // nearest byte to 82. The exact integral must yield 81.
            check(pixel(raster, 89, 74, 2) == 81, "Odd-size near-half area rounding.");
            // Integer area integrals remain below signed int limits for 1001x777.
            verifyArea(raster, 1001, 777, [](int x, int y, int c) {
                return testmedia::expectedBgrByte(0, x, y, c);
            });
        }
    }
}

media::BgrFrame paddedFrame(const testprofile::AssetFixture& asset) {
    const auto file = testmedia::writeFixture(asset.directory.path() / "padding.mkv");
    auto reader = take(media::SequentialVideoReader::open(testmedia::sourceFor(file.path)), "Open padded input");
    auto frame = read(*reader);
    constexpr int stride = 208;
    auto buffer = std::make_shared<std::vector<std::uint8_t>>(stride * 49, 255);
    for (int y = 0; y < 49; ++y)
        std::copy_n(frame.pixels->data() + y * frame.stride, 65 * 3, buffer->data() + y * stride);
    frame.pixels = std::move(buffer);
    frame.stride = stride;
    return frame;
}

void validation(media::BgrFrame frame, const Snapshot& dense, const Snapshot& twoPhase) {
    const auto sample = take(prepareAnalysisInput(frame, twoPhase, 0, Phase::Coarse), "Padded input");
    verifyArea(sample.raster(), 65, 49,
        [](int x, int y, int c) { return testmedia::expectedBgrByte(0, x, y, c); });
    expectError(prepareAnalysisInput(frame, {}, 0, Phase::Dense), ErrorCode::InvalidArgument, "Null profile");
    expectError(prepareAnalysisInput(frame, dense, 3, Phase::Dense), ErrorCode::InvalidArgument, "Missing template");
    expectError(prepareAnalysisInput(frame, dense, 2, Phase::Dense), ErrorCode::InvalidArgument, "Disabled");
    expectError(prepareAnalysisInput(frame, dense, 0, Phase::Refine), ErrorCode::InvalidArgument, "Wrong mode");
    expectError(sample.sampleTemplate(1), ErrorCode::InvalidArgument, "Invalid candidate");
    expectError(sample.mapCandidate(1, 0, 0), ErrorCode::InvalidArgument, "Invalid mapped candidate");
    std::stop_source stop;
    stop.request_stop();
    expectError(prepareAnalysisInput(frame, dense, 0, Phase::Dense, {}, stop.get_token()),
        ErrorCode::Cancelled, "Cancelled frame");
    expectError(sample.sampleTemplate(0, stop.get_token()), ErrorCode::Cancelled, "Cancelled template");
    SamplingLimits limits;
    limits.maxRasterBytes = 208 * 49 + 4 * 3 * 3;
    const auto load = [&] { return prepareAnalysisInput(frame, dense, 0, Phase::Dense, limits); };
    check(isSuccess(load()), "Exact native padded budget.");
    --limits.maxRasterBytes;
    expectError(load(), ErrorCode::ResourceExhausted, "One byte short with padding");
    limits = {};
    frame.key.originalPts.reset();
    expectError(load(), ErrorCode::InvalidArgument, "Missing original PTS");
    frame.key.bestEffortPts.reset();
    frame.key.timestampQuality = TimestampQuality::Unavailable;
    frame.key.displayIndex.reset();
    verifyIdentity(take(load(), "No PTS or index"), frame);
    frame.key.timestampQuality = TimestampQuality::Unreliable;
    frame.key.originalPts = -9'007'199'254'740'993LL;
    frame.key.displayIndex = 9'007'199'254'740'995ULL;
    frame.key.timelineRevision.value = std::numeric_limits<std::uint64_t>::max();
    frame.formatEpoch = 19;
    frame.width = 63;
    frame.height = 47;
    const auto changed = take(prepareAnalysisInput(frame, twoPhase, 0, Phase::Coarse), "Format change");
    verifyIdentity(changed, frame);
    check(changed.raster().size.height == 23, "Recompute geometry on a new format epoch.");
    frame.width = std::numeric_limits<int>::max();
    expectError(load(), ErrorCode::InvalidArgument, "Unrepresentable BGR stride");
    frame.width = 65;
    frame.stride = 194;
    expectError(load(), ErrorCode::InvalidArgument, "Short stride");
    frame.stride = 208;
    frame.height = 50;
    expectError(load(), ErrorCode::InvalidArgument, "Short buffer");
    frame.pixels.reset();
    expectError(load(), ErrorCode::InvalidArgument, "Null buffer");
}

void candidates(const testprofile::AssetFixture& asset, media::BgrFrame frame) {
    auto multi = frozen(asset, false, true);
    SamplingLimits limits;
    limits.maxRasterBytes = 208 * 49 + 8 * 6 * 3 - 1;
    expectError(prepareAnalysisInput(frame, multi, 0, Phase::Dense, limits),
        ErrorCode::ResourceExhausted, "Admit all scales or fail before sampling");
    ++limits.maxRasterBytes;
    const auto input = take(prepareAnalysisInput(frame, multi, 0, Phase::Dense, limits), "All sizes");
    multi.reset();
    frame.pixels.reset();
    check(pixel(input.raster(), 64, 48, 2) == testmedia::expectedBgrByte(0, 64, 48, 2),
        "Native view survives frame release.");
    check(input.plan().candidates.size() == 3 && input.plan().rejected.size() == 2 &&
        input.plan().candidates[2].scaleIndex == 3, "Candidate order survives rejected entries.");
    const auto small = take(input.sampleTemplate(0), "Shrink");
    const auto large = take(input.sampleTemplate(2), "Grow");
    check(small.interpolation == Interpolation::Area && large.interpolation == Interpolation::Linear &&
        large.size.width == 8 && large.size.height == 6, "Select direct interpolation from asset.");
    check(pixel(large, 0, 0, 0) == 17 && pixel(large, 7, 5, 2) == 108,
        "Linear border replication preserves original corners.");
    rect(take(input.mapCandidate(2, 43, 27), "Native bottom right").source, 48, 34, 8, 6);
}

} // namespace

int main() {
    try {
        const testprofile::AssetFixture asset;
        const auto dense = frozen(asset, false);
        const auto twoPhase = frozen(asset, true);
        decodedFrames(asset, dense, twoPhase);
        largeFrames(asset);
        auto frame = paddedFrame(asset);
        validation(frame, dense, twoPhase);
        candidates(asset, std::move(frame));
        std::cout << "Sampling checks passed: " << testmedia::checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Sampling failure: " << e.what() << '\n';
        return 1;
    }
}
