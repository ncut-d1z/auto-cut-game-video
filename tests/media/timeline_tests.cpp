#include "metadata_fixture.hpp"
#include "test_support.hpp"
#include "acgv/media/timeline.hpp"

#include <array>
#include <limits>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

SourceId sourceId(const char* value = "timeline-source") {
    return take(SourceId::parse(value), "parse timeline source ID");
}

media::StreamInfo stream(std::int32_t index, media::MediaType type, std::optional<std::int64_t> start = {},
                         std::optional<Rational> timeBase = Rational{1, 1000}) {
    return {index, type, "synthetic", timeBase, start, {}, {}, {}, 0, 0, 0, 0, false, 0};
}

media::MediaInfo metadata(std::vector<media::StreamInfo> streams, std::optional<Timestamp> containerStart = {}) {
    return {sourceId(), TimelineRevision{7}, 0, "synthetic", std::move(streams), {}, containerStart, {}};
}

media::TimelineOrigin origin(std::optional<Timestamp> value = Timestamp{0, {1, 1000}}) {
    return take(media::TimelineOrigin::fromMetadata(metadata({stream(0, media::MediaType::Video)}, value)),
        "construct metadata origin");
}

FrameKey key(FrameIndex index, std::optional<std::int64_t> original, std::optional<std::int64_t> best,
             TimestampQuality quality = TimestampQuality::Original, Rational base = {1, 1000}) {
    return {sourceId(), 0, TimelineRevision{7}, index, original, best, base, quality};
}

void accepted(Status status, const char* operation) {
    static_cast<void>(take(std::move(status), operation));
}

void allStreamOrigin() {
    auto info = metadata({stream(0, media::MediaType::Video, 2000), stream(1, media::MediaType::Video, 3000),
        stream(2, media::MediaType::Audio, 48000, Rational{1, 48000}),
        stream(3, media::MediaType::Audio, 96000, Rational{1, 48000}),
        stream(4, media::MediaType::Subtitle, -10000), stream(5, media::MediaType::Attachment, -20000),
        stream(6, media::MediaType::Video, -30000)}, Timestamp{3000000, {1, 1000000}});
    info.streams[6].attachedPicture = true;
    info.defaultVideoStream = 0;
    const auto first = take(media::TimelineOrigin::fromMetadata(info), "collect all A/V origin candidates");
    check(first.state() == media::OriginState::Provisional && first.origin() == Timestamp{48000, {1, 48000}},
          "Origin did not preserve the exact earliest ordinary audio/video hint.");
    check(first.basis() == media::OriginBasis::StreamStart && first.originStreamIndex() == 2,
          "Origin lost its candidate provenance.");
    check(first.candidateCount() == 5 && first.ordinaryAvStreamCount() == 4 && first.streamsWithoutStart() == 0,
          "Origin included subtitles/attachments/covers or omitted an ordinary A/V stream.");
    check(first.sourceId() == info.sourceId && first.revision() == info.timelineRevision,
          "Origin lost source/revision identity.");
    info.defaultVideoStream = 1;
    info.streams[0].disposition = 0;
    info.streams[1].disposition = 1;
    const auto changedSelection = take(media::TimelineOrigin::fromMetadata(info), "collect candidates after selected-stream change");
    check(changedSelection.origin() == first.origin() && changedSelection.candidateCount() == first.candidateCount(),
          "Changing video selection changed the common source origin.");
    const auto videoTime = take(first.relativeTime(Timestamp{2000, {1, 1000}}, {1, 1000}, Rounding::Exact), "relative video time");
    const auto audioTime = take(first.relativeTime(Timestamp{96000, {1, 48000}}, {1, 48000}, Rounding::Exact), "relative audio time");
    check(videoTime == Timestamp{1000, {1, 1000}} && audioTime == Timestamp{48000, {1, 48000}},
          "Streams were separately rebased rather than sharing the same exact origin.");
    info.streams[2].startPts = 0;
    check(first.origin() == Timestamp{48000, {1, 48000}}, "Origin did not own an immutable copy of its metadata evidence.");
}

