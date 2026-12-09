#include "acgv/media/frame_locator.hpp"
#include "acgv/media/indexed_reader.hpp"
#include "acgv/media/timeline_evidence.hpp"
#include "adversarial_timeline_fixture.hpp"
#include "fixture.hpp"
#include "metadata_fixture.hpp"
#include "start_evidence_fixture.hpp"
#include "test_support.hpp"
#include "timeline_audit_fixture.hpp"
#include "timing_policy_fixture.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <stop_token>
#include <type_traits>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

static_assert(!std::is_default_constructible_v<media::CollectedTimelineEvidence>);
static_assert(!std::is_constructible_v<media::CollectedTimelineEvidence, media::TimelineEvidenceReport>);
static_assert(std::is_same_v<decltype(std::declval<media::CollectedTimelineEvidence&>().report()),
    const media::TimelineEvidenceReport&>);

void sameTime(Timestamp actual, Timestamp expected) {
    check(take(compareTimestamps(actual, expected), "compare audited time") == 0,
        "A full-timeline result lost its exact source or sample time.");
}

const media::StreamTimelineEvidence& streamAt(const media::TimelineEvidenceReport& report, std::int32_t index) {
    const auto found = std::find_if(report.streams.begin(), report.streams.end(),
        [index](const auto& stream) { return stream.streamIndex == index; });
    check(found != report.streams.end(), "The audit omitted an ordinary stream identity.");
    return *found;
}

void expectMinimum(const media::CollectedTimelineEvidence& evidence, Timestamp expected) {
    const auto& report = evidence.report();
    check(report.nativeQualified && report.allStreamsComplete && !report.budgetExhausted
        && report.commonMinimum.has_value(), "The actual complete raw/decoded scan has no qualified common minimum.");
    sameTime(*report.commonMinimum, expected);
    for (const auto& stream : report.streams) {
        check((stream.state == media::StreamTimelineState::Complete || stream.state == media::StreamTimelineState::EmptyAtEof)
            && stream.demuxEof && stream.decoderDrained,
            "A complete audit substituted a prefix or undrained decoder for true EOF.");
    }
}

void expectUnresolved(const media::CollectedTimelineEvidence& evidence, media::StreamTimelineState state) {
    const auto& report = evidence.report();
    check(!report.allStreamsComplete && !report.commonMinimum,
        "An unresolved ordinary stream still supplied a whole-source minimum.");
    check(std::any_of(report.streams.begin(), report.streams.end(), [state](const auto& stream) {
        return stream.state == state && !stream.reason.empty();
    }), "An unresolved audit lost the expected explicit state or reason.");
    const auto origin = take(media::TimelineOrigin::fromMetadata(report.sourceSnapshot), "bind unresolved source");
    expectError(origin.revisedFromTimelineEvidence(evidence, {8}), ErrorCode::TimestampUnreliable,
        "unresolved complete-timeline evidence must not be adopted");
}

media::BgrFrame nextFrame(media::IndexedVideoReader& reader) {
    auto outcome = take(reader.readNext(), "read actual indexed frame");
    check(std::holds_alternative<media::BgrFrame>(outcome), "Expected a displayed picture rather than EOF.");
    return std::get<media::BgrFrame>(std::move(outcome));
}

void drain(media::IndexedVideoReader& reader, FrameIndex expectedCount = 6) {
    FrameIndex count = reader.index().count();
    for (;;) {
        auto outcome = take(reader.readNext(), "drain actual video index");
        if (const auto* eof = std::get_if<media::EndOfStream>(&outcome)) {
            check(count == expectedCount && eof->decodedFrames == expectedCount
                && reader.index().count() == expectedCount && reader.index().completion() == media::IndexCompletion::Complete,
                "True EOF disagrees with the complete accepted display count.");
            return;
        }
        check(std::get<media::BgrFrame>(outcome).key.displayIndex == count,
            "The complete scan changed the accepted global display order.");
        ++count;
    }
}

