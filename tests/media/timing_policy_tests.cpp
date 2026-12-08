#include "acgv/media/start_evidence.hpp"
#include "acgv/media/timeline.hpp"
#include "matroska_timing.hpp"
#include "test_support.hpp"
#include "timing_policy_fixture.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace media = acgv::media;

TimingPolicyDecodeInspection verifyTruth(const TimingPolicyFixture& fixture) {
    const auto raw = inspectTimingPolicyContainer(fixture.path);
    auto decoded = inspectTimingPolicyFfmpeg(fixture.path);
    check(raw.finiteSegment && raw.timestampScaleNs == fixture.authored.timestampScaleNs
        && raw.codecDelayNs == fixture.authored.codecDelayNs && raw.blocks.size() == timingPolicyBlockCount,
        "Independent raw inspection did not retain the directly authored timing declarations.");
    check(raw.blocks.front().discardPaddingNs == fixture.authored.discardPaddingNs
        && decoded.demuxEof && decoded.drainedEof && decoded.sourceBytesUnchanged
        && decoded.frames.size() == timingPolicyBlockCount && decoded.packets.size() == timingPolicyBlockCount,
        "The real timing fixture lost its raw padding, frames, packets or true EOF.");
    for (std::size_t i = 0; i < timingPolicyBlockCount; ++i) {
        check(raw.blocks[i].payload == decoded.packets[i].payload, "Demux changed the independently inspected PCM payload.");
        check(decoded.frames[i].samples.size() == timingPolicySamplesPerBlock
            && std::equal(decoded.frames[i].samples.begin(), decoded.frames[i].samples.end(), fixture.authoredSamples[i].begin()),
            "Manual decoding changed an authored PCM sample.");
    }
    return decoded;
}

void expectUnqualified(const media::CollectedStartEvidence& evidence) {
    const auto& report = evidence.report();
    check(report.streams.size() == 1 && report.streams.front().state == media::StreamStartState::Unknown
        && !report.allStreamsResolved && !report.commonCandidate && !report.streams.front().reason.empty(),
        "Unqualified native timing acquired a usable origin candidate.");
    const auto origin = take(media::TimelineOrigin::fromMetadata(report.sourceSnapshot), "bind unqualified source");
    expectError(origin.revisedFromDecodedStarts(evidence, {8}), ErrorCode::TimestampUnreliable,
        "unqualified native timing must not be adopted");
}

void tinyDelayCannotDisappear() {
    TestDirectory directory;
    for (const std::uint64_t delay : {1ULL, 10000ULL}) {
        TimingPolicySpec specification;
        specification.codecDelayNs = delay;
        const auto fixture = writeTimingPolicyFixture(directory.path() / ("raw delay " + std::to_string(delay) + ".mkv"), specification);
        const auto before = fileBytes(fixture.path);
        const auto observed = verifyTruth(fixture);
        check(observed.initialPadding == 0 && observed.frames.front().pts == 1000
            && observed.packets.front().pts == 1000,
            "The intended nonzero raw delay did not round to zero in both exposed fields.");
        const auto legacy = take(media::collectStartEvidence(sourceFor(fixture.path)), "retain FFmpeg decoded observation");
        check(legacy.streams.front().state == media::StreamStartState::Observed && legacy.commonCandidate.has_value(),
            "The separately scoped decoded-observation API unexpectedly lost the observed first sample.");
        const auto qualified = take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "qualify raw delay");
        expectUnqualified(qualified);
        check(fileBytes(fixture.path) == before, "Raw delay qualification modified the source.");
    }
}

void tinyPaddingCannotDisappear() {
    TestDirectory directory;
    for (const std::int64_t padding : {-1LL, 1LL}) {
        TimingPolicySpec specification;
        specification.discardPaddingNs = padding;
        const auto fixture = writeTimingPolicyFixture(directory.path() / ("raw one ns " + std::to_string(padding) + ".mkv"), specification);
        const auto observed = verifyTruth(fixture);
        check(observed.packets.front().skip.leading == 0 && observed.packets.front().skip.trailing == 0
            && observed.frames.front().skip.leading == 0 && observed.frames.front().skip.trailing == 0,
            "The intended sub-sample raw padding did not round to zero skip samples.");
        const auto decoded = take(media::collectStartEvidence(sourceFor(fixture.path)), "observe rounded zero skip");
        check(decoded.streams.front().state == media::StreamStartState::Observed
            && decoded.streams.front().sampleOffset == 0, "Decoded sample observation no longer matches actual FFmpeg output.");
        expectUnqualified(take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "qualify nonzero raw padding"));
    }
}

