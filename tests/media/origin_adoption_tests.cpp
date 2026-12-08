#include "acgv/media/frame_locator.hpp"
#include "acgv/media/indexed_reader.hpp"
#include "acgv/media/start_evidence.hpp"
#include "adversarial_timeline_fixture.hpp"
#include "fixture.hpp"
#include "metadata_fixture.hpp"
#include "start_evidence_fixture.hpp"
#include "test_support.hpp"
#include "timeline_fixture.hpp"

#include <fstream>
#include <stop_token>
#include <type_traits>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

static_assert(!std::is_default_constructible_v<media::CollectedStartEvidence>);
static_assert(!std::is_constructible_v<media::CollectedStartEvidence, media::StartEvidenceReport>);
static_assert(std::is_same_v<decltype(std::declval<media::CollectedStartEvidence&>().report()),
    const media::StartEvidenceReport&>);

media::BgrFrame nextFrame(media::IndexedVideoReader& reader) {
    auto outcome = take(reader.readNext(), "read indexed frame");
    check(std::holds_alternative<media::BgrFrame>(outcome), "Expected a real frame instead of EOF.");
    return std::get<media::BgrFrame>(std::move(outcome));
}

void sameTime(Timestamp actual, Timestamp expected) {
    check(take(compareTimestamps(actual, expected), "compare adopted time") == 0,
        "Adopted reference lost the exact source time.");
}

void immutableProvenanceAndRevision() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "immutable origin.mkv");
    const auto source = sourceFor(fixture.path);
    auto captured = take(media::collectStartEvidenceSnapshot(source), "capture actual start evidence");
    auto moved = std::move(captured);
    auto copied = moved;
    check(&captured.report() == &moved.report() && &copied.report() == &moved.report(),
        "Copy/move lost the immutable collection or invalidated the moved-from handle.");
    auto editedDisplayCopy = copied.report();
    editedDisplayCopy.commonCandidate = Timestamp{-999, {1, 1}};
    editedDisplayCopy.allStreamsResolved = false;
    editedDisplayCopy.streams.front().firstPresentation = Timestamp{-999, {1, 1}};
    check(copied.report().allStreamsResolved && copied.report().commonCandidate != editedDisplayCopy.commonCandidate,
        "Editing a public display DTO changed the retained collection.");
    const auto original = take(media::TimelineOrigin::fromMetadata(copied.report().sourceSnapshot), "bind metadata origin");
    expectError(original.revisedFromDecodedStarts(copied, {7}), ErrorCode::Conflict, "reuse current revision");
    expectError(original.revisedFromDecodedStarts(copied, {6}), ErrorCode::Conflict, "decrease revision");
    const auto adopted = take(original.revisedFromDecodedStarts(copied, {8}), "adopt actual start reference");
    check(original.revision().value == 7 && original.state() == media::OriginState::Provisional,
        "Adoption mutated the old origin.");
    check(adopted.revision().value == 8 && adopted.state() == media::OriginState::ObservedFirstPresentation
        && adopted.basis() == media::OriginBasis::DecodedFirstPresentations && adopted.candidateCount() == 1,
        "Adoption did not retain the narrow observed-first scope and new revision.");
    sameTime(*adopted.origin(), Timestamp{2000, {1, 1000}});
    sameTime(take(adopted.relativeTime(Timestamp{2040, {1, 1000}}, {1, 1000}, Rounding::Exact), "relative adopted time"),
        Timestamp{40, {1, 1000}});
}

void wholeInventoryIndependentOfSelection() {
    TestDirectory directory;
    const auto fixture = writeMultiStreamFixture(directory.path() / "all ordinary streams.mkv");
    const auto source = sourceFor(fixture.path);
    media::StartEvidenceOptions evidenceOptions;
    evidenceOptions.reader.videoStreamIndex = fixture.firstVideo;
    const auto captured = take(media::collectStartEvidenceSnapshot(source, evidenceOptions), "capture all A/V starts");
    check(captured.report().streams.size() == 4 && captured.report().allStreamsResolved,
        "Evidence omitted an ordinary video or audio stream.");
    for (const auto selected : {fixture.firstVideo, fixture.secondVideo}) {
        media::ReaderOptions options;
        options.videoStreamIndex = selected;
        auto reader = take(media::IndexedVideoReader::open(source, options), "open selected video");
        auto replacement = take(reader->reopenWithDecodedOrigin(captured, {8}), "prepare revised selected reader");
        check(replacement->info().defaultVideoStream == selected && replacement->index().streamIndex() == selected
            && replacement->index().origin().ordinaryAvStreamCount() == 4
            && replacement->index().origin().originStreamIndex() == fixture.firstVideo,
            "Adopting a source origin changed video selection or ignored another ordinary stream.");
        sameTime(*replacement->index().origin().origin(), Timestamp{1000, {1, 1000}});
        check(reader->index().count() == 0 && reader->index().origin().revision().value == 7,
            "Preparing the replacement changed the original reader.");
    }
}