void immutableMinimumWithoutVideoTail() {
    TestDirectory directory;
    TimelineAuditSpec specification;
    specification.audio.clear();
    specification.lastVideoDurationTicks.reset();
    const auto fixture = writeTimelineAuditFixture(directory.path() / u8"\u5b8c\u6574 minimum.mkv", specification);
    const auto before = fileBytes(fixture.path);
    const auto raw = inspectTimelineAuditContainer(fixture.path);
    const auto direct = inspectTimelineAuditFfmpeg(fixture);
    check(raw.finiteSegment && raw.blocks.size() == 6 && !raw.blocks.back().durationTicks,
        "The origin fixture unexpectedly contains a final video duration declaration.");
    check(direct.demuxEof && direct.sourceBytesUnchanged && direct.allPayloadsMatch && direct.streams.size() == 1
        && direct.streams.front().drainedEof && direct.streams.front().frames.size() == 6,
        "Independent inspection did not establish the complete six-picture input.");
    for (const auto& frame : direct.streams.front().frames) {
        check(frame.allPixelsMatchAuthoringTruth && !frame.corrupt,
            "An authored lossless picture changed before production auditing.");
    }
    auto collected = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "collect immutable full audit");
    auto moved = std::move(collected);
    auto copied = moved;
    check(&collected.report() == &moved.report() && &copied.report() == &moved.report(),
        "Copy/move changed the real immutable record or invalidated the moved-from handle.");
    expectMinimum(copied, Timestamp{1000, {1, 1000}});
    const auto& video = streamAt(copied.report(), 0);
    check(video.rawTrackNumber == 9 && video.packetsMatched == 6 && video.decodedFrames == 6
        && video.validPresentations == 6 && !video.maximumAudioEnd && video.validSamples == 0
        && video.minimumPresentation && video.minimumPresentation->decodedIndex == 0
        && video.minimumPresentation->sampleOffset == 0 && video.minimumPresentation->sampleRate == 0,
        "Video minimum lost its raw track/frame binding or invented audio operands.");
    check(video.minimumPresentation->rawBlockOffset == raw.blocks.front().blockOffset,
        "The audited provenance confused the element header with AVPacket.pos.");
    auto displayCopy = copied.report();
    displayCopy.commonMinimum = Timestamp{-999, {1, 1}};
    displayCopy.allStreamsComplete = false;
    displayCopy.streams.front().minimumPresentation->time = Timestamp{-999, {1, 1}};
    check(copied.report().allStreamsComplete && copied.report().commonMinimum != displayCopy.commonMinimum,
        "Mutating a public DTO changed the immutable audited fact.");
    sameTime(copied.report().streams.front().minimumPresentation->time, Timestamp{1000, {1, 1000}});
    const auto origin = take(media::TimelineOrigin::fromMetadata(copied.report().sourceSnapshot), "bind metadata origin");
    const auto oldCandidate = origin.origin();
    expectError(origin.revisedFromTimelineEvidence(copied, {7}), ErrorCode::Conflict, "reuse current audited revision");
    expectError(origin.revisedFromTimelineEvidence(copied, {6}), ErrorCode::Conflict, "decrease audited revision");
    const auto revised = take(origin.revisedFromTimelineEvidence(copied, {8}), "adopt complete presentation minimum");
    check(revised.state() == media::OriginState::VerifiedPresentationMinimum
        && revised.basis() == media::OriginBasis::CompletePresentations && revised.revision().value == 8
        && revised.originStreamIndex() == 0 && revised.candidateCount() == 1,
        "Adoption failed to retain the precise full-presentation minimum scope.");
    check(origin.revision().value == 7 && origin.state() == media::OriginState::Provisional && origin.origin() == oldCandidate,
        "Adopting the immutable audit mutated the old origin.");
    sameTime(*revised.origin(), Timestamp{1000, {1, 1000}});
    sameTime(take(revised.relativeTime(Timestamp{1020, {1, 1000}}, {1, 1000}, Rounding::Exact), "audited relative time"),
        Timestamp{20, {1, 1000}});
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open video with unknown end");
    auto replacement = take(reader->reopenWithAuditedOrigin(copied, {8}), "reopen without a known video tail");
    drain(*replacement);
    check(!replacement->index().verifiedVideoEnd() && !take(replacement->index().record(5), "inspect final index").endExclusive,
        "Knowing the global minimum fabricated a final video boundary.");
    expectError(replacement->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "missing duration remains unknown after origin audit");
    check(fileBytes(fixture.path) == before, "Full collection or origin adoption wrote to the source recording.");
}

void everyOrdinaryStreamAndRealTrackNumbers() {
    TestDirectory directory;
    const auto fixture = writeTimelineAuditFixture(directory.path() / "all ordinary streams.mkv");
    const auto direct = inspectTimelineAuditFfmpeg(fixture);
    const auto raw = inspectTimelineAuditContainer(fixture.path);
    check(direct.demuxEof && direct.sourceBytesUnchanged && direct.allPayloadsMatch && direct.streams.size() == 3
        && raw.blocks.size() == 14, "The independently inspected multi-track input is incomplete.");
    const auto captured = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "audit all ordinary streams");
    expectMinimum(captured, Timestamp{950, {1, 1000}});
    check(captured.report().streams.size() == 3 && captured.report().nativeBlocks == 14 && captured.report().decodedFrames == 14
        && captured.report().packetsAdmitted == 42,
        "The full audit dropped an audio track or counted a compressed Block as a different number of decoded frames.");
    std::uint64_t rawPayloadBytes = 0;
    for (const auto& block : raw.blocks) rawPayloadBytes += static_cast<std::uint64_t>(block.payload.size());
    check(captured.report().packetBytesAdmitted == rawPayloadBytes * 3,
        "Aggregate packet work did not include other streams read during each independent complete scan.");
    const std::array<std::uint64_t, 3> tracks{9, 17, 31};
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const auto& stream = streamAt(captured.report(), static_cast<std::int32_t>(i));
        const auto count = i == 0 ? 6U : 4U;
        check(stream.rawTrackNumber == tracks[i] && stream.decodedFrames == count && stream.packetsMatched == count,
            "TrackNumber was guessed from streamIndex instead of bound to the actual raw Block.");
    }
    const auto origin = take(media::TimelineOrigin::fromMetadata(captured.report().sourceSnapshot), "bind all-track source");
    const auto revised = take(origin.revisedFromTimelineEvidence(captured, {8}), "adopt audio-derived source minimum");
    check(revised.originStreamIndex() == 2 && revised.ordinaryAvStreamCount() == 3 && revised.candidateCount() == 3,
        "A later-selected/default video suppressed the earlier ordinary audio track.");
    check(streamAt(captured.report(), 1).maximumAudioEnd.has_value()
        && streamAt(captured.report(), 2).maximumAudioEnd.has_value(), "Complete PCM streams lost their valid sample ends.");
    sameTime(streamAt(captured.report(), 1).maximumAudioEnd->time, Timestamp{1008, {1, 1000}});
    sameTime(streamAt(captured.report(), 2).maximumAudioEnd->time, Timestamp{958, {1, 1000}});
    const auto minimumBlock = std::find_if(raw.blocks.begin(), raw.blocks.end(), [](const auto& block) {
        return block.trackNumber == 31 && block.startTicks == 950;
    });
    check(minimumBlock != raw.blocks.end()
        && streamAt(captured.report(), 2).minimumPresentation->rawBlockOffset == minimumBlock->blockOffset,
        "The common minimum is not bound to its independently authored physical Block.");
    media::TimelineEvidenceOptions aggregateLimit;
    aggregateLimit.budget.maxDecodedFrames = 13;
    const auto partial = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path), aggregateLimit),
        "exhaust the aggregate budget after earlier streams completed");
    check(partial.report().decodedFrames == 13 && partial.report().budgetExhausted,
        "A later stream reset or exceeded the shared decoded-frame budget.");
    expectUnresolved(partial, media::StreamTimelineState::BudgetExhausted);

    const auto multipleVideo = writeMultiStreamFixture(directory.path() / "explicit second video.mkv");
    const auto source = sourceFor(multipleVideo.path);
    std::optional<Timestamp> firstSelectionMinimum;
    for (const auto selected : {multipleVideo.firstVideo, multipleVideo.secondVideo}) {
        media::TimelineEvidenceOptions options;
        options.reader.videoStreamIndex = selected;
        const auto evidence = take(media::collectTimelineEvidenceSnapshot(source, options), "audit explicit video selection");
        expectMinimum(evidence, Timestamp{1000, {1, 1000}});
        check(evidence.report().streams.size() == 4 && evidence.report().sourceSnapshot.defaultVideoStream == selected,
            "Selecting a video narrowed the complete ordinary A/V inventory.");
        if (firstSelectionMinimum) sameTime(*evidence.report().commonMinimum, *firstSelectionMinimum);
        firstSelectionMinimum = evidence.report().commonMinimum;
        auto reader = take(media::IndexedVideoReader::open(source, options.reader), "open explicitly selected video");
        auto replacement = take(reader->reopenWithAuditedOrigin(evidence, {8}), "adopt source-wide minimum with explicit video");
        check(replacement->index().streamIndex() == selected && replacement->info().defaultVideoStream == selected
            && replacement->index().origin().ordinaryAvStreamCount() == 4
            && replacement->index().origin().originStreamIndex() == multipleVideo.firstVideo,
            "Audited origin adoption changed the requested video or discarded other stream evidence.");
    }
}

