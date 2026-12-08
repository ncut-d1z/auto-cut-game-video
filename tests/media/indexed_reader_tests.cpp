#include "fixture.hpp"
#include "metadata_fixture.hpp"
#include "timeline_fixture.hpp"
#include "test_support.hpp"
#include "acgv/media/indexed_reader.hpp"

#include <array>
#include <cmath>
#include <fstream>
#include <memory>
#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

struct ExpectedTimeline {
    std::filesystem::path path;
    Rational timeBase;
    std::vector<std::int64_t> pts;
    std::int32_t width;
    std::int32_t height;
    FixtureCodec codec;
    std::optional<std::size_t> duplicateAt;
};

ExpectedTimeline expected(const Fixture& fixture) {
    return {fixture.path, {fixture.timeBaseNum, fixture.timeBaseDen}, fixture.expectedPts,
        fixture.specification.width, fixture.specification.height, fixture.specification.codec, {}};
}

ExpectedTimeline independentlyVerified(const TimelineFixture& fixture, std::optional<std::size_t> duplicateAt = {}) {
    const auto inspected = inspectTimelineFixture(fixture.path);
    check(inspected.timeBaseNum == fixture.timeBaseNum && inspected.timeBaseDen == fixture.timeBaseDen,
          "Independent demux changed the authored timeline time base.");
    check(inspected.packetPts == fixture.authoredPts && inspected.frames.size() == fixture.authoredPts.size(),
          "Muxer repaired/rejected the authored anomaly or the independent decoder lost a display frame.");
    ExpectedTimeline result{fixture.path, {fixture.timeBaseNum, fixture.timeBaseDen}, {}, 65, 49,
        FixtureCodec::Ffv1Bgr, duplicateAt};
    for (std::size_t i = 0; i < fixture.authoredPts.size(); ++i) {
        check(fixture.authoredPts[i].has_value(), "This real-media case must have authored original PTS.");
        check(inspected.frames[i].originalPts == fixture.authoredPts[i] &&
              inspected.frames[i].bestEffortPts == fixture.authoredPts[i] &&
              inspected.frames[i].firstBgrByte == expectedBgrByte(i, 0, 0, 0),
              "Independent decoding did not preserve the intended raw timestamp and frame identity.");
        result.pts.push_back(*fixture.authoredPts[i]);
    }
    return result;
}

media::BgrFrame nextFrame(media::IndexedVideoReader& reader) {
    auto outcome = take(reader.readNext(), "read indexed display frame");
    check(std::holds_alternative<media::BgrFrame>(outcome), "Indexed reader reached EOF before authoring truth ended.");
    return std::get<media::BgrFrame>(std::move(outcome));
}

void checkFrame(const media::BgrFrame& frame, const ExpectedTimeline& truth, std::size_t i) {
    check(frame.key.sourceId == sourceFor(truth.path).sourceId && frame.key.timelineRevision.value == 7 &&
          frame.key.streamIndex == 0 && frame.key.displayIndex == i,
          "Indexed/replayed frame lost the original global source/stream/revision/display identity.");
    check(frame.key.timeBase == truth.timeBase && frame.key.originalPts == truth.pts.at(i) &&
          frame.key.bestEffortPts == truth.pts.at(i), "Indexed/replayed frame did not retain the raw authored presentation time.");
    const auto quality = truth.duplicateAt == i ? TimestampQuality::Unreliable : TimestampQuality::Original;
    check(frame.key.timestampQuality == quality, "Reader hid a real duplicate PTS or degraded an ordinary original timestamp.");
    check(frame.width == truth.width && frame.height == truth.height && frame.stride >= frame.width * 3 &&
          frame.pixels && frame.pixels->size() == static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(frame.height),
          "Indexed/replayed frame lost its full independently owned native BGR raster.");
    bool correct = true;
    for (std::int32_t y = 0; y < frame.height; ++y) {
        for (std::int32_t x = 0; x < frame.width; ++x) {
            for (std::int32_t c = 0; c < 3; ++c) {
                const auto offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.stride) +
                    static_cast<std::size_t>(x) * 3U + static_cast<std::size_t>(c);
                const auto value = (*frame.pixels)[offset];
                if (truth.codec == FixtureCodec::Ffv1Bgr) {
                    correct = correct && value == expectedBgrByte(i, x, y, c);
                } else {
                    const double ideal = (static_cast<int>(expectedMpegLuma(i)) - 16) * 255.0 / 219.0;
                    correct = correct && std::abs(static_cast<double>(value) - ideal) <= 4.0;
                }
            }
        }
    }
    check(correct, "Replayed pixels identify a different frame from the independent authoring truth.");
}