void freshIndexRejectsOldKeys() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / u8"revision \u6d4b\u8bd5.mkv");
    const auto before = fileBytes(fixture.path);
    const auto source = sourceFor(fixture.path);
    auto old = take(media::IndexedVideoReader::open(source), "open original indexed reader");
    const auto oldFirst = nextFrame(*old);
    const auto oldSecond = nextFrame(*old);
    const auto captured = take(media::collectStartEvidenceSnapshot(source), "collect revision-bound starts");
    auto replacement = take(old->reopenWithDecodedOrigin(captured, {8}), "reopen with decoded reference");
    check(old->index().count() == 2 && old->index().completion() == media::IndexCompletion::Building
        && replacement->index().count() == 0 && replacement->info().timelineRevision.value == 8,
        "Reopening reused old index records or consumed the old sequential position.");
    const auto first = nextFrame(*replacement);
    check(first.key.timelineRevision.value == 8 && first.key.displayIndex == 0
        && first.key.originalPts == oldFirst.key.originalPts && *first.pixels == *oldFirst.pixels,
        "The new reader changed the real first frame or retained the old revision.");
    expectError(replacement->locateFrame(oldFirst.key), ErrorCode::Conflict, "old key against installed revision");
    expectError(replacement->replayFrame(oldSecond.key), ErrorCode::Conflict, "old replay key against new index");
    const auto oldThird = nextFrame(*old);
    check(oldThird.key.displayIndex == 2 && oldThird.key.timelineRevision.value == 7,
        "Preparing a new reader moved or relabelled the historical reader.");
    // Historical objects are not magically revoked globally. The application
    // owner installs the new object; this retained old object stays explicit.
    const auto historical = take(old->replayFrame(oldFirst.key), "explicit historical replay");
    check(*historical.pixels == *oldFirst.pixels, "An explicitly retained historical reader became silently corrupt.");
    for (;;) {
        auto outcome = take(replacement->readNext(), "drain revised reader");
        if (const auto* eof = std::get_if<media::EndOfStream>(&outcome)) {
            check(eof->decodedFrames == 6, "Revised scan lost frames at EOF.");
            break;
        }
        check(std::get<media::BgrFrame>(outcome).key.timelineRevision.value == 8,
            "A later frame escaped the installed revision.");
    }
    check(replacement->index().completion() == media::IndexCompletion::Complete
        && !take(replacement->index().record(5), "last indexed frame").endExclusive,
        "Origin adoption invented a trusted final time boundary.");
    const auto located = take(replacement->locateFrame(first.key), "locate new-revision frame");
    check(*located.frame.pixels == *first.pixels, "The fresh index cannot replay its own verified frame.");
    expectError(replacement->reopenWithDecodedOrigin(captured, {9}), ErrorCode::Conflict, "reuse evidence captured for old revision");
    auto recaptureSource = source;
    recaptureSource.timelineRevision = {8};
    const auto recaptured = take(media::collectStartEvidenceSnapshot(recaptureSource), "capture next-revision evidence");
    auto next = take(replacement->reopenWithDecodedOrigin(recaptured, {9}), "prepare second explicit revision");
    check(next->index().origin().revision().value == 9 && next->index().count() == 0,
        "A second valid revision did not receive another fresh index.");
    check(fileBytes(fixture.path) == before, "Adoption, scan or replay wrote to the source recording.");
}