void unknownAndRevisions() {
    auto info = metadata({stream(0, media::MediaType::Video), stream(1, media::MediaType::Audio, 0, std::nullopt)});
    const auto unknown = take(media::TimelineOrigin::fromMetadata(info), "construct unknown origin");
    check(unknown.state() == media::OriginState::Unknown && !unknown.origin() && !unknown.basis() &&
          !unknown.originStreamIndex() && unknown.candidateCount() == 0 && unknown.streamsWithoutStart() == 2,
          "Absent evidence was replaced with a zero or guessed origin.");
    expectError(unknown.relativeTime(Timestamp{1, {1, 1000}}, {1, 1000}, Rounding::Exact),
        ErrorCode::TimestampUnreliable, "reject relative time with unknown origin");
    info.containerStart = Timestamp{0, {1, 1000}};
    const auto zero = take(media::TimelineOrigin::fromMetadata(info), "preserve real zero origin");
    check(zero.state() == media::OriginState::Provisional && zero.origin() == Timestamp{0, {1, 1000}} &&
          zero.basis() == media::OriginBasis::ContainerStart, "Real zero was confused with missing metadata.");
    info.timelineRevision = TimelineRevision{8};
    info.containerStart = Timestamp{2, {1, 1}};
    const auto revised = take(zero.revisedFromMetadata(info, TimelineRevision{8}), "revise the common origin");
    check(revised.revision().value == 8 && revised.origin() == Timestamp{2, {1, 1}} &&
          zero.revision().value == 7 && zero.origin() == Timestamp{0, {1, 1000}},
          "Revising an origin changed the old immutable timeline.");
    expectError(zero.revisedFromMetadata(info, TimelineRevision{7}), ErrorCode::Conflict, "reject nonincreasing revision");
    expectError(zero.revisedFromMetadata(info, TimelineRevision{9}), ErrorCode::Conflict, "reject metadata/revision mismatch");
    info.sourceId = sourceId("another-source");
    expectError(zero.revisedFromMetadata(info, TimelineRevision{8}), ErrorCode::Conflict, "reject cross-source revision");
    auto invalid = metadata({stream(0, media::MediaType::Video, 0, Rational{0, 1})});
    expectError(media::TimelineOrigin::fromMetadata(invalid), ErrorCode::InvalidArgument, "reject present invalid stream time base");
    invalid = metadata({stream(0, media::MediaType::Video)}, Timestamp{0, {1, 0}});
    expectError(media::TimelineOrigin::fromMetadata(invalid), ErrorCode::InvalidArgument, "reject invalid container time base");
}

void singleRoundingRelativeTime() {
    const auto fractional = origin(Timestamp{3, {1, 5}});
    check(take(fractional.relativeTime(Timestamp{7, {1, 5}}, {1, 1}, Rounding::NearestAwayFromZero),
        "subtract before nearest rounding") == Timestamp{1, {1, 1}},
        "1.4 - 0.6 was independently rounded to 1 - 1 instead of rounding the exact 0.8 once.");
    const auto exact = origin(Timestamp{4, {1, 10}});
    check(take(exact.relativeTime(Timestamp{9, {1, 10}}, {1, 2}, Rounding::Exact), "exact cancellation of fractional operands")
          == Timestamp{1, {1, 2}}, "An exactly representable difference was rejected because each operand is fractional.");
    const auto negative = origin(Timestamp{9, {1, 10}});
    check(take(negative.relativeTime(Timestamp{1, {1, 10}}, {1, 1}, Rounding::Floor), "negative floor")
          == Timestamp{-1, {1, 1}}, "Negative relative time was clamped or rounded with the wrong direction.");
    check(take(negative.relativeTime(Timestamp{1, {1, 10}}, {1, 1}, Rounding::Ceil), "negative ceil")
          == Timestamp{0, {1, 1}}, "Negative ceil is not explicitly respected.");
    expectError(negative.relativeTime(Timestamp{1, {1, 10}}, {1, 1}, Rounding::Exact), ErrorCode::InvalidArgument,
        "reject quantization under exact rounding");
    const auto maximum = std::numeric_limits<std::int64_t>::max();
    const auto nearLimit = origin(Timestamp{maximum - 1, {1, 1}});
    check(take(nearLimit.relativeTime(Timestamp{maximum, {1, 1}}, {1, 2}, Rounding::Exact), "cancel large operands before rescaling")
          == Timestamp{2, {1, 2}}, "Intermediate operand scaling overflowed an otherwise representable difference.");
    expectError(exact.relativeTime(Timestamp{1, {0, 1}}, {1, 1}, Rounding::Exact), ErrorCode::InvalidArgument,
        "reject invalid raw timestamp time base");
    check(exact.state() == media::OriginState::Provisional, "A successful arithmetic conversion upgraded provisional evidence.");
}