void laterMinimumAndIndependentOrderIssues() {
    TestDirectory directory;
    TimelineAuditSpec specification;
    specification.videoPtsTicks = {1000, 1040, 1040, 900, 1160, 1200};
    specification.audio[0].ptsTicks = {1000, 1200, 1100, 900};
    specification.audio[0].discardPaddingNs = {0, 375000, 0, 0};
    specification.audio[1].ptsTicks = {1500, 1502, 1504, 1506};
    const auto fixture = writeTimelineAuditFixture(directory.path() / "later earlier presentations.mkv", specification);
    const auto direct = inspectTimelineAuditFfmpeg(fixture);
    check(direct.streams.size() == 3 && direct.streams[0].frames.size() == 6
        && direct.streams[0].frames[0].pts == 1000 && direct.streams[0].frames[1].pts == 1040
        && direct.streams[0].frames[2].pts == 1040 && direct.streams[0].frames[3].pts == 900
        && direct.streams[1].frames[1].pts == 1200
        && direct.streams[1].frames.back().pts == 900,
        "The intended later minimum or repeated/raw reversed timestamps did not reach actual decoding.");
    const auto captured = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "audit full reversed presentations");
    expectMinimum(captured, Timestamp{900, {1, 1000}});
    const auto& video = streamAt(captured.report(), 0);
    const auto& audio = streamAt(captured.report(), 1);
    check(video.firstPresentation && video.minimumPresentation && video.minimumPresentation->decodedIndex == 3
        && media::hasIssue(video.issues, media::FrameTimeIssue::Duplicate)
        && media::hasIssue(video.issues, media::FrameTimeIssue::Reversed),
        "The global minimum was confused with the first picture or erased its order anomalies.");
    sameTime(video.firstPresentation->time, Timestamp{1000, {1, 1000}});
    sameTime(video.minimumPresentation->time, Timestamp{900, {1, 1000}});
    check(audio.minimumPresentation && audio.minimumPresentation->decodedIndex == 3
        && audio.maximumAudioEnd && audio.maximumAudioEnd->decodedIndex == 1
        && audio.maximumAudioEnd->sampleOffset == 78 && audio.maximumAudioEnd->decodedSamples == 96
        && audio.validSamples == 366 && media::hasIssue(audio.issues, media::FrameTimeIssue::Reversed)
        && audio.audioIntervalsNotOrdered,
        "The maximum valid PCM end was replaced with the end of the last physical packet.");
    sameTime(audio.maximumAudioEnd->time, Timestamp{57678, {1, 48000}});
    const auto origin = take(media::TimelineOrigin::fromMetadata(captured.report().sourceSnapshot), "bind reversed source");
    const auto adopted = take(origin.revisedFromTimelineEvidence(captured, {8}), "adopt known minimum with order issues");
    check(adopted.state() == media::OriginState::VerifiedPresentationMinimum && adopted.originStreamIndex() == 0,
        "A minimum tie lost deterministic stream-index order or conflated minimum proof with monotonicity.");
    auto old = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open reversed video for index checks");
    auto replacement = take(old->reopenWithAuditedOrigin(captured, {8}), "reopen reversed video with true minimum");
    drain(*replacement);
    check(replacement->index().hasTimestampIssues()
        && take(replacement->index().record(3), "keep original earlier PTS").originalPts == 900,
        "Installing the global minimum silently repaired raw time anomalies.");
    expectError(media::frameAtOrAfter(replacement->index(), Timestamp{1000, {1, 1000}}),
        ErrorCode::TimestampUnreliable, "minimum proof does not authorize monotonic time search");
    check(!replacement->index().verifiedVideoEnd(), "Audited source minimum silently certified a video end.");

    TimelineAuditSpec overlap;
    overlap.audio.resize(1);
    overlap.audio[0].ptsTicks = {1000, 1001, 1004, 1006};
    const auto overlapping = writeTimelineAuditFixture(directory.path() / "actual PCM overlap.mkv", overlap);
    const auto overlappingEvidence = take(media::collectTimelineEvidenceSnapshot(sourceFor(overlapping.path)), "audit overlapping PCM");
    expectMinimum(overlappingEvidence, Timestamp{1000, {1, 1000}});
    check(streamAt(overlappingEvidence.report(), 1).audioIntervalsNotOrdered,
        "Actual overlapping sample intervals were silently presented as ordered, disjoint audio.");
}

