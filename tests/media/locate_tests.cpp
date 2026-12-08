#include "acgv/media/frame_locator.hpp"
#include "acgv/media/indexed_reader.hpp"
#include "adversarial_timeline_fixture.hpp"
#include "fixture.hpp"
#include "test_support.hpp"
#include "timeline_fixture.hpp"

#include <array>
#include <fstream>
#include <memory>
#include <stop_token>
#include <utility>

namespace {
using namespace acgv;
using namespace acgv::testmedia;

struct Scanned {
    std::unique_ptr<media::IndexedVideoReader> reader;
    std::vector<media::BgrFrame> frames;
};

Scanned scan(const std::filesystem::path& path) {
    Scanned result{take(media::IndexedVideoReader::open(sourceFor(path)), "open indexed source"), {}};
    for (;;) {
        auto next = take(result.reader->readNext(), "read indexed source");
        if (const auto* end = std::get_if<media::EndOfStream>(&next)) {
            check(end->decodedFrames == result.frames.size(), "EOF count differs from accepted frames.");
            break;
        }
        result.frames.push_back(std::get<media::BgrFrame>(std::move(next)));
    }
    check(result.reader->index().completion() == media::IndexCompletion::Complete, "Scan did not complete.");
    return result;
}

Fixture writeGops(const std::filesystem::path& path, FixtureCodec codec, bool vfr = false) {
    FixtureSpec specification;
    specification.codec = codec;
    specification.width = 64;
    specification.height = 48;
    specification.gopSize = codec == FixtureCodec::Mpeg4Yuv ? 6 : 4;
    specification.ptsMs.clear();
    std::int64_t next = 1000;
    for (std::size_t i = 0; i < 16; ++i) {
        specification.ptsMs.push_back(next);
        next += vfr ? std::array<std::int64_t, 4>{41, 65, 27, 83}[i % 4] : 40;
    }
    return writeFixture(path, specification);
}

void checkAuthored(const media::BgrFrame& frame, const Fixture& truth, std::size_t index) {
    check(frame.key.displayIndex == index && frame.key.originalPts == truth.expectedPts[index],
          "Frame key differs from independently authored display order/PTS.");
    check(frame.width == truth.specification.width && frame.height == truth.specification.height,
          "Frame dimensions differ from authoring truth.");
    bool pixelsMatch = true;
    for (std::int32_t y = 0; y < frame.height; ++y) {
        for (std::int32_t x = 0; x < frame.width; ++x) {
            for (std::int32_t channel = 0; channel < 3; ++channel) {
                const auto offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.stride)
                    + static_cast<std::size_t>(x) * 3U + static_cast<std::size_t>(channel);
                if (truth.specification.codec == FixtureCodec::Ffv1Bgr) {
                    pixelsMatch = pixelsMatch && (*frame.pixels)[offset] == expectedBgrByte(index, x, y, channel);
                } else {
                    // Same independently declared limited-range YUV->BGR
                    // tolerance as the original real MPEG4 decoder fixtures.
                    const int expected = (static_cast<int>(expectedMpegLuma(index)) - 16) * 255 / 219;
                    const int actual = (*frame.pixels)[offset];
                    pixelsMatch = pixelsMatch && actual >= expected - 3 && actual <= expected + 3;
                }
            }
        }
    }
    check(pixelsMatch, "Decoded pixels differ from the independently authored image.");
}

void sameFrame(const media::BgrFrame& actual, const media::BgrFrame& expected) {
    check(sameTimeline(actual.key, expected.key) && actual.key.displayIndex == expected.key.displayIndex
          && actual.key.originalPts == expected.key.originalPts && actual.key.bestEffortPts == expected.key.bestEffortPts
          && actual.key.timeBase == expected.key.timeBase && actual.key.timestampQuality == expected.key.timestampQuality,
          "Located frame did not retain the full globally verified key.");
    check(actual.formatEpoch == expected.formatEpoch && actual.width == expected.width && actual.height == expected.height
          && actual.stride == expected.stride && actual.sampleAspectRatio == expected.sampleAspectRatio,
          "Located frame changed verified output geometry/epoch.");
    check(actual.pixels && expected.pixels && *actual.pixels == *expected.pixels,
          "Local decode produced different pixels from the complete sequential baseline.");
}