void expectEof(media::IndexedVideoReader& reader, std::size_t count) {
    const auto outcome = take(reader.readNext(), "read indexed EOF");
    const auto* eof = std::get_if<media::EndOfStream>(&outcome);
    check(eof && eof->decodedFrames == count, "Indexed EOF lost its exact accepted display-frame count.");
}

void verifyIndexAndReplay(const ExpectedTimeline& truth) {
    const auto before = fileBytes(truth.path);
    auto reader = take(media::IndexedVideoReader::open(sourceFor(truth.path)), "open indexed reader");
    check(reader->index().count() == 0 && reader->index().allocatedBytes() == 0 &&
          reader->index().completion() == media::IndexCompletion::Building,
          "Opening an indexed reader allocated frame records or claimed completed coverage.");
    std::vector<FrameKey> keys;
    std::optional<media::BgrFrame> first;
    std::vector<std::uint8_t> firstSnapshot;
    for (std::size_t i = 0; i < truth.pts.size(); ++i) {
        std::weak_ptr<const std::vector<std::uint8_t>> unretained;
        {
            auto frame = nextFrame(*reader);
            checkFrame(frame, truth, i);
            keys.push_back(frame.key);
            check(reader->index().count() == i + 1 &&
                  reader->index().completion() == media::IndexCompletion::Building,
                  "A frame escaped before its metadata was accepted or EOF was declared prematurely.");
            const auto record = take(reader->index().record(i), "query accepted frame metadata");
            check(record.displayIndex == i && record.originalPts == truth.pts[i] &&
                  record.bestEffortPts == truth.pts[i] && record.timeBase == truth.timeBase &&
                  record.formatEpoch == frame.formatEpoch, "Index changed raw frame evidence.");
            if (i == 0) {
                first = frame;
                firstSnapshot = *frame.pixels;
                const auto replayed = take(reader->replayFrame(frame.key), "replay an accepted building prefix");
                checkFrame(replayed, truth, 0);
                check(reader->index().count() == 1 && reader->index().completion() == media::IndexCompletion::Building,
                      "Replay changed the active sequential index.");
            } else {
                unretained = frame.pixels;
            }
        }
        if (i != 0) {
            check(unretained.expired(), "The metadata index retained decoded pixel buffers after the caller released them.");
        }
    }
    expectEof(*reader, truth.pts.size());
    expectEof(*reader, truth.pts.size());
    check(reader->index().completion() == media::IndexCompletion::Complete &&
          reader->index().origin().state() == media::OriginState::Provisional,
          "Normal EOF lost completed coverage or incorrectly verified metadata-only origin hints.");
    check(reader->index().hasTimestampIssues() == truth.duplicateAt.has_value(),
          "Real timestamp-anomaly summary does not match the independently inspected file.");
    for (std::size_t i = 0; i < truth.pts.size(); ++i) {
        const auto record = take(reader->index().record(i), "query final indexed interval");
        const bool currentReliable = truth.duplicateAt != i;
        const bool nextReliable = i + 1 < truth.pts.size() && truth.duplicateAt != i + 1;
        if (currentReliable && nextReliable && truth.pts[i + 1] > truth.pts[i]) {
            check(record.endExclusive == Timestamp{truth.pts[i + 1], truth.timeBase},
                  "Actual indexed interval did not end at its immediate reliable successor.");
        } else {
            check(!record.endExclusive, "EOF or an anomalous successor invented a trustworthy interval end.");
        }
        if (truth.duplicateAt == i) {
            check(record.timeStatus == media::IndexedTimeStatus::Unreliable &&
                  media::hasIssue(record.issues, media::FrameTimeIssue::Duplicate) && !record.reliableStart,
                  "Real duplicate presentation time remained a reliable unique position in the index.");
        }
    }
    const auto last = truth.pts.size() - 1;
    for (const auto i : std::array<std::size_t, 5>{last, 0, truth.pts.size() / 2, truth.pts.size() / 2, last}) {
        const auto frame = take(reader->replayFrame(keys[i]), "replay accepted key from the beginning");
        checkFrame(frame, truth, i);
        check(reader->index().count() == truth.pts.size() && reader->index().completion() == media::IndexCompletion::Complete,
              "Completed-index replay changed sequential position or metadata coverage.");
    }
    if (truth.duplicateAt) {
        // Two different pictures share one PTS; their display indexes, not a
        // first-match PTS lookup, must select the correct frame on replay.
        for (const auto i : {*truth.duplicateAt, *truth.duplicateAt - 1}) {
            checkFrame(take(reader->replayFrame(keys[i]), "replay one of two equal-PTS frames"), truth, i);
        }
    }
    expectEof(*reader, truth.pts.size());
    reader.reset();
    check(first && *first->pixels == firstSnapshot, "Replay or reader destruction changed an earlier retained frame buffer.");
    check(fileBytes(truth.path) == before, "Indexing or replay modified its source recording.");
}