void exactPcmIntervalsAndDiscardedFrames() {
    TestDirectory directory;
    for (const std::uint64_t scale : {1'000'000ULL, 1ULL}) {
        TimelineAuditSpec specification;
        specification.timestampScaleNs = scale;
        specification.audio.resize(1);
        specification.videoPtsTicks = {2000, 2040, 2080, 2120, 2160, 2200};
        specification.audio[0].discardPaddingNs = {-375000, 0, 0, 375000};
        if (scale == 1) {
            for (auto& pts : specification.videoPtsTicks) pts *= 1'000'000;
            for (auto& pts : specification.audio[0].ptsTicks) pts *= 1'000'000;
            specification.lastVideoDurationTicks = 75'000'000;
        }
        const auto fixture = writeTimelineAuditFixture(directory.path() / ("PCM exact " + std::to_string(scale) + ".mkv"), specification);
        const auto direct = inspectTimelineAuditFfmpeg(fixture);
        check(direct.streams[1].frames.front().leadingSkip == 18 && direct.streams[1].frames.back().trailingSkip == 18
            && direct.allPayloadsMatch && direct.sourceBytesUnchanged,
            "Independent PCM decoding did not preserve the exact authored sample padding.");
        const auto captured = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "audit exact PCM interval");
        expectMinimum(captured, Timestamp{48018, {1, 48000}});
        const auto& audio = streamAt(captured.report(), 1);
        check(audio.decodedFrames == 4 && audio.validPresentations == 4 && audio.validSamples == 348
            && audio.leadingSamplesDiscarded == 18 && audio.trailingSamplesDiscarded == 18
            && audio.firstPresentation && audio.firstPresentation->sampleOffset == 18
            && audio.firstPresentation->decodedSamples == 96 && audio.firstPresentation->sampleRate == 48000
            && audio.firstPresentation->originalPts == direct.streams[1].frames.front().pts
            && audio.maximumAudioEnd && audio.maximumAudioEnd->sampleOffset == 78
            && !audio.audioIntervalsNotOrdered,
            "The full PCM audit rounded offsets, double-counted padding or changed the source sample operands.");
        sameTime(audio.maximumAudioEnd->time, Timestamp{48366, {1, 48000}});
        const auto origin = take(media::TimelineOrigin::fromMetadata(captured.report().sourceSnapshot), "bind exact PCM source");
        const auto revised = take(origin.revisedFromTimelineEvidence(captured, {8}), "adopt exact fractional PCM minimum");
        sameTime(*revised.origin(), Timestamp{48018, {1, 48000}});
    }
    TimelineAuditSpec wholeFrames;
    wholeFrames.audio.resize(1);
    wholeFrames.videoPtsTicks = {2000, 2040, 2080, 2120, 2160, 2200};
    wholeFrames.audio[0].discardPaddingNs = {-2'000'000, 0, 0, 2'000'000};
    const auto fixture = writeTimelineAuditFixture(directory.path() / "whole discarded PCM Blocks.mkv", wholeFrames);
    const auto captured = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "audit completely discarded first and last Blocks");
    expectMinimum(captured, Timestamp{1002, {1, 1000}});
    const auto& audio = streamAt(captured.report(), 1);
    check(audio.decodedFrames == 4 && audio.validPresentations == 2 && audio.validSamples == 192
        && audio.leadingSamplesDiscarded == 96 && audio.trailingSamplesDiscarded == 96
        && audio.minimumPresentation && audio.minimumPresentation->decodedIndex == 1
        && audio.minimumPresentation->sampleOffset == 0
        && audio.maximumAudioEnd && audio.maximumAudioEnd->decodedIndex == 2 && audio.maximumAudioEnd->sampleOffset == 96,
        "A whole discarded Block changed the next Block's offset or retained a false tail.");
    sameTime(audio.maximumAudioEnd->time, Timestamp{1006, {1, 1000}});
}

