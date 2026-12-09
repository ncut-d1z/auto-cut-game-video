#include "acgv/media/frame_locator.hpp"
#include "acgv/media/indexed_reader.hpp"
#include "acgv/media/start_evidence.hpp"
#include "end_boundary_fixture.hpp"
#include "fixture.hpp"
#include "matroska_timing.hpp"
#include "metadata_fixture.hpp"
#include "test_support.hpp"

#include <array>
#include <cstdio>
#include <fstream>
#include <limits>
#include <memory>
#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

void sameTime(Timestamp actual, Timestamp expected) {
    check(take(compareTimestamps(actual, expected), "compare exact boundary") == 0,
        "A verified boundary lost the exact raw source time.");
}

FrameIndex drain(media::IndexedVideoReader& reader) {
    FrameIndex count = reader.index().count();
    for (;;) {
        auto outcome = take(reader.readNext(), "drain real video to EOF");
        if (const auto* eof = std::get_if<media::EndOfStream>(&outcome)) {
            check(eof->decodedFrames == count && reader.index().count() == count,
                "True EOF disagrees with the accepted frame count.");
            check(reader.index().completion() == media::IndexCompletion::Complete,
                "Decoder EOF did not complete the index.");
            return count;
        }
        const auto& frame = std::get<media::BgrFrame>(outcome);
        check(frame.key.displayIndex == count, "Decode changed the global frame sequence.");
        ++count;
    }
}

void explicitDurationAndProvenance() {
    TestDirectory directory;
    const auto fixture = writeEndBoundaryFixture(directory.path() / u8"\u672b\u5e27 duration.mkv");
    const auto original = fileBytes(fixture.path);
    const auto raw = inspectEndBoundaryContainer(fixture.path);
    const auto direct = inspectEndBoundaryFfmpeg(fixture);
    check(raw.finiteSegment && raw.trackNumber == 9 && raw.blocks.size() == 6
        && raw.blocks.back().durationTicks == 75 && raw.defaultDurationNs == 40'000'000,
        "The authored explicit duration is missing or was replaced by the default.");
    check(direct.demuxEof && direct.drainedEof && direct.sourceBytesUnchanged && direct.codedPayloadsMatch
        && direct.frames.size() == 6, "Independent C API inspection did not establish the real complete input.");
    for (const auto& frame : direct.frames) check(frame.allPixelsMatchAuthoringTruth && !frame.corrupt,
        "Authored tail fixture contains a changed or corrupt picture.");
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open explicit-duration video");
    check(drain(*reader) == 6, "The final boundary fixture changed its real frame count.");
    const auto before = take(reader->index().record(5), "unverified final record");
    check(!before.endExclusive && !reader->index().verifiedVideoEnd(), "Ordinary EOF silently certified a duration hint.");
    const auto bytes = reader->index().allocatedBytes();
    const auto origin = reader->index().origin().origin();
    const auto end = take(reader->verifyEndOfMedia(), "verify explicit raw final duration");
    check(end.sourceId == reader->info().sourceId && end.streamIndex == 0
        && end.timelineRevision.value == 7 && end.endExclusiveIndex == 6,
        "Final boundary is not bound to the exact selected source/stream/revision/count.");
    check(end.evidence.rawTrackNumber == 9 && end.evidence.rawBlockOffset > 0
        && end.evidence.basis == media::VideoEndBasis::ExplicitMatroskaBlockDuration,
        "Raw TrackNumber or explicit-duration provenance was replaced with an inferred stream mapping.");
    sameTime(end.evidence.lastFrameStart, Timestamp{1200, {1, 1000}});
    sameTime(end.evidence.explicitDuration, Timestamp{75, {1, 1000}});
    sameTime(end.evidence.endExclusive, Timestamp{1275, {1, 1000}});
    const auto after = take(reader->index().record(5), "verified final record");
    check(after.endExclusive == end.evidence.endExclusive && after.originalPts == before.originalPts
        && after.bestEffortPts == before.bestEffortPts && after.durationHint == before.durationHint,
        "Tail adoption rewrote raw frame evidence instead of its final boundary.");
    check(reader->index().origin().state() == media::OriginState::Provisional
        && reader->index().origin().origin() == origin && reader->index().allocatedBytes() == bytes,
        "Video-tail verification changed the common origin or allocated index records.");
    const auto repeated = take(reader->verifyEndOfMedia(), "revalidate explicit final boundary");
    check(repeated.evidence == end.evidence && fileBytes(fixture.path) == original,
        "Repeated verification changed the source or its final evidence.");
}