void orderedIndexAndBoundaries() {
    auto index = take(media::FrameIndexStore::create(origin(std::nullopt), 0), "create sequential metadata index");
    check(index->count() == 0 && index->allocatedBytes() == 0 && index->completion() == media::IndexCompletion::Building,
          "An empty index has unexpected records, page allocation or completion state.");
    accepted(index->append(key(0, 1000, 1000), 2, Timestamp{999, {1, 1000}}), "append first frame");
    const auto retained = take(index->record(0), "retain first record value");
    check(!retained.endExclusive, "The first frame acquired an end before its successor existed.");
    accepted(index->append(key(1, 1041, 1041), 2), "append VFR successor");
    accepted(index->append(key(2, 1097, 1097), 3, Timestamp{999, {1, 1000}}), "append changed-format tail");
    const auto first = take(index->record(0), "read completed first interval");
    const auto second = take(index->record(1), "read completed second interval");
    const auto tail = take(index->record(2), "read pending tail");
    check(first.reliableStart == Timestamp{1000, {1, 1000}} && first.endExclusive == Timestamp{1041, {1, 1000}} &&
          second.endExclusive == Timestamp{1097, {1, 1000}}, "Half-open boundaries did not use the immediate reliable next start.");
    check(first.durationHint == Timestamp{999, {1, 1000}} && tail.formatEpoch == 3 && !tail.endExclusive,
          "Index discarded a raw hint/format epoch or promoted duration to a verified tail boundary.");
    check(!retained.endExclusive, "A previously returned value changed when another frame was appended.");
    const auto reconstructed = take(index->frameKey(1), "reconstruct indexed frame identity");
    check(sameTimeline(reconstructed, key(1, 1041, 1041)) && reconstructed.displayIndex == 1 &&
          reconstructed.originalPts == 1041 && reconstructed.bestEffortPts == 1041,
          "Indexed frame identity lost raw timestamps or timeline ownership.");
    expectError(index->finish(2), ErrorCode::Conflict, "reject wrong EOF frame count");
    check(index->completion() == media::IndexCompletion::Building, "Rejected EOF count changed completion state.");
    accepted(index->finish(3), "finish decoded coverage");
    check(index->completion() == media::IndexCompletion::Complete && !take(index->record(2), "tail after EOF").endExclusive,
          "Normal decoder EOF invented a trustworthy final frame boundary.");
    check(index->origin().state() == media::OriginState::Unknown, "Indexing guessed a common source origin from one selected video.");
    expectError(index->record(3), ErrorCode::InvalidArgument, "reject out-of-range record");
    expectError(index->frameKey(3), ErrorCode::InvalidArgument, "reject out-of-range frame key");
}