void quantizedSeventeenIsNotExactContainerTime() {
    TestDirectory directory;
    for (const std::int64_t padding : {-354167LL, 354167LL}) {
        TimingPolicySpec specification;
        specification.discardPaddingNs = padding;
        const auto fixture = writeTimingPolicyFixture(directory.path() / ("seventeen rounded " + std::to_string(padding) + ".mkv"), specification);
        const auto observed = verifyTruth(fixture);
        check((padding < 0 ? observed.frames.front().skip.leading : observed.frames.front().skip.trailing) == 17,
            "The raw nanoseconds did not round to the intended 17-sample instruction.");
        check(fixture.authoredSilenceSamplesFirstBlock == 18,
            "Authoring truth did not distinguish a sub-sample remainder from the rounded instruction.");
        const auto decoded = take(media::collectStartEvidence(sourceFor(fixture.path)), "retain 17-sample FFmpeg observation");
        check(decoded.streams.front().state == media::StreamStartState::Observed,
            "The separate diagnostic observation was confused with strict native timing qualification.");
        expectUnqualified(take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "reject nonintegral sample padding"));
    }
}

void exactFractionalSamplesAndFineClock() {
    TestDirectory directory;
    for (const std::uint64_t scale : {1ULL, 1000000ULL}) {
        for (const std::int64_t padding : {-375000LL, 375000LL, 0LL}) {
            TimingPolicySpec specification;
            specification.timestampScaleNs = scale;
            specification.discardPaddingNs = padding;
            const auto fixture = writeTimingPolicyFixture(directory.path() / ("exact " + std::to_string(scale)
                + " " + std::to_string(padding) + ".mkv"), specification);
            const auto before = fileBytes(fixture.path);
            const auto observed = verifyTruth(fixture);
            check(observed.initialPadding == 0
                && (padding == 0 || (padding < 0 ? observed.frames.front().skip.leading : observed.frames.front().skip.trailing) == 18),
                "Exact raw 375000ns did not preserve its 18-sample value.");
            const auto captured = take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "collect exact native timing");
            check(captured.report().allStreamsResolved && captured.report().commonCandidate.has_value()
                && captured.report().streams.front().state == media::StreamStartState::Observed,
                "Supported exact PCM timing failed qualification.");
            const auto original = take(media::TimelineOrigin::fromMetadata(captured.report().sourceSnapshot), "bind exact PCM origin");
            const auto adopted = take(original.revisedFromDecodedStarts(captured, {8}), "adopt exact fractional reference");
            const Timestamp expected{padding < 0 ? 48018 : 48000, {1, 48000}};
            check(take(compareTimestamps(*adopted.origin(), expected), "compare exact sample reference") == 0,
                "Qualified sample time was rounded into the container tick grid.");
            const auto& first = captured.report().streams.front();
            check(first.originalPts == observed.frames.front().pts && first.sampleOffset == (padding < 0 ? 18U : 0U),
                "Qualification overwrote the raw timestamp or double-counted trailing padding.");
            check(fileBytes(fixture.path) == before, "Exact native qualification changed a source byte.");
        }
    }
}

void hugeIntegerSkipCannotWrapToZero() {
    TestDirectory directory;
    // This is a structurally finite but unsupported padding stress input: the
    // padding exceeds its Block. It is not presented as valid playable priming.
    for (const std::int64_t padding : {-268435456000000LL, 268435456000000LL}) {
        TimingPolicySpec specification;
        specification.discardPaddingNs = padding;
        specification.allowOversizedPadding = true;
        const auto fixture = writeTimingPolicyFixture(directory.path() / ("oversized skip " + std::to_string(padding) + ".mkv"), specification);
        const auto observed = verifyTruth(fixture);
        check(observed.packets.front().skip.leading == 0 && observed.packets.front().skip.trailing == 0,
            "The uint32 truncation stress did not reproduce zero exposed skip counts.");
        expectUnqualified(take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "reject overflowing native skip"));
    }
}

void incompleteRawContainerKeepsObservationOnly() {
    TestDirectory directory;
    const auto fixture = writeTimingPolicyFixture(directory.path() / "open ended source.mkv");
    auto bytes = fileBytes(fixture.path);
    constexpr std::array<std::uint8_t, 4> segmentId{0x18U, 0x53U, 0x80U, 0x67U};
    const auto found = std::search(bytes.begin(), bytes.end(), segmentId.begin(), segmentId.end());
    check(found != bytes.end(), "Cannot locate the authored root Segment declaration.");
    const auto offset = static_cast<std::size_t>(found - bytes.begin()) + segmentId.size();
    std::uint8_t marker = 0x80U;
    std::size_t width = 1;
    while (marker != 0 && (bytes[offset] & marker) == 0) {
        marker >>= 1U;
        ++width;
    }
    check(marker != 0 && width <= 8 && offset + width <= bytes.size(), "Invalid authored Segment-size VINT.");
    bytes[offset] = static_cast<std::uint8_t>(marker | static_cast<std::uint8_t>(marker - 1U));
    for (std::size_t i = 1; i < width; ++i) bytes[offset + i] = 0xffU;
    std::ofstream output{fixture.path, std::ios::binary | std::ios::trunc};
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(!output.fail(), "Cannot finish the same-width unknown-size Segment fixture.");
    const auto observed = take(media::collectStartEvidence(sourceFor(fixture.path)), "observe valid open-ended PCM");
    check(observed.streams.front().state == media::StreamStartState::Observed,
        "The existing decoder incorrectly rejected an otherwise playable open-ended source.");
    expectUnqualified(take(media::collectStartEvidenceSnapshot(sourceFor(fixture.path)), "retain incomplete raw qualification"));
    check(fileBytes(fixture.path) == bytes, "Qualification changed the test-owned open-ended source.");
}

