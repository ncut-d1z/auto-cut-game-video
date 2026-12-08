#include "fixture.hpp"
#include "metadata_fixture.hpp"
#include "start_evidence_fixture.hpp"
#include "test_support.hpp"
#include "acgv/media/start_evidence.hpp"
#include "acgv/media/timeline.hpp"

#include <array>
#include <fstream>
#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

void sameTime(Timestamp actual, Timestamp expected, const char* message) {
    check(take(compareTimestamps(actual, expected), "compare exact evidence time") == 0, message);
}

const media::StreamStartEvidence& onlyStream(const media::StartEvidenceReport& report) {
    check(report.streams.size() == 1, "Expected exactly one ordinary stream in the PCM/video evidence report.");
    return report.streams.front();
}

void pcmWithoutPriming() {
    TestDirectory directory;
    const auto path = directory.path() / u8"PCM evidence \u6d4b\u8bd5.mkv";
    writePcmStartFixture(path);
    const auto before = fileBytes(path);
    const auto independent = inspectPcmStartFixture(path, true);
    check(independent.drainedEof && independent.packets.size() == 4 && independent.frames.size() == 4,
        "Independent PCM authoring/decode lost packets or samples.");
    check(independent.frames[0].samples.size() == 96 && independent.frames[0].samples.front() == pcmMarker(0)
        && independent.packets[0].leadingSkip == 0 && independent.initialPadding == 0,
        "Independent PCM control does not have the authored first sample or zero-priming semantics.");
    const auto report = take(media::collectStartEvidence(sourceFor(path)), "collect unprimed PCM evidence");
    const auto& evidence = onlyStream(report);
    check(report.allStreamsResolved && report.commonCandidate.has_value() && !report.budgetExhausted
        && report.packetsRead == 1 && report.decodedFrames == 1, "PCM first sample was not boundedly resolved.");
    check(evidence.state == media::StreamStartState::Observed && evidence.type == media::MediaType::Audio
        && evidence.sampleRate == 48000 && evidence.sampleOffset == 0 && evidence.validSamplesInFirstFrame == 96
        && !evidence.sawFrameSkipData && evidence.leadingSamplesDiscarded == 0,
        "PCM evidence invented skips, changed sample layout or failed to resolve the actual first sample.");
    check(evidence.originalPts == independent.frames[0].pts && evidence.bestEffortPts == independent.frames[0].bestEffortPts,
        "PCM evidence failed to preserve the direct decoder's raw timestamps.");
    sameTime(*evidence.rawFrameTimestamp, Timestamp{1000, {1, 1000}}, "PCM start differs from independent authoring truth.");
    sameTime(*report.commonCandidate, Timestamp{1, {1, 1}}, "PCM common candidate changed the original stream start.");
    const auto metadataOrigin = take(media::TimelineOrigin::fromMetadata(report.sourceSnapshot), "keep original hint origin");
    check(metadataOrigin.state() == media::OriginState::Provisional && metadataOrigin.revision().value == 7,
        "Collecting evidence silently verified or revised the existing origin.");
    check(fileBytes(path) == before, "PCM evidence collection modified the source.");
}

void fractionalLeadingSkip() {
    TestDirectory directory;
    const auto path = directory.path() / "fractional skip.mkv";
    PcmStartSpec specification;
    specification.leadingSkips = {17};
    writePcmStartFixture(path, specification);
    const auto before = fileBytes(path);
    const auto manual = inspectPcmStartFixture(path, true);
    const auto automatic = inspectPcmStartFixture(path, false);
    check(manual.timeBaseNum == 1 && manual.timeBaseDen == 1000 && manual.frames.size() == 4
        && manual.packets[0].leadingSkip == 17 && manual.packets[0].trailingSkip == 0
        && manual.frames[0].leadingSkip == 17 && manual.frames[0].samples.size() == 96,
        "The signed Matroska padding did not survive independent demux/manual decoding as 17 samples.");
    check(manual.frames[0].samples[0] == 0 && manual.frames[0].samples[16] == 0
        && manual.frames[0].samples[17] == pcmMarker(17), "Authored sample markers do not identify the first valid sample.");
    check(automatic.frames.size() == 4 && automatic.frames[0].samples.size() == 79
        && automatic.frames[0].samples.front() == pcmMarker(17) && automatic.frames[0].leadingSkip == 0,
        "Independent default decoder did not apply exactly one leading-sample trim.");
    const auto report = take(media::collectStartEvidence(sourceFor(path)), "collect fractional skip evidence");
    const auto& evidence = onlyStream(report);
    check(report.allStreamsResolved && evidence.state == media::StreamStartState::Observed
        && evidence.sawFrameSkipData && evidence.sampleOffset == 17 && evidence.leadingSamplesDiscarded == 17
        && evidence.skipSamplesDeclared == 17 && evidence.validSamplesInFirstFrame == 79,
        "Manual evidence processing discarded the wrong number of samples.");
    check(evidence.originalPts == manual.frames[0].pts && evidence.rawFrameTimestamp == Timestamp{1000, {1, 1000}},
        "Audio skip was pre-rounded into or added to the raw timestamp.");
    sameTime(*evidence.firstPresentation, Timestamp{48017, {1, 48000}}, "Sample offset was rounded to whole milliseconds.");
    sameTime(*report.commonCandidate, Timestamp{48017, {1, 48000}}, "Common candidate lost the exact fractional sample start.");
    check(fileBytes(path) == before, "Fractional skip pre-read modified the source.");
}