void indexTimestampAnomalies() {
    // These are pure metadata contract tests. Real duplicate/negative media is
    // tested separately; this group makes no real missing/reversed-PTS claim.
    auto index = take(media::FrameIndexStore::create(origin(), 0), "create anomaly index");
    accepted(index->append(key(0, 100, 100), 0), "append initial reliable time");
    accepted(index->append(key(1, 100, 100), 0), "append duplicate time");
    accepted(index->append(key(2, {}, {}, TimestampQuality::Unavailable), 0), "append unavailable time");
    accepted(index->append(key(3, 90, 90), 0), "append reversed time across missing frame");
    accepted(index->append(key(4, 95, 95), 0), "retain high-water comparison after reversal");
    accepted(index->append(key(5, 101, 102), 0), "append conflicting original/best-effort time");
    accepted(index->append(key(6, 103, 103, TimestampQuality::Unreliable), 0), "append producer-unreliable time");
    accepted(index->append(key(7, {}, 104, TimestampQuality::BestEffort), 0), "append explicit best-effort time");
    accepted(index->append(key(8, 105, 105), 0), "append reliable successor");
    const auto duplicate = take(index->record(1), "query duplicate");
    const auto missing = take(index->record(2), "query missing");
    check(duplicate.timestampQuality == TimestampQuality::Original && duplicate.originalPts == 100 &&
          duplicate.timeStatus == media::IndexedTimeStatus::Unreliable && !duplicate.reliableStart &&
          media::hasIssue(duplicate.issues, media::FrameTimeIssue::Duplicate),
          "Index rewrote producer evidence or trusted a duplicate presentation time.");
    check(missing.timeStatus == media::IndexedTimeStatus::Missing && !missing.reliableStart &&
          media::hasIssue(missing.issues, media::FrameTimeIssue::Missing), "Missing PTS was synthesized from index/FPS.");
    for (const auto i : {3U, 4U}) {
        const auto record = take(index->record(i), "query reverse/high-water anomaly");
        check(record.timeStatus == media::IndexedTimeStatus::Unreliable &&
              media::hasIssue(record.issues, media::FrameTimeIssue::Reversed),
              "A missing/reversed frame reset the highest known timestamp and made a still-reversed successor reliable.");
    }
    check(media::hasIssue(take(index->record(5), "query conflict").issues, media::FrameTimeIssue::ConflictingTimestamps),
          "Original/best-effort disagreement was ignored because the producer labeled Original.");
    check(media::hasIssue(take(index->record(6), "query producer flag").issues, media::FrameTimeIssue::ProducerUnreliable),
          "Producer-unreliable timestamp was upgraded by the index.");
    check(!take(index->record(0), "boundary before duplicate").endExclusive &&
          !take(index->record(2), "boundary on missing").endExclusive &&
          take(index->record(7), "best-effort interval").endExclusive == Timestamp{105, {1, 1000}},
          "Index bridged an unreliable interval or failed to retain an explicit reliable best-effort successor.");
    check(index->hasTimestampIssues(), "Index omitted its anomaly summary.");
    auto gap = take(media::FrameIndexStore::create(origin(), 0), "create missing-gap index");
    accepted(gap->append(key(0, 100, 100), 0), "append before missing");
    accepted(gap->append(key(1, {}, {}, TimestampQuality::Unavailable), 0), "append missing gap");
    accepted(gap->append(key(2, 200, 200), 0), "append after missing gap");
    check(!take(gap->record(0), "query unbridged interval").endExclusive,
          "The next known time incorrectly bridged an intervening frame with unknown time.");
    auto rational = take(media::FrameIndexStore::create(origin(), 0), "create cross-time-base index");
    accepted(rational->append(key(0, 2, 2, TimestampQuality::Original, {1, 2}), 0), "append one second");
    accepted(rational->append(key(1, 1500, 1500), 0), "append 1.5 seconds");
    accepted(rational->append(key(2, 3, 3, TimestampQuality::Original, {1, 2}), 0), "append equivalent duplicate");
    check(take(rational->record(0), "query rational boundary").endExclusive == Timestamp{1500, {1, 1000}} &&
          media::hasIssue(take(rational->record(2), "query equivalent duplicate").issues, media::FrameTimeIssue::Duplicate),
          "Timestamp ordering compared raw integers instead of their exact rational times.");
}