void rejectionLeavesOriginalUsable() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "failed adoption.mkv");
    const auto source = sourceFor(fixture.path);
    auto old = take(media::IndexedVideoReader::open(source), "open reader for rejection paths");
    (void)nextFrame(*old);
    media::StartEvidenceOptions options;
    options.budget.maxDecodedFrames = 0;
    const auto partial = take(media::collectStartEvidenceSnapshot(source, options), "retain partial evidence");
    check(partial.report().budgetExhausted && !partial.report().commonCandidate,
        "A zero decode budget acquired a complete candidate.");
    expectError(old->reopenWithDecodedOrigin(partial, {8}), ErrorCode::TimestampUnreliable, "partial evidence adoption");
    const auto complete = take(media::collectStartEvidenceSnapshot(source), "collect complete reference");
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(old->reopenWithDecodedOrigin(complete, {8}, {}, cancellation.get_token()),
        ErrorCode::Cancelled, "cancelled replacement");
    expectError(media::collectStartEvidenceSnapshot(source, {}, cancellation.get_token()),
        ErrorCode::Cancelled, "cancelled collection");
    check(old->index().count() == 1 && old->index().origin().revision().value == 7,
        "A failed replacement mutated the original index.");
    auto zeroCapacity = take(old->reopenWithDecodedOrigin(complete, {8}, {0, 0}), "prepare explicit zero-capacity index");
    expectError(zeroCapacity->readNext(), ErrorCode::ResourceExhausted, "new index retains its requested budget");
    check(nextFrame(*old).key.displayIndex == 1, "A failure in the replacement consumed the old reader.");
}

void physicalAndInventoryConflicts() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "bound source.mkv");
    const auto other = writeFixture(directory.path() / "other source same ID.mkv");
    const auto source = sourceFor(fixture.path);
    const auto captured = take(media::collectStartEvidenceSnapshot(source), "capture bound source");
    const auto origin = take(media::TimelineOrigin::fromMetadata(captured.report().sourceSnapshot), "bind source origin");
    const auto foreign = take(media::collectStartEvidenceSnapshot(sourceFor(other.path)), "capture different physical source");
    expectError(origin.revisedFromDecodedStarts(foreign, {8}), ErrorCode::Conflict, "same logical ID but different file");
    auto unboundInfo = captured.report().sourceSnapshot;
    unboundInfo.sourcePath.clear();
    const auto unbound = take(media::TimelineOrigin::fromMetadata(unboundInfo), "construct unbound metadata origin");
    expectError(unbound.revisedFromDecodedStarts(captured, {8}), ErrorCode::Conflict, "synthetic metadata cannot establish provenance");
    auto incompleteInfo = captured.report().sourceSnapshot;
    incompleteInfo.streams.clear();
    const auto incomplete = take(media::TimelineOrigin::fromMetadata(incompleteInfo), "construct incomplete stream binding");
    expectError(incomplete.revisedFromDecodedStarts(captured, {8}), ErrorCode::Conflict, "omitted ordinary stream binding");
    std::ofstream mutation{fixture.path, std::ios::binary | std::ios::app};
    mutation.put('\0');
    mutation.close();
    check(!mutation.fail(), "Could not mutate the test-owned source.");
    expectError(origin.revisedFromDecodedStarts(captured, {8}), ErrorCode::Conflict, "source changed after collection");
}

void emptyAndUnsupportedRemainUnadopted() {
    TestDirectory directory;
    const auto emptyPath = directory.path() / "empty presentation.mkv";
    PcmStartSpec empty;
    empty.leadingSkips = {96, 96, 96, 96};
    writePcmStartFixture(emptyPath, empty);
    const auto allEmpty = take(media::collectStartEvidenceSnapshot(sourceFor(emptyPath)), "collect truly empty PCM");
    check(allEmpty.report().streams.front().state == media::StreamStartState::EmptyAtEof
        && allEmpty.report().allStreamsResolved && !allEmpty.report().commonCandidate,
        "Empty PCM acquired an invented first presentation.");
    const auto emptyOrigin = take(media::TimelineOrigin::fromMetadata(allEmpty.report().sourceSnapshot), "bind empty source");
    expectError(emptyOrigin.revisedFromDecodedStarts(allEmpty, {8}), ErrorCode::TimestampUnreliable, "all-empty origin");
    FixtureSpec mpeg;
    mpeg.codec = FixtureCodec::Mpeg4Yuv;
    mpeg.width = 64;
    mpeg.height = 48;
    const auto mp4 = writeFixture(directory.path() / "edit semantics unqualified.mp4", mpeg);
    const auto unsupported = take(media::collectStartEvidenceSnapshot(sourceFor(mp4.path)), "retain unsupported native timing");
    check(unsupported.report().streams.front().state == media::StreamStartState::Unsupported
        && !unsupported.report().commonCandidate, "Unqualified MP4 timing acquired an adoption candidate.");
    const auto mp4Origin = take(media::TimelineOrigin::fromMetadata(unsupported.report().sourceSnapshot), "bind MP4 origin");
    expectError(mp4Origin.revisedFromDecodedStarts(unsupported, {8}), ErrorCode::TimestampUnreliable, "unqualified native timing origin");
}