void cfrReplay() {
    TestDirectory directory;
    verifyIndexAndReplay(expected(writeFixture(directory.path() / std::filesystem::path{u8"中文 CFR indexed.mkv"})));
}

void vfrReplay() {
    TestDirectory directory;
    FixtureSpec specification;
    specification.ptsMs = {700, 741, 806, 831, 944, 1001, 1153};
    specification.lastDurationMs = 61;
    verifyIndexAndReplay(expected(writeFixture(directory.path() / "VFR indexed.mkv", specification)));
}

void bFrameReplay() {
    TestDirectory directory;
    FixtureSpec specification;
    specification.codec = FixtureCodec::Mpeg4Yuv;
    specification.width = 64;
    specification.height = 48;
    specification.ptsMs.clear();
    for (std::int64_t i = 0; i < 13; ++i) {
        specification.ptsMs.push_back(i * 40);
    }
    const auto fixture = writeFixture(directory.path() / "IBBP indexed.mp4", specification);
    check(fixture.observedPacketReordering, "The fixture did not actually encode reordered B-frame packets.");
    verifyIndexAndReplay(expected(fixture));
}

void duplicatePtsReplay() {
    TestDirectory directory;
    const auto fixture = writeTimelineFixture(directory.path() / "real duplicate PTS.mkv", {1000, 1040, 1040, 1080, 1120, 1160});
    verifyIndexAndReplay(independentlyVerified(fixture, 2));
}

void negativePtsReplay() {
    TestDirectory directory;
    const auto fixture = writeTimelineFixture(directory.path() / "real negative PTS.mkv", {-40, 0, 40, 80});
    verifyIndexAndReplay(independentlyVerified(fixture));
}

void invalidReplayTargets() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "replay ownership.mkv");
    const auto truth = expected(fixture);
    const auto before = fileBytes(fixture.path);
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open replay ownership reader");
    const auto first = nextFrame(*reader);
    auto target = first.key;
    target.displayIndex.reset();
    expectError(reader->replayFrame(target), ErrorCode::InvalidArgument, "reject replay without a global indexed position");
    target = first.key;
    target.displayIndex = 1;
    expectError(reader->replayFrame(target), ErrorCode::InvalidArgument, "reject replay beyond the accepted prefix");
    target = first.key;
    target.sourceId = take(SourceId::parse("another-source"), "parse foreign replay identity");
    expectError(reader->replayFrame(target), ErrorCode::Conflict, "reject cross-source replay");
    target = first.key;
    target.streamIndex = 1;
    expectError(reader->replayFrame(target), ErrorCode::Conflict, "reject cross-stream replay");
    target = first.key;
    target.timelineRevision = TimelineRevision{8};
    expectError(reader->replayFrame(target), ErrorCode::Conflict, "reject cross-revision replay");
    target = first.key;
    target.originalPts = *target.originalPts + 1;
    expectError(reader->replayFrame(target), ErrorCode::Conflict, "reject changed raw PTS evidence");
    target = first.key;
    target.timestampQuality = TimestampQuality::Unreliable;
    expectError(reader->replayFrame(target), ErrorCode::Conflict, "reject changed raw timestamp quality");
    check(reader->index().count() == 1 && reader->index().completion() == media::IndexCompletion::Building,
          "Rejected replay targets changed the accepted sequential prefix.");
    checkFrame(nextFrame(*reader), truth, 1);
    check(fileBytes(fixture.path) == before, "Invalid replay handling changed the source.");
}