void multipleGops(bool vfr) {
    TestDirectory directory;
    const auto truth = writeGops(directory.path() / "local FFV1.mkv", FixtureCodec::Ffv1Bgr, vfr);
    const auto originalBytes = fileBytes(truth.path);
    auto scanned = scan(truth.path);
    check(scanned.frames.size() == truth.expectedPts.size(), "FFV1 scan lost an authored frame.");
    check(scanned.reader->index().canReplayLocally(), "Complete reliable FFV1 index was ineligible for local replay.");
    for (std::size_t i = 0; i < scanned.frames.size(); ++i) checkAuthored(scanned.frames[i], truth, i);
    std::size_t accelerated = 0;
    for (const auto index : std::array<std::size_t, 7>{10, 4, 15, 8, 0, 7, 10}) {
        const auto result = take(scanned.reader->locateFrame(scanned.frames[index].key), "locate multi-GOP FFV1 frame");
        sameFrame(result.frame, scanned.frames[index]);
        checkAuthored(result.frame, truth, index);
        if (index >= 4) {
            check(result.method == media::FrameLocationMethod::RandomAccess, "Real FFV1 local seek silently fell back.");
            check(result.fallback == media::ReplayFallback::None && result.attemptedAnchor && *result.attemptedAnchor > 0,
                  "Successful local location did not report its actual candidate.");
            check(result.decodedFrames < index + 1, "Local seek did not reduce decoded frames on the controlled fixture.");
            ++accelerated;
        } else {
            check(result.method == media::FrameLocationMethod::FromStart, "First GOP should use its original baseline.");
        }
    }
    const auto requested = Timestamp{truth.specification.ptsMs[9] + 1, Rational{1, 1000}};
    const auto target = take(media::frameAtOrAfter(scanned.reader->index(), requested), "map VFR raw time to ceil frame");
    check(target.displayIndex == 10, "Time-to-frame lookup guessed an FPS-based index.");
    sameFrame(take(scanned.reader->locateFrame(target), "locate time-resolved frame").frame, scanned.frames[10]);
    expectError(media::frameAtOrAfter(scanned.reader->index(), Timestamp{truth.specification.ptsMs.back() + 1, {1, 1000}}),
                ErrorCode::TimestampUnreliable, "resolve unknown final interval");
    const auto eof = take(scanned.reader->readNext(), "read EOF after independent locations");
    check(std::get<media::EndOfStream>(eof).decodedFrames == scanned.frames.size(), "Local seek changed the completed scan.");
    check(fileBytes(truth.path) == originalBytes, "Location modified its source file.");
    std::cout << "Local FFV1 " << (vfr ? "VFR" : "CFR") << ": " << accelerated << " verified nonzero-anchor locations.\n";
}

void bFrames() {
    TestDirectory directory;
    const auto truth = writeGops(directory.path() / "B frames.mp4", FixtureCodec::Mpeg4Yuv);
    check(truth.observedPacketReordering, "B-frame fixture had no packet reordering.");
    auto scanned = scan(truth.path);
    check(scanned.frames.size() == truth.expectedPts.size(), "Delayed B frames were lost at EOF.");
    for (std::size_t i = 0; i < scanned.frames.size(); ++i) checkAuthored(scanned.frames[i], truth, i);
    std::size_t local = 0;
    for (const auto index : std::array<std::size_t, 6>{15, 7, 12, 2, 14, 15}) {
        const auto result = take(scanned.reader->locateFrame(scanned.frames[index].key), "locate reordered MPEG4 frame");
        sameFrame(result.frame, scanned.frames[index]);
        checkAuthored(result.frame, truth, index);
        if (result.method == media::FrameLocationMethod::RandomAccess) ++local;
        else check(result.fallback != media::ReplayFallback::None, "Fallback omitted its reason.");
    }
    std::cout << "MPEG4 B-frame locations: " << local << " random access, " << 6 - local << " verified from-start.\n";
}

void attemptBudgets() {
    TestDirectory directory;
    const auto truth = writeGops(directory.path() / "budget.mkv", FixtureCodec::Ffv1Bgr);
    auto scanned = scan(truth.path);
    const auto target = scanned.frames[11].key;
    const auto zero = take(scanned.reader->locateFrame(target, {true, 0}), "zero tentative decode budget");
    check(zero.method == media::FrameLocationMethod::FromStart && zero.fallback == media::ReplayFallback::AttemptBudget
          && zero.decodedFrames == 12 && !zero.attemptedAnchor, "Zero attempt budget was not an explicit fallback.");
    const auto one = take(scanned.reader->locateFrame(target, {true, 1}), "one-frame tentative decode budget");
    check(one.method == media::FrameLocationMethod::FromStart && one.fallback == media::ReplayFallback::AttemptBudget
          && one.decodedFrames == 13 && one.attemptedAnchor, "Discarded local work was omitted or fallback used polluted state.");
    sameFrame(one.frame, scanned.frames[11]);
    const auto disabled = take(scanned.reader->locateFrame(target, {false, 1}), "explicit baseline path");
    check(disabled.fallback == media::ReplayFallback::Disabled && disabled.decodedFrames == 12,
          "Explicit from-start path attempted random access.");
    sameFrame(disabled.frame, scanned.frames[11]);
    sameFrame(take(scanned.reader->replayFrame(target), "legacy exact replay"), scanned.frames[11]);
}