void emptyStreamsRequireTrueEof() {
    TestDirectory directory;
    TimelineAuditSpec specification;
    specification.audio.resize(1);
    specification.videoPtsTicks = {2000, 2040, 2080, 2120, 2160, 2200};
    specification.audio[0].discardPaddingNs = {-2'000'000, -2'000'000, -2'000'000, -2'000'000};
    const auto allDiscarded = writeTimelineAuditFixture(directory.path() / "audio all discarded.mkv", specification);
    const auto evidence = take(media::collectTimelineEvidenceSnapshot(sourceFor(allDiscarded.path)), "audit presentation-empty audio");
    expectMinimum(evidence, Timestamp{2000, {1, 1000}});
    const auto& audio = streamAt(evidence.report(), 1);
    check(audio.state == media::StreamTimelineState::EmptyAtEof && audio.decodedFrames == 4
        && audio.validPresentations == 0 && audio.validSamples == 0 && audio.leadingSamplesDiscarded == 384
        && !audio.firstPresentation && !audio.minimumPresentation && !audio.maximumAudioEnd,
        "Fully discarded PCM invented a start/end or was labelled empty before examining all Blocks.");
    specification.audio[0].ptsTicks.clear();
    specification.audio[0].discardPaddingNs.clear();
    const auto noPackets = writeTimelineAuditFixture(directory.path() / "audio declared with no Blocks.mkv", specification);
    const auto noPacketEvidence = take(media::collectTimelineEvidenceSnapshot(sourceFor(noPackets.path)), "audit a truly packet-empty track");
    expectMinimum(noPacketEvidence, Timestamp{2000, {1, 1000}});
    const auto& emptyTrack = streamAt(noPacketEvidence.report(), 1);
    check(emptyTrack.state == media::StreamTimelineState::EmptyAtEof && emptyTrack.decodedFrames == 0
        && emptyTrack.packetsMatched == 0 && !emptyTrack.rawTrackNumber,
        "A track with no Blocks acquired an invented raw TrackNumber or decoded presentation.");

    const auto emptyPath = directory.path() / "entire source has no valid sample.mkv";
    PcmStartSpec allEmpty;
    allEmpty.leadingSkips = {96, 96, 96, 96};
    writePcmStartFixture(emptyPath, allEmpty);
    const auto empty = take(media::collectTimelineEvidenceSnapshot(sourceFor(emptyPath)), "audit an entirely presentation-empty source");
    check(empty.report().allStreamsComplete && !empty.report().commonMinimum && empty.report().streams.size() == 1
        && empty.report().streams.front().state == media::StreamTimelineState::EmptyAtEof
        && empty.report().streams.front().demuxEof && empty.report().streams.front().decoderDrained,
        "An all-empty source acquired an invented minimum or skipped the true EOF requirement.");
    const auto origin = take(media::TimelineOrigin::fromMetadata(empty.report().sourceSnapshot), "bind empty audited source");
    expectError(origin.revisedFromTimelineEvidence(empty, {8}), ErrorCode::TimestampUnreliable, "no minimum can be adopted from empty presentation");
}

void explicitAudioDurationMustMatchSamples() {
    TestDirectory directory;
    for (const std::uint64_t duration : {1ULL, 2ULL, 3ULL}) {
        TimelineAuditSpec specification;
        specification.audio.resize(1);
        specification.videoPtsTicks = {2000, 2040, 2080, 2120, 2160, 2200};
        specification.audio[0].discardPaddingNs = {-375000, 0, 0, 375000};
        specification.audio[0].blockDurationTicks = duration;
        const auto fixture = writeTimelineAuditFixture(directory.path() / ("explicit PCM duration " + std::to_string(duration) + ".mkv"), specification);
        const auto raw = inspectTimelineAuditContainer(fixture.path);
        const auto direct = inspectTimelineAuditFfmpeg(fixture);
        const auto block = std::find_if(raw.blocks.begin(), raw.blocks.end(), [](const auto& candidate) {
            return candidate.trackNumber == 17;
        });
        check(block != raw.blocks.end() && block->durationTicks == duration && direct.demuxEof
            && direct.streams.size() == 2 && direct.streams[1].drainedEof && direct.allPayloadsMatch,
            "The explicit PCM duration fixture lost its original declaration or real decode.");
        for (const auto& frame : direct.streams[1].frames) {
            check(frame.samples.size() == 96, "A contradictory duration changed the independently authored sample payload.");
        }
        const auto evidence = take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "audit PCM duration against actual samples");
        if (duration == 2) {
            expectMinimum(evidence, Timestamp{48018, {1, 48000}});
            const auto& audio = streamAt(evidence.report(), 1);
            check(audio.validSamples == 348 && audio.leadingSamplesDiscarded == 18 && audio.trailingSamplesDiscarded == 18
                && audio.maximumAudioEnd.has_value(), "A valid full-Block duration was incorrectly compared with padded valid duration.");
            sameTime(audio.maximumAudioEnd->time, Timestamp{48366, {1, 48000}});
        } else {
            expectUnresolved(evidence, media::StreamTimelineState::Unknown);
        }
    }
}