void exactCeilIncludesVerifiedEnd() {
    TestDirectory directory;
    const auto fixture = writeEndBoundaryFixture(directory.path() / "ceil boundaries.mkv");
    auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open ceil source");
    drain(*reader);
    expectError(media::boundaryAtOrAfter(reader->index(), Timestamp{1275, {1, 1000}}),
        ErrorCode::TimestampUnreliable, "EOF boundary before verification");
    take(reader->verifyEndOfMedia(), "confirm ceil tail");
    for (const auto& [ticks, expected] : std::array<std::pair<std::int64_t, FrameIndex>, 4>{{{-10, 0}, {1000, 0}, {1001, 1}, {1200, 5}}}) {
        const auto boundary = take(media::boundaryAtOrAfter(reader->index(), Timestamp{ticks, {1, 1000}}), "ceil frame boundary");
        check(std::holds_alternative<FrameKey>(boundary)
            && std::get<FrameKey>(boundary).displayIndex == expected,
            "An actual frame start was replaced with EOF or the wrong ceil frame.");
    }
    for (const auto request : {Timestamp{1'200'000'001, {1, 1'000'000'000}}, Timestamp{1260, {1, 1000}}, Timestamp{51, {1, 40}}}) {
        const auto boundary = take(media::boundaryAtOrAfter(reader->index(), request), "ceil to verified EndOfMedia");
        check(std::holds_alternative<media::EndOfMedia>(boundary), "Final half-open edge was fabricated as a decodable frame.");
        const auto& end = std::get<media::EndOfMedia>(boundary);
        check(end.endExclusiveIndex == 6 && end.timelineRevision.value == 7, "EOF lost its one-past-last identity.");
        sameTime(end.evidence.endExclusive, Timestamp{1275, {1, 1000}});
    }
    expectError(media::boundaryAtOrAfter(reader->index(), Timestamp{1'275'000'001, {1, 1'000'000'000}}),
        ErrorCode::InvalidArgument, "request one nanosecond beyond verified end");
    expectError(media::boundaryAtOrAfter(reader->index(), Timestamp{0, {1, 0}}),
        ErrorCode::InvalidArgument, "invalid boundary time base");
    expectError(media::frameAtOrAfter(reader->index(), Timestamp{1275, {1, 1000}}),
        ErrorCode::TimestampUnreliable, "frame-only lookup must not return an EOF frame");
}