void wholeFrameThenPartialSkip() {
    TestDirectory directory;
    const auto path = directory.path() / "whole frame and partial skip.mkv";
    PcmStartSpec specification;
    specification.leadingSkips = {96, 17};
    writePcmStartFixture(path, specification);
    const auto manual = inspectPcmStartFixture(path, true);
    const auto automatic = inspectPcmStartFixture(path, false);
    check(manual.frames.size() == 4 && manual.frames[0].leadingSkip == 96
        && manual.frames[1].leadingSkip == 17 && automatic.frames.size() == 3,
        "A wholly skipped first block was not preserved/manual or discarded/default as authored.");
    check(automatic.frames.front().samples.size() == 79 && automatic.frames.front().samples.front() == pcmMarker(113)
        && manual.frames[1].samples[17] == pcmMarker(113),
        "Independent sample identities do not identify the second block's first usable sample.");
    const auto report = take(media::collectStartEvidence(sourceFor(path)), "collect whole-frame skip evidence");
    const auto& evidence = onlyStream(report);
    check(evidence.state == media::StreamStartState::Observed && evidence.decodedFrames == 2
        && evidence.leadingSamplesDiscarded == 113 && evidence.skipSamplesDeclared == 113
        && evidence.sampleOffset == 17 && evidence.validSamplesInFirstFrame == 79,
        "Whole-frame skip was dropped, applied twice, or confused with the final frame's sample offset.");
    check(evidence.rawFrameTimestamp == Timestamp{1002, {1, 1000}}, "Raw timestamp should belong to the actual second decoded block.");
    sameTime(*report.commonCandidate, Timestamp{48113, {1, 48000}}, "Whole skipped frame was added to the next PTS a second time.");
}

void allSkippedTrueEof() {
    TestDirectory directory;
    const auto path = directory.path() / "fully skipped track.mkv";
    PcmStartSpec specification;
    specification.leadingSkips = {96, 96, 96, 96};
    writePcmStartFixture(path, specification);
    const auto independent = inspectPcmStartFixture(path, false);
    check(independent.drainedEof && independent.packets.size() == 4 && independent.frames.empty(),
        "Independent default decoding did not prove the all-discarded track is presentation-empty.");
    const auto report = take(media::collectStartEvidence(sourceFor(path)), "collect presentation-empty evidence");
    const auto& evidence = onlyStream(report);
    check(evidence.state == media::StreamStartState::EmptyAtEof && evidence.decodedFrames == 4
        && evidence.leadingSamplesDiscarded == 384 && report.allStreamsResolved && !report.commonCandidate
        && !evidence.rawFrameTimestamp && !evidence.firstPresentation,
        "Fully discarded input fabricated a first sample, origin or non-drained empty result.");
}