void unsupportedAndUnqualifiedInputs() {
    TestDirectory directory;
    FixtureSpec mpeg;
    mpeg.codec = FixtureCodec::Mpeg4Yuv;
    mpeg.width = 64;
    mpeg.height = 48;
    for (const auto* suffix : {"mp4", "mkv"}) {
        const auto fixture = writeFixture(directory.path() / (std::string{"unsupported MPEG4."} + suffix), mpeg);
        expectUnresolved(take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "retain unsupported complete audit"),
            media::StreamTimelineState::Unsupported);
    }
    const auto missing = writeMissingPtsFixture(directory.path() / "real missing PTS.mkv");
    const auto missingDirect = inspectAdversarialTimeline(missing);
    check(std::any_of(missingDirect.frames.begin(), missingDirect.frames.end(), [](const auto& frame) {
        return !frame.originalPts && !frame.bestEffortPts;
    }), "The missing-PTS case does not contain actual absent decoder timestamps.");
    expectUnresolved(take(media::collectTimelineEvidenceSnapshot(sourceFor(missing.path)), "audit real missing/laced timestamps"),
        media::StreamTimelineState::Unknown);
    const auto lacePath = directory.path() / "Block-level PCM padding in a lace.mkv";
    writeLacedPcmStartFixture(lacePath, 18, 0);
    const auto laced = inspectPcmStartFixture(lacePath, true);
    check(laced.drainedEof && laced.frames.size() == 2 && laced.frames[0].leadingSkip == 18
        && laced.frames[1].leadingSkip == 18,
        "The padded-lace counterexample did not repeat the Block-level skip in real frames.");
    expectUnresolved(take(media::collectTimelineEvidenceSnapshot(sourceFor(lacePath)), "audit unsupported padded lacing"),
        media::StreamTimelineState::Unknown);
    TimelineAuditSpec lateTimestamp;
    lateTimestamp.timestampAfterBlocks = true;
    const auto late = writeTimelineAuditFixture(directory.path() / "Timestamp follows Block.mkv", lateTimestamp);
    const auto lateRaw = inspectTimelineAuditContainer(late.path);
    const auto lateDirect = inspectTimelineAuditFfmpeg(late);
    check(lateRaw.blocks.front().startTicks == 1000 && lateDirect.streams.front().frames.front().pts == 0,
        "The raw/decoded timestamp disagreement was not present in the pressure input.");
    expectUnresolved(take(media::collectTimelineEvidenceSnapshot(sourceFor(late.path)), "reject raw/decoded time disagreement"),
        media::StreamTimelineState::Unknown);
    // The pinned demux path fills this early duplicate with a guessed 75ms
    // advance. It remains a raw/decoded disagreement, not a positive example
    // of preserved duplicate PTS merely because later duplicates can survive.
    TimelineAuditSpec guessedDuplicate;
    guessedDuplicate.videoPtsTicks = {1000, 1000, 900, 1120, 1160, 1200};
    guessedDuplicate.audio[0].ptsTicks = {1000, 1200, 1100, 900};
    guessedDuplicate.audio[0].discardPaddingNs = {0, 375000, 0, 0};
    guessedDuplicate.audio[1].ptsTicks = {1500, 1502, 1504, 1506};
    const auto guessed = writeTimelineAuditFixture(directory.path() / "guessed early duplicate PTS.mkv", guessedDuplicate);
    const auto guessedDirect = inspectTimelineAuditFfmpeg(guessed);
    check(guessedDirect.streams.front().frames.size() == 6 && guessedDirect.streams.front().frames[0].pts == 1000
        && guessedDirect.streams.front().frames[1].pts == 1075 && guessed.specification.videoPtsTicks[1] == 1000,
        "The early-duplicate counterexample did not retain the observed raw/decoded disagreement.");
    expectUnresolved(take(media::collectTimelineEvidenceSnapshot(sourceFor(guessed.path)), "reject guessed early duplicate PTS"),
        media::StreamTimelineState::Unknown);
    const std::array<TimingPolicySpec, 3> rawRisks{{
        {48000, 1'000'000, 1, 0, false},
        {48000, 1'000'000, 0, -1, false},
        {48000, 1'000'000, 0, 354167, false}
    }};
    std::size_t caseNumber = 0;
    for (const auto& spec : rawRisks) {
        const auto fixture = writeTimingPolicyFixture(directory.path() / ("native timing risk " + std::to_string(caseNumber++) + ".mkv"), spec);
        const auto direct = inspectTimingPolicyFfmpeg(fixture.path);
        check(direct.demuxEof && direct.drainedEof && direct.sourceBytesUnchanged,
            "Native risk input did not remain independently decodable.");
        expectUnresolved(take(media::collectTimelineEvidenceSnapshot(sourceFor(fixture.path)), "retain unresolved native delay or fractional skip"),
            media::StreamTimelineState::Unknown);
    }
}