struct FileCloser {
    void operator()(std::FILE* file) const noexcept { if (file != nullptr) static_cast<void>(std::fclose(file)); }
};
using File = std::unique_ptr<std::FILE, FileCloser>;

File temporaryFile(const std::vector<std::uint8_t>& bytes) {
    File file{std::tmpfile()};
    check(file != nullptr, "Cannot create a test-owned timing inspection file.");
    check(std::fwrite(bytes.data(), 1, bytes.size(), file.get()) == bytes.size() && std::fflush(file.get()) == 0,
        "Cannot populate the timing inspection file.");
    check(std::fseek(file.get(), 5, SEEK_SET) == 0, "Cannot establish an independent borrowed-file position.");
    return file;
}

void scannerRestoresPositionAndErrors() {
    TestDirectory directory;
    const auto fixture = writeTimingPolicyFixture(directory.path() / "borrowed input.mkv");
    const auto bytes = fileBytes(fixture.path);
    auto file = temporaryFile(bytes);
    const auto report = take(media::detail::inspectMatroskaTiming(file.get(), bytes.size()), "inspect raw timing on borrowed file");
    check(report.complete && report.audioClockExact && !report.videoClockExact && report.ordinaryAudioTracks == 1,
        "The complete single-audio inventory was not qualified.");
    check(std::ftell(file.get()) == 5, "Successful native timing inspection changed stdio position.");
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(media::detail::inspectMatroskaTiming(file.get(), bytes.size(), cancellation.get_token()),
        ErrorCode::Cancelled, "cancelled native timing inspection");
    check(std::ftell(file.get()) == 5, "Cancelled native timing inspection changed stdio position.");
    expectError(media::detail::inspectMatroskaTiming(file.get(), bytes.size() - 1), ErrorCode::DecodeError,
        "finite raw declaration beyond supplied source snapshot");
    check(std::ftell(file.get()) == 5, "Failed native timing inspection changed stdio position.");
}

void scannerWorkExhaustionCannotQualify() {
    TestDirectory directory;
    const auto fixture = writeTimingPolicyFixture(directory.path() / "bounded headers.mkv");
    auto bytes = fileBytes(fixture.path);
    const auto extraHeaders = media::detail::kMaxMatroskaTimingHeaders;
    bytes.reserve(bytes.size() + static_cast<std::size_t>(extraHeaders) * 2U);
    for (std::uint64_t i = 0; i < extraHeaders; ++i) {
        bytes.push_back(0xecU); // Legal root-level empty Void, two bytes per header.
        bytes.push_back(0x80U);
    }
    auto file = temporaryFile(bytes);
    const auto report = take(media::detail::inspectMatroskaTiming(file.get(), bytes.size()), "reach raw header work limit");
    check(report.budgetExhausted && !report.complete && !report.audioClockExact && !report.videoClockExact
        && report.inspectedHeaders == media::detail::kMaxMatroskaTimingHeaders && !report.reason.empty(),
        "Exhausted raw-timing work retained a complete clock qualification.");
    check(std::ftell(file.get()) == 5, "Budget exhaustion changed the caller's stdio position.");
}

} // namespace

int main() {
    TestRun run;
    run.group("nonzero raw CodecDelay cannot disappear through two zero rounded fields", tinyDelayCannotDisappear);
    run.group("one nanosecond raw padding cannot disappear into zero skip samples", tinyPaddingCannotDisappear);
    run.group("17-sample FFmpeg observations do not prove exact raw nanoseconds", quantizedSeventeenIsNotExactContainerTime);
    run.group("exact 18-sample padding preserves fractional and nanosecond time bases", exactFractionalSamplesAndFineClock);
    run.group("oversized integer skip cannot truncate into a qualified zero", hugeIntegerSkipCannotWrapToZero);
    run.group("incomplete native declarations keep decoded observations but prevent adoption", incompleteRawContainerKeepsObservationOnly);
    run.group("borrowed-file position is preserved on success, error and cancellation", scannerRestoresPositionAndErrors);
    run.group("bounded native-header work returns incomplete qualification", scannerWorkExhaustionCannotQualify);
    return run.finish();
}