void endSkipAndUnverifiedCarry() {
    TestDirectory directory;
    const auto endingPath = directory.path() / "first block end padding.mkv";
    PcmStartSpec ending;
    ending.trailingSkips = {96};
    writePcmStartFixture(endingPath, ending);
    const auto independent = inspectPcmStartFixture(endingPath, false);
    check(independent.packets[0].trailingSkip == 96 && independent.frames.size() == 3
        && independent.frames.front().samples.front() == pcmMarker(96),
        "Independent end-discard fixture did not remove exactly its first silent block.");
    const auto resolved = take(media::collectStartEvidence(sourceFor(endingPath)), "collect whole trailing-discard evidence");
    check(onlyStream(resolved).state == media::StreamStartState::Observed
        && onlyStream(resolved).decodedFrames == 2 && onlyStream(resolved).sampleOffset == 0
        && onlyStream(resolved).leadingSamplesDiscarded == 0,
        "Trailing discard was treated as a leading time offset or as an actual first sample.");
    sameTime(*resolved.commonCandidate, Timestamp{1002, {1, 1000}}, "First valid block after trailing discard has the wrong PTS.");

    // This is an explicit unresolved-semantics input, not a claim that padding
    // extending beyond this single Matroska Block is a valid priming fixture.
    const auto carryPath = directory.path() / "unverified across-frame skip.mkv";
    PcmStartSpec carry;
    carry.leadingSkips = {97};
    writePcmStartFixture(carryPath, carry);
    const auto manual = inspectPcmStartFixture(carryPath, true);
    check(manual.frames.front().samples.size() == 96 && manual.frames.front().leadingSkip == 97,
        "Independent decoder did not expose the intended unresolved cross-frame skip instruction.");
    const auto unresolved = take(media::collectStartEvidence(sourceFor(carryPath)), "keep unverified skip carry unknown");
    check(onlyStream(unresolved).state == media::StreamStartState::Unknown
        && onlyStream(unresolved).skipSamplesDeclared == 97 && onlyStream(unresolved).rawFrameTimestamp.has_value()
        && !unresolved.allStreamsResolved && !unresolved.commonCandidate,
        "Unverified multi-frame skip semantics fabricated a first valid sample.");
}

void lacedPaddingRemainsUnknown() {
    TestDirectory directory;
    for (const auto padding : {96U, 17U}) {
        for (const bool beginning : {true, false}) {
            const auto path = directory.path() / (std::string{beginning ? "laced beginning " : "laced end "}
                + std::to_string(padding) + ".mkv");
            writeLacedPcmStartFixture(path, beginning ? padding : 0U, beginning ? 0U : padding);
            const auto before = fileBytes(path);
            const auto manual = inspectPcmStartFixture(path, true);
            const auto automatic = inspectPcmStartFixture(path, false);
            check(manual.drainedEof && manual.packets.size() == 2 && manual.frames.size() == 2
                && manual.packets[0].position >= 0 && manual.packets[0].position == manual.packets[1].position
                && manual.packets[0].pts == 1000 && manual.packets[1].pts == 1002,
                "Independent demux did not preserve the two fixed laces' shared Block position and distinct sample times.");
            for (std::size_t i = 0; i < 2; ++i) {
                check(manual.frames[i].samples.size() == 96
                    && manual.packets[i].leadingSkip == (beginning ? padding : 0U)
                    && manual.frames[i].leadingSkip == (beginning ? padding : 0U)
                    && manual.packets[i].trailingSkip == (beginning ? 0U : padding)
                    && manual.frames[i].trailingSkip == (beginning ? 0U : padding),
                    "This dependency build no longer repeats Block padding on both lace packets/frames; reassess the regression.");
                for (std::uint32_t j = 0; j < 96; ++j) {
                    const auto absolute = static_cast<std::uint32_t>(i) * 96U + j;
                    const bool paddingSample = beginning ? absolute < padding : absolute >= 192U - padding;
                    check(manual.frames[i].samples[j] == (paddingSample ? 0 : pcmMarker(absolute)),
                        "Laced PCM payload lost the independent sample authoring truth.");
                }
            }
            if (padding == 96) {
                check(automatic.frames.empty(),
                    "The actual FFmpeg decoder no longer reproduces double whole-lace discard; reassess this fixture.");
            } else {
                check(automatic.frames.size() == 2 && automatic.frames[0].samples.size() == 79
                    && automatic.frames[1].samples.size() == 79,
                    "The default decoder no longer reproduces duplicated partial-lace padding; reassess this fixture.");
            }
            const auto report = take(media::collectStartEvidence(sourceFor(path)), "retain laced-padding uncertainty");
            check(onlyStream(report).state == media::StreamStartState::Unknown && !report.allStreamsResolved
                && !report.commonCandidate && !onlyStream(report).firstPresentation
                && !onlyStream(report).reason.empty(),
                "Repeated per-lace padding fabricated an observed first sample or a presentation-empty stream.");
            check(fileBytes(path) == before, "Lace-aware evidence pre-read modified the source.");
        }
    }
    const auto controlPath = directory.path() / "laced no-padding control.mkv";
    writeLacedPcmStartFixture(controlPath, 0, 0);
    const auto control = take(media::collectStartEvidence(sourceFor(controlPath)), "accept an unpadded first lace");
    check(onlyStream(control).state == media::StreamStartState::Observed && control.allStreamsResolved,
        "Padding uncertainty incorrectly rejected unpadded PCM first-sample evidence.");
    sameTime(*control.commonCandidate, Timestamp{1000, {1, 1000}}, "Unpadded first-lace evidence changed its authored start.");
}