void budgetsAndAtomicFailures() {
    const auto pageBytes = media::FrameIndexStore::pageAllocationBytes();
    check(pageBytes >= sizeof(media::FrameIndexRecord) * media::FrameIndexStore::recordsPerPage,
          "Page accounting omits its fixed record capacity.");
    for (const auto budget : std::array<media::IndexBudget, 2>{{{0, 0}, {pageBytes - 1, 1000}}}) {
        auto index = take(media::FrameIndexStore::create(origin(), 0, budget), "create zero/insufficient-budget empty index");
        expectError(index->append(key(0, 0, 0), 0), ErrorCode::ResourceExhausted, "reject first page beyond budget");
        check(index->count() == 0 && index->allocatedBytes() == 0 && !index->hasTimestampIssues(),
              "Rejected first allocation changed accepted index state.");
    }
    auto one = take(media::FrameIndexStore::create(origin(), 0, {pageBytes * 2, 1}), "create one-record budget");
    accepted(one->append(key(0, 0, 0), 0), "append within record budget");
    expectError(one->append(key(1, 40, 40), 0), ErrorCode::ResourceExhausted, "reject maxRecords overflow");
    check(one->count() == 1 && one->allocatedBytes() == pageBytes && !take(one->record(0), "first after budget failure").endExclusive,
          "Budget failure committed a record, page, or prior boundary update.");
    auto exact = take(media::FrameIndexStore::create(origin(), 0, {pageBytes, 257}), "create exact one-page budget");
    for (FrameIndex i = 0; i < media::FrameIndexStore::recordsPerPage; ++i) {
        accepted(exact->append(key(i, static_cast<std::int64_t>(i), static_cast<std::int64_t>(i)), 0), "fill exact page");
    }
    expectError(exact->append(key(256, 256, 256), 0), ErrorCode::ResourceExhausted, "reject next page allocation");
    check(exact->count() == 256 && exact->allocatedBytes() == pageBytes &&
          !take(exact->record(255), "tail after page budget failure").endExclusive,
          "Failed next-page allocation changed the accepted prefix.");
    auto two = take(media::FrameIndexStore::create(origin(), 0, {pageBytes * 2, 257}), "create two-page budget");
    for (FrameIndex i = 0; i <= media::FrameIndexStore::recordsPerPage; ++i) {
        accepted(two->append(key(i, static_cast<std::int64_t>(i), static_cast<std::int64_t>(i)), 0), "cross page boundary");
    }
    check(two->count() == 257 && two->allocatedBytes() == pageBytes * 2 &&
          take(two->record(255), "boundary across pages").endExclusive == Timestamp{256, {1, 1000}},
          "Accepted second page has incorrect accounting or cross-page boundary linkage.");
    for (const auto i : std::array<FrameIndex, 8>{256, 0, 255, 256, 1, 128, 255, 0}) {
        const auto record = take(two->record(i), "query pages in nonsequential order");
        const auto identity = take(two->frameKey(i), "query frame identity across page transitions");
        check(record.displayIndex == i && record.originalPts == static_cast<std::int64_t>(i) &&
              identity.displayIndex == i && identity.originalPts == record.originalPts,
              "A forward/backward page query returned a different record or frame key.");
    }
    auto growing = take(media::FrameIndexStore::create(origin(), 0, {pageBytes * 3, 513}), "create growing three-page index");
    for (FrameIndex i = 0; i < 256; ++i) {
        accepted(growing->append(key(i, static_cast<std::int64_t>(i), static_cast<std::int64_t>(i)), 0), "fill initial query page");
    }
    check(take(growing->record(255), "prime tail-page query before append").displayIndex == 255,
          "Initial page-tail query is incorrect.");
    for (FrameIndex i = 256; i < 513; ++i) {
        accepted(growing->append(key(i, static_cast<std::int64_t>(i), static_cast<std::int64_t>(i)), 0), "append pages after queries");
    }
    for (const auto i : std::array<FrameIndex, 7>{512, 0, 511, 256, 255, 512, 1}) {
        const auto record = take(growing->record(i), "query multiple pages after index growth");
        check(record.displayIndex == i && record.originalPts == static_cast<std::int64_t>(i),
              "Appending new pages invalidated a cached query location.");
    }
    check(growing->allocatedBytes() == pageBytes * 3, "Page query hints changed the declared page-allocation accounting.");
    auto atomic = take(media::FrameIndexStore::create(origin(), 0), "create validation-atomicity index");
    accepted(atomic->append(key(0, 1000, 1000), 0), "append before invalid candidates");
    const auto candidate = key(1, 5000, 5000);
    auto invalid = candidate;
    invalid.sourceId = sourceId("wrong-source");
    expectError(atomic->append(invalid, 0), ErrorCode::Conflict, "reject foreign source");
    invalid = candidate;
    invalid.streamIndex = 1;
    expectError(atomic->append(invalid, 0), ErrorCode::Conflict, "reject foreign stream");
    invalid = candidate;
    invalid.timelineRevision = TimelineRevision{8};
    expectError(atomic->append(invalid, 0), ErrorCode::Conflict, "reject stale timeline revision");
    invalid = candidate;
    invalid.displayIndex = 2;
    expectError(atomic->append(invalid, 0), ErrorCode::Conflict, "reject a skipped sequential index");
    invalid = candidate;
    invalid.timeBase = {0, 1};
    expectError(atomic->append(invalid, 0), ErrorCode::InvalidArgument, "reject invalid frame time base");
    expectError(atomic->append(candidate, 0, Timestamp{-1, {1, 1000}}), ErrorCode::InvalidArgument,
        "reject negative duration hint before commit");
    check(atomic->count() == 1 && !take(atomic->record(0), "prefix after invalid candidates").endExclusive &&
          !atomic->hasTimestampIssues(), "Rejected candidate changed the accepted record, boundary or anomaly summary.");
    accepted(atomic->append(key(1, 1040, 1040), 0), "append valid replacement candidate");
    check(take(atomic->record(1), "valid record after failures").timeStatus == media::IndexedTimeStatus::Reliable &&
          take(atomic->record(0), "valid boundary after failures").endExclusive == Timestamp{1040, {1, 1000}},
          "Rejected future timestamps contaminated later ordering or boundaries.");
}