void indexBudgetFailure() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "bounded indexed reader.mkv");
    const auto truth = expected(fixture);
    const auto before = fileBytes(fixture.path);
    for (const auto budget : std::array<media::IndexBudget, 2>{{{0, 0}, {1, 1}}}) {
        auto empty = take(media::IndexedVideoReader::open(sourceFor(fixture.path), {}, budget), "open empty limited-capacity index");
        check(empty->index().count() == 0 && empty->index().allocatedBytes() == 0 &&
              empty->index().completion() == media::IndexCompletion::Building,
              "Zero/insufficient index capacity was confused with invalid configuration or allocated records.");
        expectError(empty->readNext(), ErrorCode::ResourceExhausted, "reject first frame that cannot enter the bounded index");
        check(empty->index().count() == 0 && empty->index().allocatedBytes() == 0 &&
              empty->index().completion() == media::IndexCompletion::Failed,
              "Unaccepted frame escaped the insufficient-capacity index as completed coverage.");
    }
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path), {},
        {media::FrameIndexStore::pageAllocationBytes(), 2}), "open two-record indexed reader");
    const auto first = nextFrame(*reader);
    const auto second = nextFrame(*reader);
    const auto failed = reader->readNext();
    expectError(failed, ErrorCode::ResourceExhausted, "fail the first unindexable frame");
    check(reader->index().count() == 2 && reader->index().completion() == media::IndexCompletion::Failed &&
          !take(reader->index().record(1), "query budget-failed tail").endExclusive,
          "Budget failure committed a hidden frame or boundary beyond the accepted prefix.");
    const auto again = reader->readNext();
    expectError(again, ErrorCode::ResourceExhausted, "keep index budget failure terminal rather than reporting EOF");
    check(errorIf(again)->message == errorIf(failed)->message, "Terminal index-budget error changed on a repeated read.");
    checkFrame(take(reader->replayFrame(second.key), "replay accepted frame after later budget failure"), truth, 1);
    checkFrame(take(reader->replayFrame(first.key), "replay first frame of failed prefix"), truth, 0);
    check(reader->index().completion() == media::IndexCompletion::Failed && reader->index().count() == 2,
          "Replaying an accepted failed prefix upgraded its completion state.");
    check(fileBytes(fixture.path) == before, "Budget failure or prefix replay modified the source.");
}

void cancellationIsolation() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "cancel indexed replay.mkv");
    const auto before = fileBytes(fixture.path);
    const auto truth = expected(fixture);
    std::stop_source cancelled;
    cancelled.request_stop();
    expectError(media::IndexedVideoReader::open(sourceFor(fixture.path), {}, {}, cancelled.get_token()),
        ErrorCode::Cancelled, "cancel indexed open");
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open cancellation-isolation reader");
    const auto first = nextFrame(*reader);
    expectError(reader->replayFrame(first.key, cancelled.get_token()), ErrorCode::Cancelled, "cancel only the replay session");
    check(reader->index().count() == 1 && reader->index().completion() == media::IndexCompletion::Building,
          "Cancelled replay poisoned the active sequential session.");
    checkFrame(nextFrame(*reader), truth, 1);
    expectError(reader->readNext(cancelled.get_token()), ErrorCode::Cancelled, "cancel sequential indexing");
    check(reader->index().count() == 2 && reader->index().completion() == media::IndexCompletion::Cancelled &&
          !take(reader->index().record(1), "cancelled prefix tail").endExclusive,
          "Cancellation was confused with EOF or supplied a verified media tail.");
    expectError(reader->readNext(), ErrorCode::Cancelled, "keep sequential cancellation terminal");
    checkFrame(take(reader->replayFrame(first.key), "independently replay an accepted cancelled prefix"), truth, 0);
    check(reader->index().completion() == media::IndexCompletion::Cancelled, "Prefix replay cleared the cancellation state.");
    check(fileBytes(fixture.path) == before, "Cancellation handling modified the source recording.");
}