void nanosecondTimeBase() {
    TestDirectory directory;
    const auto path = directory.path() / "nanosecond PCM exact offset.mkv";
    writeNanosecondPcmStartFixture(path);
    const auto before = fileBytes(path);
    const auto manual = inspectPcmStartFixture(path, true);
    check(manual.timeBaseNum == 1 && manual.timeBaseDen == 1000000000
        && manual.packets.size() == 1 && manual.frames.size() == 1
        && manual.packets[0].pts == 1000000000 && manual.frames[0].pts == 1000000000
        && manual.frames[0].leadingSkip == 17 && manual.frames[0].samples.size() == 192,
        "Independent inspection did not establish the authored single-Block nanosecond time base and skip.");
    for (std::uint32_t sample = 0; sample < 192; ++sample) {
        check(manual.frames[0].samples[sample] == (sample < 17 ? 0 : pcmMarker(sample)),
            "Nanosecond container reconstruction changed independent PCM sample truth.");
    }
    const auto report = take(media::collectStartEvidence(sourceFor(path)), "collect exact nanosecond PCM start");
    check(report.allStreamsResolved && onlyStream(report).state == media::StreamStartState::Observed
        && onlyStream(report).rawFrameTimestamp == Timestamp{1000000000, {1, 1000000000}}
        && onlyStream(report).sampleOffset == 17 && onlyStream(report).validSamplesInFirstFrame == 175,
        "Reducible fine-timebase PTS was falsely rejected or replaced by a rounded/raw-modified timestamp.");
    sameTime(*report.commonCandidate, Timestamp{48017, {1, 48000}}, "Fine time base plus sample offset lost exact rational addition.");
    check(fileBytes(path) == before, "Nanosecond pre-read modified the source.");
}

void allOrdinaryStreamsAndSelection() {
    TestDirectory directory;
    const auto fixture = writeMultiStreamFixture(directory.path() / "all ordinary streams.mkv");
    const auto before = fileBytes(fixture.path);
    const std::array<std::int64_t, 4> expectedStarts{1000, 1100, 1500, 1750};
    for (const auto selected : {fixture.firstVideo, fixture.secondVideo}) {
        media::StartEvidenceOptions options;
        options.reader.videoStreamIndex = selected;
        const auto report = take(media::collectStartEvidence(sourceFor(fixture.path), options), "inspect all ordinary stream starts");
        check(report.sourceSnapshot.streams.size() == 6 && report.sourceSnapshot.defaultVideoStream == selected
            && report.streams.size() == 4 && report.allStreamsResolved && report.commonCandidate.has_value(),
            "Default/selected video narrowed the A/V evidence inventory or included subtitles/attachments.");
        for (std::size_t i = 0; i < expectedStarts.size(); ++i) {
            check(report.streams[i].streamIndex == static_cast<std::int32_t>(i)
                && report.streams[i].state == media::StreamStartState::Observed,
                "An ordinary audio/video stream was skipped or lost its native stream index.");
            sameTime(*report.streams[i].firstPresentation, Timestamp{expectedStarts[i], {1, 1000}},
                "A stream's first decoded timestamp differs from its independent authoring offset.");
        }
        sameTime(*report.commonCandidate, Timestamp{1000, {1, 1000}}, "Selected video changed the common observed candidate.");
    }
    check(fileBytes(fixture.path) == before, "Repeated independent stream scans modified the multistream source.");
}