void incompleteAndCancelled() {
    TestDirectory directory;
    const auto truth = writeGops(directory.path() / "building.mkv", FixtureCodec::Ffv1Bgr);
    auto reader = take(media::IndexedVideoReader::open(sourceFor(truth.path)), "open building index");
    media::BgrFrame target = std::get<media::BgrFrame>(take(reader->readNext(), "first indexed frame"));
    for (int i = 1; i < 7; ++i) target = std::get<media::BgrFrame>(take(reader->readNext(), "next indexed frame"));
    const auto located = take(reader->locateFrame(target.key), "locate while original scan is building");
    check(located.method == media::FrameLocationMethod::FromStart && located.fallback == media::ReplayFallback::IncompleteIndex,
          "Incomplete index was used to claim unique seek alignment.");
    sameFrame(located.frame, target);
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(reader->locateFrame(target.key, {}, cancellation.get_token()), ErrorCode::Cancelled, "cancel location");
    const auto next = std::get<media::BgrFrame>(take(reader->readNext(), "resume original scan"));
    check(next.key.displayIndex == 7, "Independent replay/cancellation changed original position.");
    expectError(reader->readNext(cancellation.get_token()), ErrorCode::Cancelled, "cancel original scan");
    sameFrame(take(reader->locateFrame(target.key), "locate accepted cancelled prefix").frame, target);
}

void duplicateFallback() {
    TestDirectory directory;
    const auto truth = writeTimelineFixture(directory.path() / "duplicate.mkv", {1000, 1040, 1040, 1080, 1120, 1160});
    const auto observed = inspectTimelineFixture(truth.path);
    check(observed.frames.size() == 6 && observed.frames[1].originalPts == observed.frames[2].originalPts
          && observed.frames[1].firstBgrByte != observed.frames[2].firstBgrByte, "Fixture lost its real duplicate-PTS ambiguity.");
    auto scanned = scan(truth.path);
    check(!scanned.reader->index().canReplayLocally(), "Duplicate-PTS index incorrectly offered local identity proof.");
    for (const auto index : std::array<std::size_t, 3>{2, 1, 5}) {
        const auto located = take(scanned.reader->locateFrame(scanned.frames[index].key), "locate ambiguous PTS by replay");
        check(located.method == media::FrameLocationMethod::FromStart && located.fallback == media::ReplayFallback::UnverifiedIndex,
              "Ambiguous timestamps were matched to an arbitrary local frame.");
        sameFrame(located.frame, scanned.frames[index]);
    }
}

void sourceAndTargetConflicts() {
    TestDirectory directory;
    const auto truth = writeGops(directory.path() / "changed.mkv", FixtureCodec::Ffv1Bgr);
    auto scanned = scan(truth.path);
    auto target = scanned.frames[10].key;
    target.originalPts = *target.originalPts + 1;
    expectError(scanned.reader->locateFrame(target), ErrorCode::Conflict, "altered target evidence");
    target = scanned.frames[10].key;
    target.displayIndex.reset();
    expectError(scanned.reader->locateFrame(target), ErrorCode::InvalidArgument, "target without global display index");
    target = scanned.frames[10].key;
    std::ofstream output{truth.path, std::ios::binary | std::ios::app};
    check(output.is_open(), "Could not mutate test-owned source after original EOF closed its handle.");
    output.put('x'); output.close();
    check(!output.fail(), "Could not finish test-owned source mutation.");
    expectError(scanned.reader->locateFrame(target), ErrorCode::Conflict, "source snapshot changed before seek");
}