void sourceChangeConflict() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "changed indexed source.mkv");
    const auto before = fileBytes(fixture.path);
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open source-conflict reader");
    const auto first = nextFrame(*reader);
    // Test-owned source only. Appending a byte changes its native size and also
    // leaves a malformed trailing container header; source Conflict must win
    // before a reopened demuxer reports that later structural DecodeError.
    std::ofstream mutation{fixture.path, std::ios::binary | std::ios::app};
    if (!mutation.is_open()) {
        // Native Windows sharing may prevent mutation while readers are open.
        check(fileBytes(fixture.path) == before, "A denied source mutation still changed the source bytes.");
        checkFrame(take(reader->replayFrame(first.key), "replay source protected against mutation"), expected(fixture), 0);
        std::cout << "  Native sharing prevented source mutation; later Conflict branch was not exercised.\n";
        return;
    }
    mutation.put('\0');
    mutation.close();
    check(static_cast<bool>(mutation) && std::filesystem::file_size(fixture.path) == before.size() + 1,
          "Could not perform the declared test-owned source mutation.");
    expectError(reader->replayFrame(first.key), ErrorCode::Conflict, "reject changed source snapshot before re-probing damaged bytes");
    check(reader->index().count() == 1 && reader->index().completion() == media::IndexCompletion::Building,
          "Read-only replay failure rewrote the original accepted index.");
    expectError(reader->readNext(), ErrorCode::Conflict, "reject further sequential reads from the changed source");
    check(reader->index().completion() == media::IndexCompletion::Failed,
          "Sequential source conflict did not mark accepted coverage incomplete.");
    auto expectedBytes = before;
    expectedBytes.push_back(0);
    check(fileBytes(fixture.path) == expectedBytes, "Production source-conflict handling changed the test-authored bytes again.");
}

void selectedMultistreamReplay() {
    TestDirectory directory;
    const auto fixture = writeMultiStreamFixture(directory.path() / "selected video replay.mkv");
    const auto before = fileBytes(fixture.path);
    std::optional<Timestamp> sharedOrigin;
    for (const auto selected : {0, 1}) {
        media::ReaderOptions options;
        options.videoStreamIndex = selected;
        auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path), options), "open explicit indexed video selection");
        check(reader->info().defaultVideoStream == selected && reader->index().streamIndex() == selected,
              "Indexed reader did not preserve the explicitly selected ordinary video.");
        const auto first = nextFrame(*reader);
        const auto second = nextFrame(*reader);
        const auto replayed = take(reader->replayFrame(first.key), "replay explicit video choice instead of container default");
        check(replayed.key.streamIndex == selected && replayed.key.displayIndex == 0 &&
              replayed.key.originalPts == (selected == 0 ? 1000 : 1100) &&
              replayed.width == (selected == 0 ? 64 : 80) && replayed.height == (selected == 0 ? 48 : 60) &&
              replayed.pixels && *replayed.pixels == *first.pixels,
              "Independent replay dropped the selected-video option or returned another stream's frame.");
        check(second.key.displayIndex == 1 && reader->index().count() == 2,
              "Explicit-stream replay changed sequential position or the accepted prefix.");
        const auto third = nextFrame(*reader);
        check(third.key.displayIndex == 2 && third.key.originalPts == (selected == 0 ? 1080 : 1180),
              "Explicit-stream sequential reading did not resume after independent replay.");
        expectEof(*reader, 3);
        const auto candidate = reader->index().origin().origin();
        check(candidate.has_value(), "Real multistream origin candidate is absent.");
        if (sharedOrigin) {
            check(candidate == sharedOrigin, "Selecting another indexed video changed the all-A/V origin candidate.");
        } else {
            sharedOrigin = candidate;
        }
    }
    check(fileBytes(fixture.path) == before, "Selected-video indexing or replay changed the source.");
}

} // namespace

int main() {
    TestRun tests;
    tests.group("real CFR indexing and independent replay preserve global identity", cfrReplay);
    tests.group("real VFR replay uses original PTS and authored frame pixels", vfrReplay);
    tests.group("real B-frame replay preserves presentation order through delayed EOF", bFrameReplay);
    tests.group("real duplicate PTS remains distinguishable by indexed display identity", duplicatePtsReplay);
    tests.group("real negative PTS is retained without clamping", negativePtsReplay);
    tests.group("replay rejects missing, foreign, stale or altered frame keys", invalidReplayTargets);
    tests.group("index-budget failure retains a replayable accepted prefix", indexBudgetFailure);
    tests.group("replay and sequential cancellation have separate session effects", cancellationIsolation);
    tests.group("source change conflicts precede later damaged-container errors", sourceChangeConflict);
    tests.group("explicit multistream choice survives independent replay with one common origin", selectedMultistreamReplay);
    return tests.finish();
}