void videoAndCover() {
    TestDirectory directory;
    for (const auto codec : {FixtureCodec::Ffv1Bgr, FixtureCodec::Mpeg4Yuv}) {
        FixtureSpec specification;
        specification.codec = codec;
        specification.width = 64;
        specification.height = 48;
        const auto fixture = writeFixture(directory.path() / (codec == FixtureCodec::Ffv1Bgr ? "ffv1.mkv" : "bframes.mp4"), specification);
        const auto report = take(media::collectStartEvidence(sourceFor(fixture.path)), "collect actual first video frame");
        const auto& evidence = onlyStream(report);
        check(evidence.state == media::StreamStartState::Observed && evidence.type == media::MediaType::Video
            && evidence.originalPts == fixture.expectedPts.front() && evidence.sampleOffset == 0
            && evidence.sampleRate == 0 && evidence.decodedFrames == 1,
            "Video evidence used compressed packet order or an audio offset instead of the first displayed frame.");
        sameTime(*report.commonCandidate, Timestamp{2000, {1, 1000}}, "First video presentation differs from authored PTS.");
    }
    const auto cover = writeCoverFixture(directory.path() / "attached cover.mp4");
    const auto report = take(media::collectStartEvidence(sourceFor(cover.path)), "collect starts excluding cover picture");
    check(report.sourceSnapshot.streams.size() == 2 && report.streams.size() == 1
        && report.streams[0].streamIndex == 0 && report.allStreamsResolved,
        "Attached picture incorrectly participated as an ordinary video start.");
}

void partialBudgets() {
    TestDirectory directory;
    const auto path = directory.path() / "budget PCM.mkv";
    writePcmStartFixture(path);
    const auto before = fileBytes(path);
    for (const int which : {0, 1, 2}) {
        media::StartEvidenceOptions options;
        if (which == 0) {
            options.budget.maxPackets = 0;
        } else if (which == 1) {
            options.budget.maxPacketBytes = 1;
        } else {
            options.budget.maxDecodedFrames = 0;
        }
        const auto report = take(media::collectStartEvidence(sourceFor(path), options), "stop at pre-read work budget");
        check(report.budgetExhausted && !report.allStreamsResolved && !report.commonCandidate
            && onlyStream(report).state == media::StreamStartState::BudgetExhausted,
            "Exhausted work budget was silently declared complete or presentation-empty.");
        check(report.packetsRead <= options.budget.maxPackets && report.packetBytesAdmitted <= options.budget.maxPacketBytes
            && report.decodedFrames <= options.budget.maxDecodedFrames, "Reported work admissions exceeded configured budgets.");
    }
    media::StartEvidenceOptions options;
    options.budget.maxOrdinaryStreams = 0;
    expectError(media::collectStartEvidence(sourceFor(path), options), ErrorCode::ResourceExhausted,
        "refuse an evidence inventory beyond its record budget");
    options = {};
    options.budget.maxDecodedFrameBytes = 1;
    expectError(media::collectStartEvidence(sourceFor(path), options), ErrorCode::ResourceExhausted,
        "bound retained decoded-frame buffers");
    options.budget.maxDecodedFrameBytes = 0;
    expectError(media::collectStartEvidence(sourceFor(path), options), ErrorCode::ResourceExhausted,
        "zero observed-frame buffer budget fails on an actual frame");
    options = {};
    options.reader.maxFrameBytes = 1;
    const auto independentBudget = take(media::collectStartEvidence(sourceFor(path), options), "keep PCM evidence budget independent of BGR output");
    check(independentBudget.allStreamsResolved && onlyStream(independentBudget).state == media::StreamStartState::Observed,
        "A BGR-only output budget incorrectly restricted an audio evidence frame.");
    const auto video = writeFixture(directory.path() / "independent native frame budget.mkv");
    const auto nativeVideo = take(media::collectStartEvidence(sourceFor(video.path), options), "keep FFV1 evidence independent of BGR output");
    check(nativeVideo.allStreamsResolved && onlyStream(nativeVideo).state == media::StreamStartState::Observed,
        "A BGR-only output budget incorrectly restricted a native video evidence frame.");
    const auto multi = writeMultiStreamFixture(directory.path() / "aggregate budget.mkv");
    options = {};
    options.budget.maxDecodedFrames = 1;
    const auto partial = take(media::collectStartEvidence(sourceFor(multi.path), options), "preserve one stream of partial evidence");
    check(partial.streams.size() == 4 && partial.streams[0].state == media::StreamStartState::Observed
        && partial.streams[1].state == media::StreamStartState::BudgetExhausted
        && partial.streams[2].state == media::StreamStartState::BudgetExhausted
        && partial.streams[3].state == media::StreamStartState::BudgetExhausted
        && partial.decodedFrames == 1 && !partial.commonCandidate,
        "An exhausted aggregate budget discarded accepted evidence or omitted unexamined audio streams.");
    check(fileBytes(path) == before, "Budget exhaustion altered source bytes.");
}