void completionStates() {
    for (const auto terminal : {media::IndexCompletion::Cancelled, media::IndexCompletion::Failed}) {
        auto index = take(media::FrameIndexStore::create(origin(), 0), "create interrupted index");
        accepted(index->append(key(0, 1000, 1000), 0, Timestamp{40, {1, 1000}}), "append interrupted prefix");
        accepted(index->markIncomplete(terminal), "mark interrupted coverage");
        check(index->completion() == terminal && index->count() == 1 && !take(index->record(0), "interrupted tail").endExclusive,
              "Interrupted prefix was presented as complete coverage or a trusted media tail.");
        expectError(index->append(key(1, 1040, 1040), 0), ErrorCode::Conflict, "reject append after termination");
        expectError(index->finish(1), ErrorCode::Conflict, "reject EOF after interruption");
        expectError(index->markIncomplete(terminal), ErrorCode::Conflict, "reject repeated interruption transition");
    }
    auto empty = take(media::FrameIndexStore::create(origin(), 0), "create empty coverage");
    expectError(empty->markIncomplete(media::IndexCompletion::Complete), ErrorCode::Conflict, "reject complete via incomplete transition");
    expectError(empty->markIncomplete(media::IndexCompletion::Building), ErrorCode::Conflict, "reject nonterminal interruption");
    accepted(empty->finish(0), "finish truly empty coverage");
    check(empty->completion() == media::IndexCompletion::Complete && empty->count() == 0,
          "True zero-frame EOF was not distinct from cancellation/error.");
    expectError(empty->finish(0), ErrorCode::Conflict, "reject repeated successful finish");
}

void realMultistreamOrigin() {
    TestDirectory directory;
    const auto fixture = writeMultiStreamFixture(directory.path() / "real common origin.mkv");
    const auto before = fileBytes(fixture.path);
    std::optional<Timestamp> firstOrigin;
    for (const auto selected : {0, 1}) {
        media::ReaderOptions options;
        options.videoStreamIndex = selected;
        const auto info = take(media::probeMedia(sourceFor(fixture.path), options), "probe real multistream origin");
        const auto shared = take(media::TimelineOrigin::fromMetadata(info), "collect real multistream hints");
        check(shared.state() == media::OriginState::Provisional && shared.ordinaryAvStreamCount() == 4 &&
              shared.streamsWithoutStart() == 0 && shared.candidateCount() == 5,
              "Real fixture ordinary A/V hints were omitted or incorrectly promoted to verified evidence.");
        if (firstOrigin) {
            check(shared.origin() == firstOrigin, "Selecting another real video changed the source origin.");
        } else {
            firstOrigin = shared.origin();
        }
        const std::array<std::int64_t, 4> expectedRelativeMs{0, 100, 500, 750};
        for (std::size_t i = 0; i < expectedRelativeMs.size(); ++i) {
            const auto& original = info.streams[i];
            check(original.startPts && original.timeBase, "Authored ordinary stream start was lost.");
            check(take(shared.relativeTime(Timestamp{*original.startPts, *original.timeBase}, {1, 1000}, Rounding::Exact),
                "compute real relative stream offset") == Timestamp{expectedRelativeMs[i], {1, 1000}},
                "The real stream's authored offset was individually reset or quantized.");
        }
    }
    check(fileBytes(fixture.path) == before, "Origin collection modified the source recording.");
}

} // namespace

int main() {
    TestRun tests;
    tests.group("all ordinary A/V streams share an immutable provisional origin", allStreamOrigin);
    tests.group("unknown origins and explicit revision ownership", unknownAndRevisions);
    tests.group("relative time uses exact subtraction and one rounding", singleRoundingRelativeTime);
    tests.group("ordered index preserves raw evidence and adjacent half-open boundaries", orderedIndexAndBoundaries);
    tests.group("metadata-only timestamp anomalies remain explicit", indexTimestampAnomalies);
    tests.group("page/record budgets and rejected appends preserve the accepted prefix", budgetsAndAtomicFailures);
    tests.group("EOF, cancellation and failure have distinct completion states", completionStates);
    tests.group("real multistream offsets survive selected-video changes", realMultistreamOrigin);
    return tests.finish();
}