void vfrAndNanosecondDurations() {
    TestDirectory directory;
    EndBoundarySpec vfr;
    vfr.ptsTicks = {1000, 1033, 1090, 1117, 1183, 1200};
    EndBoundarySpec nanoseconds;
    nanoseconds.timestampScaleNs = 1;
    nanoseconds.ptsTicks = {1'000'000'000, 1'033'333'333, 1'090'000'001, 1'117'000'003, 1'183'000'005, 1'200'000'007};
    nanoseconds.lastBlockDurationTicks = 75'000'003;
    nanoseconds.segmentDurationTicks.reset();
    std::size_t caseNumber = 0;
    for (const auto& spec : {vfr, nanoseconds}) {
        const auto fixture = writeEndBoundaryFixture(directory.path() / ("exact-" + std::to_string(caseNumber++) + ".mkv"), spec);
        const auto direct = inspectEndBoundaryFfmpeg(fixture);
        check(direct.frames.size() == 6 && direct.sourceBytesUnchanged && direct.codedPayloadsMatch,
            "Independent exact-time fixture decode failed.");
        auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open exact-time source");
        drain(*reader);
        const auto end = take(reader->verifyEndOfMedia(), "verify exact VFR/nanosecond tail");
        const auto base = take(makeTimeBase(static_cast<std::int32_t>(spec.timestampScaleNs), 1'000'000'000), "authored time base");
        sameTime(end.evidence.endExclusive, Timestamp{spec.ptsTicks.back() + static_cast<std::int64_t>(*spec.lastBlockDurationTicks), base});
        for (FrameIndex i = 0; i < 5; ++i) {
            const auto frame = take(reader->index().record(i), "inspect VFR adjacent end");
            check(frame.endExclusive.has_value(), "A reliable immediate next-frame boundary disappeared.");
            sameTime(*frame.endExclusive, Timestamp{spec.ptsTicks[static_cast<std::size_t>(i + 1)], base});
        }
    }
}

void hintsCannotCertifyEnd() {
    TestDirectory directory;
    std::size_t caseNumber = 0;
    for (const auto duration : {std::optional<std::uint64_t>{}, std::optional<std::uint64_t>{0}}) {
        EndBoundarySpec spec;
        spec.lastBlockDurationTicks = duration;
        const auto fixture = writeEndBoundaryFixture(directory.path() / ("hint-" + std::to_string(caseNumber++) + ".mkv"), spec);
        const auto raw = inspectEndBoundaryContainer(fixture.path);
        const auto direct = inspectEndBoundaryFfmpeg(fixture);
        check(raw.blocks.back().durationTicks == duration && raw.defaultDurationNs == 40'000'000
            && direct.frames.size() == 6 && direct.frames.back().duration == 40,
            "The real fallback-duration counterexample was not authored/observed as expected.");
        auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open hint-only tail");
        drain(*reader);
        const auto last = take(reader->index().record(5), "positive hint record");
        check(last.durationHint.has_value() && last.durationHint->ticks > 0 && !last.endExclusive,
            "A positive FFmpeg duration hint was not retained separately from final evidence.");
        expectError(reader->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "no positive explicit final BlockDuration");
        check(!reader->index().verifiedVideoEnd() && !take(reader->index().record(5), "rejected hint tail").endExclusive,
            "Unknown explicit duration mutated the final boundary.");
    }
}

void ambiguousOrOverflowingTimingIsRejected() {
    TestDirectory directory;
    std::vector<EndBoundarySpec> cases(7);
    cases[0].lastBlockDurationTicks = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    cases[1].lastBlockDurationTicks = std::numeric_limits<std::uint64_t>::max();
    cases[2].laceLastTwo = true;
    cases[2].lastBlockDurationTicks = 115;
    cases[3].ptsTicks[2] = 900;
    cases[4].ptsTicks = {-40, 0, 40, 80, 120, 160};
    cases[5].timestampAfterBlocks = true;
    cases[6].firstBlockDurationTicks = 1000;
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const auto fixture = writeEndBoundaryFixture(directory.path() / ("unsupported-timing-" + std::to_string(i) + ".mkv"), cases[i]);
        const auto original = fileBytes(fixture.path);
        const auto direct = inspectEndBoundaryFfmpeg(fixture);
        check(direct.frames.size() == 6 && direct.demuxEof && direct.drainedEof && direct.codedPayloadsMatch,
            "Timing negative fixture did not preserve all actual FFV1 pictures.");
        auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open actual ambiguous timing");
        check(drain(*reader) == 6, "Timing limitation was incorrectly handled by dropping decoded pictures.");
        expectError(reader->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "ambiguous or overflowing raw tail");
        check(!reader->index().verifiedVideoEnd() && !take(reader->index().record(5), "unknown ambiguous tail").endExclusive
            && fileBytes(fixture.path) == original, "Rejected timing changed accepted metadata or input bytes.");
    }
}

void incompleteAndCancelledScansStayUnverified() {
    TestDirectory directory;
    const auto fixture = writeEndBoundaryFixture(directory.path() / "incomplete and cancel.mkv");
    const auto source = sourceFor(fixture.path);
    auto reader = take(media::IndexedVideoReader::open(source), "open pending EOF source");
    expectError(reader->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "verification before reading");
    for (int i = 0; i < 6; ++i) check(std::holds_alternative<media::BgrFrame>(take(reader->readNext(), "read last real frame")), "Expected an actual frame.");
    expectError(reader->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "last frame received without true EOF/drain");
    check(reader->index().completion() == media::IndexCompletion::Building, "Failed tail verification completed an undrained reader.");
    drain(*reader);
    std::stop_source cancelled;
    cancelled.request_stop();
    expectError(reader->verifyEndOfMedia(cancelled.get_token()), ErrorCode::Cancelled, "cancel final audit before native IO");
    check(!reader->index().verifiedVideoEnd(), "Cancelled audit installed final evidence.");
    const auto verified = take(reader->verifyEndOfMedia(), "retry independent audit after cancellation");
    expectError(reader->verifyEndOfMedia(cancelled.get_token()), ErrorCode::Cancelled, "cached evidence cannot bypass cancellation");
    check(reader->index().verifiedVideoEnd() == verified.evidence, "Cancelled repeat changed accepted historical evidence.");
    media::IndexBudget limit;
    limit.maxRecords = 2;
    auto limited = take(media::IndexedVideoReader::open(source, {}, limit), "open bounded index");
    take(limited->readNext(), "read limited first");
    take(limited->readNext(), "read limited second");
    expectError(limited->readNext(), ErrorCode::ResourceExhausted, "index budget termination");
    expectError(limited->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "failed accepted prefix cannot certify EOF");
    check(limited->index().count() == 2 && !limited->index().verifiedVideoEnd(), "Tail verification rewrote a failed prefix.");
}

void sourceChangeCannotReuseEvidence() {
    TestDirectory directory;
    for (const bool certifyFirst : {false, true}) {
        const auto fixture = writeEndBoundaryFixture(directory.path() / (certifyFirst ? "cached change.mkv" : "uncached change.mkv"));
        auto reader = take(media::IndexedVideoReader::open(sourceFor(fixture.path)), "open source mutation case");
        drain(*reader);
        if (certifyFirst) take(reader->verifyEndOfMedia(), "capture historical tail");
        const auto historical = reader->index().verifiedVideoEnd();
        { std::ofstream append{fixture.path, std::ios::binary | std::ios::app}; append.put('\0'); check(static_cast<bool>(append), "Test mutation failed."); }
        expectError(reader->verifyEndOfMedia(), ErrorCode::Conflict, "changed source cannot certify or reuse tail");
        check(reader->index().verifiedVideoEnd() == historical && reader->index().count() == 6,
            "A failed source validation relabelled accepted historical index metadata.");
    }
}

void newRevisionRequiresNewTailEvidence() {
    TestDirectory directory;
    const auto fixture = writeEndBoundaryFixture(directory.path() / "revision tail.mkv");
    const auto source = sourceFor(fixture.path);
    const auto starts = take(media::collectStartEvidenceSnapshot(source), "collect real revision-bound starts");
    auto old = take(media::IndexedVideoReader::open(source), "open old tail reader");
    drain(*old);
    const auto oldEnd = take(old->verifyEndOfMedia(), "verify old revision tail");
    auto fresh = take(old->reopenWithDecodedOrigin(starts, {8}), "new origin revision");
    check(fresh->index().count() == 0 && !fresh->index().verifiedVideoEnd()
        && old->index().verifiedVideoEnd() == oldEnd.evidence, "A new revision reused or erased historical tail evidence.");
    expectError(fresh->verifyEndOfMedia(), ErrorCode::TimestampUnreliable, "new empty revision has no EOF");
    drain(*fresh);
    check(!fresh->index().verifiedVideoEnd(), "Ordinary new-revision EOF inherited old tail proof.");
    const auto freshEnd = take(fresh->verifyEndOfMedia(), "independently audit new revision");
    check(freshEnd.timelineRevision.value == 8 && freshEnd.evidence == oldEnd.evidence
        && fresh->index().origin().state() == media::OriginState::ObservedFirstPresentation,
        "A video-tail audit changed the new reference state or its revision.");
    auto displayCopy = freshEnd;
    displayCopy.evidence.endExclusive.ticks = -999;
    check(fresh->index().verifiedVideoEnd() == freshEnd.evidence,
        "Editing a public boundary DTO changed the index's retained evidence.");
}

void unsupportedCodecsAndMultipleVideoStayUnknown() {
    TestDirectory directory;
    FixtureSpec mpeg;
    mpeg.codec = FixtureCodec::Mpeg4Yuv;
    mpeg.width = 64;
    mpeg.height = 48;
    const auto mp4 = writeFixture(directory.path() / "unsupported mp4.mp4", mpeg);
    auto reader = take(media::IndexedVideoReader::open(sourceFor(mp4.path)), "open ordinary MPEG4");
    drain(*reader);
    expectError(reader->verifyEndOfMedia(), ErrorCode::Unsupported, "MPEG4 final-duration policy remains unsupported");
    const auto multiple = writeMultiStreamFixture(directory.path() / "two videos.mkv");
    reader = take(media::IndexedVideoReader::open(sourceFor(multiple.path)), "open selected video among multiple tracks");
    drain(*reader);
    expectError(reader->verifyEndOfMedia(), ErrorCode::Unsupported, "ambiguous raw video selection is not index-plus-one");
    check(!reader->index().verifiedVideoEnd(), "Unsupported stream inventory acquired final evidence.");
}

struct FileCloser { void operator()(std::FILE* file) const noexcept { if (file) std::fclose(file); } };

void borrowedPositionAndCallbackFailures() {
    TestDirectory directory;
    const auto fixture = writeEndBoundaryFixture(directory.path() / "borrowed native file.mkv");
#ifdef _WIN32
    std::unique_ptr<std::FILE, FileCloser> file{_wfopen(fixture.path.c_str(), L"rb")};
#else
    std::unique_ptr<std::FILE, FileCloser> file{std::fopen(fixture.path.c_str(), "rb")};
#endif
    check(file != nullptr && std::fseek(file.get(), 5, SEEK_SET) == 0, "Cannot prepare a borrowed native file.");
    const auto size = std::filesystem::file_size(fixture.path);
    std::uint64_t count = 0;
    const auto report = take(media::detail::inspectMatroskaVideoTail(file.get(), size,
        [&](const media::detail::MatroskaVideoBlockTiming& block) -> Status {
            check(block.ordinal == count && block.trackNumber == 9 && block.unlaced,
                "Native streaming traversal lost Block order or TrackNumber.");
            ++count;
            return success();
        }), "inspect native video tail");
    check(report.qualified && report.videoBlockCount == 6 && count == 6 && std::ftell(file.get()) == 5,
        "Successful raw traversal changed borrowed FILE position or lost a Block.");
    expectError(media::detail::inspectMatroskaVideoTail(file.get(), size,
        [](const media::detail::MatroskaVideoBlockTiming&) -> Status { return makeError(ErrorCode::Conflict, "test visitor rejection"); }),
        ErrorCode::Conflict, "visitor failure propagates");
    check(std::ftell(file.get()) == 5, "Failed visitor changed borrowed FILE position.");
    std::stop_source cancellation;
    expectError(media::detail::inspectMatroskaVideoTail(file.get(), size,
        [&](const media::detail::MatroskaVideoBlockTiming&) -> Status { cancellation.request_stop(); return success(); }, cancellation.get_token()),
        ErrorCode::Cancelled, "in-progress raw traversal cancellation");
    check(std::ftell(file.get()) == 5, "Cancelled traversal changed borrowed FILE position.");
}

} // namespace

int main() {
    TestRun run;
    run.group("explicit final duration and native provenance", explicitDurationAndProvenance);
    run.group("exact ceil distinguishes frame starts and verified EOF", exactCeilIncludesVerifiedEnd);
    run.group("VFR and nanosecond final durations remain exact", vfrAndNanosecondDurations);
    run.group("positive inferred duration never certifies EOF", hintsCannotCertifyEnd);
    run.group("ambiguous, overlapping and overflowing raw timing", ambiguousOrOverflowingTimingIsRejected);
    run.group("incomplete, failed and cancelled scans", incompleteAndCancelledScansStayUnverified);
    run.group("source change rejects cached and uncached evidence", sourceChangeCannotReuseEvidence);
    run.group("new revision requires independent tail audit", newRevisionRequiresNewTailEvidence);
    run.group("unsupported codecs and multiple video tracks", unsupportedCodecsAndMultipleVideoStayUnknown);
    run.group("borrowed FILE and callback failure isolation", borrowedPositionAndCallbackFailures);
    return run.finish();
}