void boundedWorkAndExactCapacityEof() {
    TestDirectory directory;
    TimelineAuditSpec specification;
    specification.audio.clear();
    const auto fixture = writeTimelineAuditFixture(directory.path() / "exact capacity.mkv", specification);
    const auto before = fileBytes(fixture.path);
    const auto source = sourceFor(fixture.path);
    const auto baseline = take(media::collectTimelineEvidenceSnapshot(source), "measure admitted audit work");
    expectMinimum(baseline, Timestamp{1000, {1, 1000}});
    const auto& report = baseline.report();
    check(report.nativeBlocks == 6 && report.decodedFrames == 6 && report.packetsAdmitted == 6
        && report.nativeBlockBytes > 0 && report.packetBytesAdmitted > 0,
        "The one-stream capacity fixture has unexpected admitted work.");
    media::TimelineEvidenceOptions exact;
    exact.budget.maxOrdinaryStreams = 1;
    exact.budget.maxNativeBlocks = report.nativeBlocks;
    exact.budget.maxNativeBlockBytes = report.nativeBlockBytes;
    exact.budget.maxPackets = report.packetsAdmitted;
    exact.budget.maxPacketBytes = report.packetBytesAdmitted;
    exact.budget.maxDecodedFrames = report.decodedFrames;
    const auto atCapacity = take(media::collectTimelineEvidenceSnapshot(source, exact), "confirm exact capacity reaches EOF");
    expectMinimum(atCapacity, Timestamp{1000, {1, 1000}});
    check(atCapacity.report().packetsAdmitted == report.packetsAdmitted
        && atCapacity.report().packetBytesAdmitted == report.packetBytesAdmitted
        && atCapacity.report().decodedFrames == report.decodedFrames,
        "Probing true EOF at exact capacity admitted an extra packet or frame.");
    for (int limit = 0; limit < 7; ++limit) {
        auto options = exact;
        switch (limit) {
        case 0: --options.budget.maxNativeBlocks; break;
        case 1: --options.budget.maxNativeBlockBytes; break;
        case 2: --options.budget.maxPackets; break;
        case 3: --options.budget.maxPacketBytes; break;
        case 4: --options.budget.maxDecodedFrames; break;
        case 5: options.budget.maxNativeBlocks = 0; break;
        default: options.budget.maxDecodedFrames = 0; break;
        }
        const auto partial = take(media::collectTimelineEvidenceSnapshot(source, options), "retain bounded partial audit");
        check(partial.report().budgetExhausted, "A real capacity rejection was not recorded as budget exhaustion.");
        expectUnresolved(partial, media::StreamTimelineState::BudgetExhausted);
        check(partial.report().packetsAdmitted <= options.budget.maxPackets
            && partial.report().packetBytesAdmitted <= options.budget.maxPacketBytes
            && partial.report().decodedFrames <= options.budget.maxDecodedFrames,
            "Unadmitted work escaped the explicit compressed/decode budget counters.");
    }
    auto tooManyStreams = exact;
    tooManyStreams.budget.maxOrdinaryStreams = 0;
    expectError(media::collectTimelineEvidenceSnapshot(source, tooManyStreams), ErrorCode::ResourceExhausted,
        "ordinary stream record budget");
    auto oversizedFrame = exact;
    oversizedFrame.budget.maxDecodedFrameBytes = 1;
    expectError(media::collectTimelineEvidenceSnapshot(source, oversizedFrame), ErrorCode::ResourceExhausted,
        "post-receive native-frame allocation limit");
    check(fileBytes(fixture.path) == before, "A work-budget failure changed the source recording.");
}

void cancellationAndNativeBindingConflicts() {
    TestDirectory directory;
    TimelineAuditSpec specification;
    specification.audio.clear();
    const auto fixture = writeTimelineAuditFixture(directory.path() / "bound full audit.mkv", specification);
    const auto other = writeTimelineAuditFixture(directory.path() / "other native source.mkv", specification);
    const auto source = sourceFor(fixture.path);
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(media::collectTimelineEvidenceSnapshot(source, {}, cancellation.get_token()),
        ErrorCode::Cancelled, "cancel before collection");
    const auto captured = take(media::collectTimelineEvidenceSnapshot(source), "capture bound full audit");
    const auto origin = take(media::TimelineOrigin::fromMetadata(captured.report().sourceSnapshot), "bind audited source");
    expectError(origin.revisedFromTimelineEvidence(captured, {8}, cancellation.get_token()),
        ErrorCode::Cancelled, "cancel before origin adoption");
    const auto foreign = take(media::collectTimelineEvidenceSnapshot(sourceFor(other.path)), "capture another native source");
    expectError(origin.revisedFromTimelineEvidence(foreign, {8}), ErrorCode::Conflict, "same logical source ID with different physical file");
    auto unboundInfo = captured.report().sourceSnapshot;
    unboundInfo.sourcePath.clear();
    const auto unbound = take(media::TimelineOrigin::fromMetadata(unboundInfo), "construct unbound origin");
    expectError(unbound.revisedFromTimelineEvidence(captured, {8}), ErrorCode::Conflict, "caller metadata lacks native provenance");
    auto missingInventory = captured.report().sourceSnapshot;
    missingInventory.streams.clear();
    const auto incomplete = take(media::TimelineOrigin::fromMetadata(missingInventory), "construct omitted-stream origin binding");
    expectError(incomplete.revisedFromTimelineEvidence(captured, {8}), ErrorCode::Conflict, "ordinary stream inventory mismatch");
    auto wrongRevisionInfo = captured.report().sourceSnapshot;
    wrongRevisionInfo.timelineRevision = {6};
    const auto wrongRevision = take(media::TimelineOrigin::fromMetadata(wrongRevisionInfo), "bind another timeline revision");
    expectError(wrongRevision.revisedFromTimelineEvidence(captured, {8}), ErrorCode::Conflict, "capture belongs to a different current revision");
    auto reader = take(media::IndexedVideoReader::open(source), "open original reader for atomic failures");
    (void)nextFrame(*reader);
    expectError(reader->reopenWithAuditedOrigin(captured, {8}, {}, cancellation.get_token()),
        ErrorCode::Cancelled, "cancel replacement reader");
    media::TimelineEvidenceOptions shortScan;
    shortScan.budget.maxDecodedFrames = 2;
    const auto partial = take(media::collectTimelineEvidenceSnapshot(source, shortScan), "retain incomplete full scan");
    expectError(reader->reopenWithAuditedOrigin(partial, {8}), ErrorCode::TimestampUnreliable, "partial audit replacement");
    check(reader->index().count() == 1 && reader->index().origin().revision().value == 7,
        "Cancelled or incomplete replacement changed the live original index.");
    check(nextFrame(*reader).key.displayIndex == 1, "A failed replacement consumed the old reader's next picture.");
    std::ofstream mutation{fixture.path, std::ios::binary | std::ios::app};
    mutation.put('\0');
    mutation.close();
    check(!mutation.fail(), "Could not modify the test-owned recording for conflict detection.");
    expectError(origin.revisedFromTimelineEvidence(captured, {8}), ErrorCode::Conflict, "source changed after complete evidence capture");
    expectError(reader->reopenWithAuditedOrigin(captured, {8}), ErrorCode::Conflict, "source changed before replacement installation");
    check(reader->index().count() == 2 && reader->index().origin().revision().value == 7,
        "A rejected source-change adoption mutated accepted historical metadata.");
}

