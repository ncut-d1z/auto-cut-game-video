#include "fixture.hpp"
#include "test_support.hpp"

#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;

void verifyProbe(const Fixture& fixture) {
    const auto original = fileBytes(fixture.path);
    const auto source = sourceFor(fixture.path);
    const auto info = take(media::probeMedia(source), "probe generated fixture");
    check(info.sourceId == source.sourceId, "Probe lost the source ID.");
    check(info.timelineRevision == source.timelineRevision, "Probe lost the timeline revision.");
    check(info.fileSize == original.size(), "Probe file size differs from actual bytes.");
    check(info.streams.size() == 1, "Expected one authored video stream.");
    check(info.defaultVideoStream == 0, "Probe did not select the regular video stream.");
    const auto& stream = info.streams.front();
    check(stream.index == 0 && stream.type == media::MediaType::Video && !stream.attachedPicture,
          "Probe regular video identity is incorrect.");
    check(stream.width == fixture.specification.width && stream.height == fixture.specification.height,
          "Probe changed the source's native dimensions.");
    check(stream.timeBase.has_value(), "Probe did not preserve the stream time base.");
    check(stream.timeBase->num == fixture.timeBaseNum && stream.timeBase->den == fixture.timeBaseDen,
          "Probe time base differs from the muxed authoring time base.");
    check(stream.codecName == (fixture.specification.codec == FixtureCodec::Ffv1Bgr ? "ffv1" : "mpeg4"),
          "Probe codec name differs from the selected encoder.");
    check(fileBytes(fixture.path) == original, "Probing changed the original file.");
}

void probeMkv() {
    TestDirectory directory;
    const auto path = directory.path() / std::filesystem::path{u8"媒体 录像 CFR.mkv"};
    const auto fixture = writeFixture(path);
    verifyProbe(fixture);
    const auto info = take(media::probeMedia(sourceFor(path)), "probe nonzero PTS");
    check(info.streams.front().startPts == fixture.expectedPts.front(),
          "Probe discarded the nonzero stream start PTS.");
}

void probeMp4() {
    TestDirectory directory;
    FixtureSpec spec;
    spec.codec = FixtureCodec::Mpeg4Yuv;
    spec.width = 64;
    spec.height = 48;
    spec.ptsMs.clear();
    for (std::int64_t i = 0; i < 13; ++i) {
        spec.ptsMs.push_back(i * 40);
    }
    const auto fixture = writeFixture(directory.path() / "B frames.mp4", spec);
    check(fixture.observedPacketReordering, "The requested B-frame fixture did not reorder packet timestamps.");
    verifyProbe(fixture);
}

void probeErrorsAndCancellation() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "valid.mkv");
    auto source = sourceFor(fixture.path);
    std::stop_source cancelled;
    cancelled.request_stop();
    expectError(media::probeMedia(source, {}, cancelled.get_token()), ErrorCode::Cancelled, "cancel probe");

    media::ReaderOptions options;
    options.decoderThreads = 0;
    expectError(media::probeMedia(source, options), ErrorCode::InvalidArgument, "zero decoder threads");
    options = {};
    options.videoStreamIndex = 99;
    expectError(media::probeMedia(source, options), ErrorCode::InvalidArgument, "nonexistent selected stream");
    source.path.clear();
    expectError(media::probeMedia(source), ErrorCode::InvalidArgument, "empty input path");
    source.path = directory.path() / "does not exist.mkv";
    expectError(media::probeMedia(source), ErrorCode::IoError, "missing source file");

    source.path = directory.path() / "invalid.mkv";
    {
        std::ofstream output{source.path, std::ios::binary};
        output << "This is not a media container.\n";
    }
    expectError(media::probeMedia(source), ErrorCode::IoError, "invalid container bytes");
    source.path = std::filesystem::path{"https://invalid.example/recording.mp4"};
    check(errorIf(media::probeMedia(source)) != nullptr, "A network URL was accepted as local media.");
}

} // namespace

int main() {
    TestRun run;
    run.group("Matroska FFV1 / Unicode path / nonzero PTS / read only", probeMkv);
    run.group("MP4 MPEG4 / B-frame packet reordering / read only", probeMp4);
    run.group("Probe errors and cancellation", probeErrorsAndCancellation);
    return run.finish();
}