void laterEarlierTimestampDoesNotBecomeVerifiedMinimum() {
    TestDirectory directory;
    const auto fixture = writeEarlierThanFirstPtsFixture(directory.path() / "later frame before first.mkv");
    const auto independent = inspectAdversarialTimeline(fixture);
    check(independent.frames.size() == 6 && independent.frames[0].originalPts == 1000
        && independent.frames[2].originalPts == 900 && independent.frames[2].allPixelsMatchAuthoringTruth,
        "The actual third frame does not precede the authored first-frame time.");
    const auto source = sourceFor(fixture.path);
    const auto captured = take(media::collectStartEvidenceSnapshot(source), "collect finite first observation");
    auto old = take(media::IndexedVideoReader::open(source), "open later-reversed source");
    auto replacement = take(old->reopenWithDecodedOrigin(captured, {8}), "adopt reference without claiming minimum");
    check(replacement->index().origin().state() == media::OriginState::ObservedFirstPresentation,
        "A finite prefix was relabelled as globally verified.");
    sameTime(*replacement->index().origin().origin(), Timestamp{1000, {1, 1000}});
    sameTime(take(replacement->index().origin().relativeTime(Timestamp{900, {1, 1000}}, {1, 1000}, Rounding::Exact),
        "retain negative relative time"), Timestamp{-100, {1, 1000}});
    while (std::holds_alternative<media::BgrFrame>(take(replacement->readNext(), "scan all later timestamps"))) {}
    check(replacement->index().hasTimestampIssues()
        && take(replacement->index().record(2), "inspect later reverse").originalPts == 900,
        "Origin adoption hid the actual backwards timestamp.");
    expectError(media::frameAtOrAfter(replacement->index(), Timestamp{1000, {1, 1000}}),
        ErrorCode::TimestampUnreliable, "time lookup still rejects global anomalies");
    check(!take(replacement->index().record(5), "inspect unknown tail").endExclusive,
        "Adopting a reference manufactured a final-frame end.");
}

void absoluteNegativePresentationRemainsUnqualified() {
    TestDirectory directory;
    const auto fixture = writeTimelineFixture(directory.path() / "absolute preroll.mkv", {-40, 0, 40, 80});
    const auto independent = inspectTimelineFixture(fixture.path);
    check(independent.frames.size() == 4 && independent.frames.front().originalPts == -40,
        "Independent decoding did not preserve the actual negative absolute timestamp.");
    const auto observed = take(media::collectStartEvidence(sourceFor(fixture.path)), "keep raw negative observation");
    check(observed.streams.front().originalPts == -40 && observed.streams.front().state == media::StreamStartState::Observed,
        "Diagnostic collection changed the original negative decoder timestamp.");
    const auto qualified = take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "qualify raw negative presentation");
    check(qualified.report().streams.front().state == media::StreamStartState::Unknown && !qualified.report().commonCandidate,
        "Unverified absolute negative playback semantics acquired an adoption candidate.");
    const auto origin = take(media::TimelineOrigin::fromMetadata(qualified.report().sourceSnapshot), "bind preroll source");
    expectError(origin.revisedFromDecodedStarts(qualified, {8}), ErrorCode::TimestampUnreliable,
        "absolute negative source timing remains unadopted");
}

} // namespace

int main() {
    TestRun run;
    run.group("immutable actual collection and strict revision even for equal reference", immutableProvenanceAndRevision);
    run.group("whole ordinary A/V inventory independent of selected video", wholeInventoryIndependentOfSelection);
    run.group("fresh index rejects old keys and preserves the historical reader", freshIndexRejectsOldKeys);
    run.group("partial/cancelled/budget failures leave the original usable", rejectionLeavesOriginalUsable);
    run.group("physical source, native binding and inventory conflicts", physicalAndInventoryConflicts);
    run.group("empty presentation and unsupported native timing remain unadopted", emptyAndUnsupportedRemainUnadopted);
    run.group("a later frame before the first does not become a verified minimum", laterEarlierTimestampDoesNotBecomeVerifiedMinimum);
    run.group("absolute negative playback is distinct from valid negative relative time", absoluteNegativePresentationRemainsUnqualified);
    return run.finish();
}