void freshRevisionAndHistoricalReader() {
    TestDirectory directory;
    TimelineAuditSpec specification;
    specification.audio.clear();
    const auto fixture = writeTimelineAuditFixture(directory.path() / "revision-bound complete audit.mkv", specification);
    const auto before = fileBytes(fixture.path);
    const auto source = sourceFor(fixture.path);
    auto old = take(media::IndexedVideoReader::open(source), "open historical reader");
    const auto firstOld = nextFrame(*old);
    const auto secondOld = nextFrame(*old);
    const auto captured = take(media::collectTimelineEvidenceSnapshot(source), "audit source without consuming original reader");
    auto replacement = take(old->reopenWithAuditedOrigin(captured, {8}), "prepare new audited revision");
    check(old->index().count() == 2 && old->index().completion() == media::IndexCompletion::Building
        && old->info().timelineRevision.value == 7 && replacement->info().timelineRevision.value == 8
        && replacement->index().count() == 0 && replacement->index().completion() == media::IndexCompletion::Building
        && replacement->index().origin().state() == media::OriginState::VerifiedPresentationMinimum
        && !replacement->index().verifiedVideoEnd(),
        "Adopting a minimum relabelled old records, inherited a tail or consumed the original sequential session.");
    const auto firstNew = nextFrame(*replacement);
    check(firstNew.key.timelineRevision.value == 8 && firstNew.key.displayIndex == 0
        && firstNew.key.originalPts == firstOld.key.originalPts && *firstNew.pixels == *firstOld.pixels,
        "The new index changed actual source picture data or retained an old FrameKey.");
    expectError(replacement->locateFrame(firstOld.key), ErrorCode::Conflict, "old key against new audited index");
    expectError(replacement->replayFrame(secondOld.key), ErrorCode::Conflict, "old replay key against audited revision");
    check(nextFrame(*old).key.displayIndex == 2, "Reopening moved the original sequential position.");
    const auto historical = take(old->replayFrame(firstOld.key), "explicit historical replay remains well-defined");
    check(*historical.pixels == *firstOld.pixels, "Retained historical source data silently changed after origin adoption.");
    drain(*replacement);
    check(!replacement->index().verifiedVideoEnd() && !take(replacement->index().record(5), "ordinary final frame").endExclusive,
        "Complete decoding after origin adoption skipped the separate video-tail audit.");
    const auto located = take(replacement->locateFrame(firstNew.key), "locate a key accepted by the new revision");
    check(*located.frame.pixels == *firstNew.pixels, "The fresh audited index cannot locate its own real frame.");
    expectError(replacement->reopenWithAuditedOrigin(captured, {9}), ErrorCode::Conflict, "old capture cannot authorize a subsequent current revision");
    auto newerSource = source;
    newerSource.timelineRevision = {8};
    const auto recaptured = take(media::collectTimelineEvidenceSnapshot(newerSource), "capture complete evidence for the current revision");
    auto next = take(replacement->reopenWithAuditedOrigin(recaptured, {9}), "prepare another explicit audited revision");
    check(next->index().count() == 0 && next->index().origin().revision().value == 9,
        "Another valid origin revision reused old index contents.");
    auto zeroCapacity = take(old->reopenWithAuditedOrigin(captured, {8}, {0, 0}), "preserve explicitly requested zero-capacity index");
    expectError(zeroCapacity->readNext(), ErrorCode::ResourceExhausted, "new audited index must obey caller capacity");
    check(old->index().count() == 3 && old->index().origin().revision().value == 7,
        "Failure of the independently returned reader modified the old owner.");
    check(fileBytes(fixture.path) == before, "Full auditing, revision adoption or replay modified source bytes.");
}

} // namespace

int main() {
    TestRun run;
    run.group("immutable complete presentation minimum without a fabricated video tail", immutableMinimumWithoutVideoTail);
    run.group("all ordinary A/V streams and real TrackNumbers independent of video selection", everyOrdinaryStreamAndRealTrackNumbers);
    run.group("later earlier minimum, independent time anomalies and maximum PCM end", laterMinimumAndIndependentOrderIssues);
    run.group("exact leading/trailing PCM sample intervals and whole discarded Blocks", exactPcmIntervalsAndDiscardedFrames);
    run.group("truly empty and fully discarded tracks require complete drained EOF", emptyStreamsRequireTrueEof);
    run.group("explicit PCM BlockDuration must agree with the whole decoded sample count", explicitAudioDurationMustMatchSamples);
    run.group("unsupported codecs and unqualified lacing, timestamps, delay and padding", unsupportedAndUnqualifiedInputs);
    run.group("bounded native/decode work and true EOF at exact admitted capacity", boundedWorkAndExactCapacityEof);
    run.group("cancellation, partial evidence and native source/revision conflicts", cancellationAndNativeBindingConflicts);
    run.group("fresh audited revisions reject old keys and preserve historical readers", freshRevisionAndHistoricalReader);
    return run.finish();
}