void unsupportedAndUnresolvedPadding() {
    TestDirectory directory;
    PcmStartSpec unsupported;
    unsupported.pcm24 = true;
    const auto unsupportedPath = directory.path() / "unvalidated PCM24.mkv";
    writePcmStartFixture(unsupportedPath, unsupported);
    const auto unsupportedReport = take(media::collectStartEvidence(sourceFor(unsupportedPath)), "retain unsupported audio reason");
    check(onlyStream(unsupportedReport).state == media::StreamStartState::Unsupported
        && !unsupportedReport.allStreamsResolved && !unsupportedReport.commonCandidate
        && !onlyStream(unsupportedReport).reason.empty() && unsupportedReport.decodedFrames == 0,
        "An unsupported audio codec was omitted or upgraded into a common origin.");
    PcmStartSpec padding;
    padding.initialPadding = 48;
    const auto paddingPath = directory.path() / "unresolved initial padding.mkv";
    writePcmStartFixture(paddingPath, padding);
    const auto independent = inspectPcmStartFixture(paddingPath, true);
    check(independent.initialPadding == 48 && independent.packets[0].leadingSkip == 0
        && independent.frames[0].leadingSkip == 0 && independent.frames[0].samples.size() == 96,
        "CodecDelay fixture does not establish a real unaccounted-for padding hint.");
    const auto report = take(media::collectStartEvidence(sourceFor(paddingPath)), "retain unresolved initial padding evidence");
    check(onlyStream(report).state == media::StreamStartState::Unknown && !report.allStreamsResolved
        && !report.commonCandidate && onlyStream(report).initialPaddingHint == 48
        && onlyStream(report).sampleOffset == 0 && onlyStream(report).leadingSamplesDiscarded == 0,
        "Unverified initial_padding was blindly added or ignored to fabricate a trusted first sample.");
}

void cancellationAndMalformedInput() {
    TestDirectory directory;
    const auto path = directory.path() / "source PCM.mkv";
    writePcmStartFixture(path);
    const auto before = fileBytes(path);
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(media::collectStartEvidence(sourceFor(path), {}, cancellation.get_token()), ErrorCode::Cancelled,
        "cancel before independent stream pre-read");
    media::StartEvidenceOptions invalid;
    invalid.reader.decoderThreads = 0;
    expectError(media::collectStartEvidence(sourceFor(path), invalid), ErrorCode::InvalidArgument,
        "reject invalid evidence reader options");
    const auto cut = directory.path() / "finite truncated PCM.mkv";
    {
        std::ofstream output{cut, std::ios::binary};
        check(output.is_open(), "Cannot create a deterministic truncation fixture.");
        output.write(reinterpret_cast<const char*>(before.data()), static_cast<std::streamsize>(before.size() - 1U));
        check(static_cast<bool>(output), "Cannot finish the deterministic truncation fixture.");
    }
    expectError(media::collectStartEvidence(sourceFor(cut)), ErrorCode::DecodeError,
        "retain native container-boundary failure instead of empty EOF");
    expectError(media::collectStartEvidence(sourceFor(directory.path() / "missing.mkv")), ErrorCode::IoError,
        "retain native missing-input error");
    check(fileBytes(path) == before, "Failed or cancelled evidence collection modified the original input.");
}

} // namespace

int main() {
    TestRun tests;
    tests.group("PCM raw sample origin without priming", pcmWithoutPriming);
    tests.group("fractional sample skip without millisecond rounding", fractionalLeadingSkip);
    tests.group("whole discarded block then partial skip without double count", wholeFrameThenPartialSkip);
    tests.group("all-discarded audio requires true drained EOF", allSkippedTrueEof);
    tests.group("whole end-discard and unverified multi-frame skip", endSkipAndUnverifiedCarry);
    tests.group("real laced PCM padding is unresolved instead of double discarded", lacedPaddingRemainsUnknown);
    tests.group("nanosecond raw time plus sample offset reduces exactly", nanosecondTimeBase);
    tests.group("all ordinary A/V streams independent of video selection", allOrdinaryStreamsAndSelection);
    tests.group("first FFV1/MPEG4 display and attached-picture exclusion", videoAndCover);
    tests.group("aggregate work/metadata/frame budgets preserve partial evidence", partialBudgets);
    tests.group("unsupported codec and unresolved initial padding stay unverified", unsupportedAndUnresolvedPadding);
    tests.group("cancellation and malformed input never become empty success", cancellationAndMalformedInput);
    return tests.finish();
}