void realTimestampAnomaly(bool missing) {
    TestDirectory directory;
    const auto truth = missing ? writeMissingPtsFixture(directory.path() / "true missing PTS.mkv")
                               : writeReversedPtsFixture(directory.path() / "true reversed PTS.mkv");
    const auto observed = inspectAdversarialTimeline(truth);
    check(truth.codedPacketBytesUnchanged && truth.crcElementsInMutatedAncestors == 0,
          "Timestamp fixture changed coded pictures or retained an invalid CRC.");
    check(observed.timeBaseNum == 1 && observed.timeBaseDen == 1000 && observed.frames.size() == 6,
          "Independent inspector did not see the authored six-frame timeline.");
    check(!observed.generatedPtsRequested, "Inspector requested synthesized timestamps.");
    for (std::size_t i = 0; i < observed.frames.size(); ++i) {
        const auto expected = truth.expectedFramePtsMilliseconds[i];
        check(observed.frames[i].originalPts == expected && observed.frames[i].bestEffortPts == expected
              && observed.frames[i].allPixelsMatchAuthoringTruth && !observed.frames[i].corrupt,
              "Actual anomaly or its undamaged authored picture did not survive independent decoding.");
    }
    const auto originalBytes = fileBytes(truth.path);
    auto scanned = scan(truth.path);
    check(scanned.frames.size() == 6 && scanned.reader->index().hasTimestampIssues()
          && !scanned.reader->index().canReplayLocally(), "Production scan hid the real timestamp anomaly.");
    for (std::size_t i = 0; i < scanned.frames.size(); ++i) {
        const auto& frame = scanned.frames[i];
        check(frame.key.displayIndex == i && frame.key.originalPts == truth.expectedFramePtsMilliseconds[i]
              && frame.key.bestEffortPts == truth.expectedFramePtsMilliseconds[i],
              "Production substituted timestamps or lost the global display order.");
        bool matches = frame.width == 65 && frame.height == 49 && frame.pixels != nullptr;
        if (matches) {
            for (std::int32_t y = 0; y < frame.height; ++y) {
                for (std::int32_t x = 0; x < frame.width; ++x) {
                    for (std::int32_t channel = 0; channel < 3; ++channel) {
                        const auto offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.stride)
                            + static_cast<std::size_t>(x) * 3U + static_cast<std::size_t>(channel);
                        matches = matches && (*frame.pixels)[offset] == expectedBgrByte(i, x, y, channel);
                    }
                }
            }
        }
        check(matches, "Production BGR pixels do not match independently authored lossless pictures.");
    }
    const auto anomaly = take(scanned.reader->index().record(2), "read indexed anomaly");
    check(!anomaly.reliableStart && !anomaly.endExclusive, "Anomalous frame acquired a trusted interval.");
    if (missing) {
        check(anomaly.timeStatus == media::IndexedTimeStatus::Missing
              && media::hasIssue(anomaly.issues, media::FrameTimeIssue::Missing)
              && scanned.frames[2].key.timestampQuality == TimestampQuality::Unavailable,
              "Genuinely absent original/best-effort PTS was not retained as unavailable.");
    } else {
        check(anomaly.timeStatus == media::IndexedTimeStatus::Unreliable
              && media::hasIssue(anomaly.issues, media::FrameTimeIssue::Reversed)
              && scanned.frames[2].key.timestampQuality == TimestampQuality::Unreliable,
              "Genuine backwards presentation time was not marked unreliable.");
    }
    check(!take(scanned.reader->index().record(1), "read interval before anomaly").endExclusive,
          "Index bridged a half-open interval across a real anomaly.");
    expectError(media::frameAtOrAfter(scanned.reader->index(), Timestamp{1000, {1, 1000}}),
                ErrorCode::TimestampUnreliable, "time lookup on actual anomalous media");
    for (const auto i : std::array<std::size_t, 4>{2, 5, 1, 2}) {
        const auto located = take(scanned.reader->locateFrame(scanned.frames[i].key), "locate genuine anomalous frame");
        check(located.method == media::FrameLocationMethod::FromStart && located.fallback == media::ReplayFallback::UnverifiedIndex,
              "Real anomaly incorrectly used a unique local PTS match.");
        sameFrame(located.frame, scanned.frames[i]);
    }
    check(fileBytes(truth.path) == originalBytes, "Production anomaly handling modified the source recording.");
}
} // namespace

int main() {
    acgv::testmedia::TestRun run;
    run.group("real multi-GOP CFR seeks verify original identity and complete pixel proof", [] { multipleGops(false); });
    run.group("real multi-GOP VFR seeks and exact time lookup avoid FPS guesses", [] { multipleGops(true); });
    run.group("B-frame local seeks either align exact pictures or replay from the beginning", bFrames);
    run.group("bounded tentative decoding falls back in a fresh session with honest work counts", attemptBudgets);
    run.group("building/cancelled prefixes and independent cancellation preserve sequential position", incompleteAndCancelled);
    run.group("real duplicate PTS always uses exact global from-start identification", duplicateFallback);
    run.group("stale source and invalid target evidence cannot be masked by a successful seek", sourceAndTargetConflicts);
    run.group("real Matroska missing PTS retains pictures and exact global replay without time fabrication",
              [] { realTimestampAnomaly(true); });
    run.group("real Matroska reversed PTS remains unreliable and uses verified from-start fallback",
              [] { realTimestampAnomaly(false); });
    return run.finish();
}
