#include "fixture.hpp"
#include "test_support.hpp"
#include "acgv/media/reader.hpp"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/pixfmt.h>
}

#include <array>
#include <cmath>
#include <memory>
#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;

struct EncodedTags {
    AVColorPrimaries primaries;
    AVColorTransferCharacteristic transfer;
    AVRational streamSampleAspectRatio;
    AVRational codecSampleAspectRatio;
    AVChromaLocation chromaLocation;
};

EncodedTags inspectFixtureTags(const std::filesystem::path& path) {
    // A separate direct demux probe verifies that the authored tags survived
    // muxing. It never uses the production media service or its conversion code.
    const auto utf8 = path.u8string();
    const std::string filename{reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    AVFormatContext* context = nullptr;
    const auto opened = avformat_open_input(&context, filename.c_str(), nullptr, nullptr);
    const auto release = [](AVFormatContext* value) noexcept { avformat_close_input(&value); };
    std::unique_ptr<AVFormatContext, decltype(release)> input{context, release};
    check(opened >= 0, "Could not independently inspect encoded fixture tags.");
    check(avformat_find_stream_info(input.get(), nullptr) >= 0,
          "Could not independently inspect fixture stream metadata.");
    check(input->nb_streams == 1, "Metadata fixture must contain its one authored video stream.");
    const auto* stream = input->streams[0];
    return {stream->codecpar->color_primaries, stream->codecpar->color_trc,
            stream->sample_aspect_ratio, stream->codecpar->sample_aspect_ratio,
            stream->codecpar->chroma_location};
}

media::BgrFrame nextFrame(media::SequentialVideoReader& reader) {
    auto outcome = take(reader.readNext(), "read display frame");
    check(std::holds_alternative<media::BgrFrame>(outcome), "Decoder reached EOF before authoring truth ended.");
    return std::get<media::BgrFrame>(std::move(outcome));
}

void expectEof(media::SequentialVideoReader& reader, std::size_t count) {
    auto outcome = take(reader.readNext(), "read EOF");
    const auto* eof = std::get_if<media::EndOfStream>(&outcome);
    check(eof != nullptr, "Decoder produced an extra frame beyond authoring truth.");
    check(eof->decodedFrames == count, "EOF has an incorrect display frame count.");
}

void checkFrame(const media::BgrFrame& frame, const Fixture& fixture, std::size_t index) {
    const auto& spec = fixture.specification;
    check(frame.key.sourceId == sourceFor(fixture.path).sourceId && frame.key.timelineRevision.value == 7,
          "Decoded frame lost immutable source/timeline identity.");
    check(frame.key.streamIndex == 0 && frame.key.displayIndex == index,
          "Display index is not in zero-based decoder presentation order.");
    check(frame.key.timeBase.num == fixture.timeBaseNum && frame.key.timeBase.den == fixture.timeBaseDen,
          "Decoded frame changed the original stream time base.");
    check(frame.key.originalPts == fixture.expectedPts[index],
          "Decoded frame PTS differs from independent authoring truth.");
    check(frame.key.bestEffortPts == fixture.expectedPts[index] &&
          frame.key.timestampQuality == TimestampQuality::Original,
          "Reliable original PTS was lost or replaced with a generated clock.");
    check(frame.width == spec.width && frame.height == spec.height && frame.stride >= frame.width * 3,
          "Decoded BGR raster dimensions or stride are invalid.");
    check(frame.sampleAspectRatio.has_value() &&
          static_cast<std::int64_t>(frame.sampleAspectRatio->num) * spec.sampleAspectRatioDen ==
          static_cast<std::int64_t>(frame.sampleAspectRatio->den) * spec.sampleAspectRatioNum,
          "Decoded frame lost the source sample aspect ratio.");
    check(frame.pixels != nullptr && frame.pixels->size() ==
          static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(frame.height),
          "Decoded frame does not own a full independent BGR buffer.");
    bool pixelsCorrect = true;
    for (std::int32_t y = 0; y < frame.height; ++y) {
        for (std::int32_t x = 0; x < frame.width; ++x) {
            for (std::int32_t channel = 0; channel < 3; ++channel) {
                const auto offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.stride) +
                    static_cast<std::size_t>(x) * 3U + static_cast<std::size_t>(channel);
                const auto actual = (*frame.pixels)[offset];
                if (spec.codec == FixtureCodec::Ffv1Bgr) {
                    pixelsCorrect = pixelsCorrect && actual == expectedBgrByte(index, x, y, channel);
                } else {
                    // Fixed, predeclared allowance for native MPEG4 quantization
                    // and integer limited-range conversion. No score/visual guess.
                    const auto ideal = (static_cast<int>(expectedMpegLuma(index)) - 16) * 255.0 / 219.0;
                    pixelsCorrect = pixelsCorrect && std::abs(static_cast<double>(actual) - ideal) <= 4.0;
                }
            }
        }
    }
    check(pixelsCorrect, "Decoded pixels differ from the authored frame ID/pixel truth.");
    check(!frame.sourcePixelFormat.empty() && !frame.colorMatrix.empty() && !frame.colorRange.empty(),
          "Decoded frame omitted conversion provenance.");
    check(frame.colorPrimaries == "bt709" && frame.colorTransfer == "bt709",
          "Decoded frame lost the explicit source primaries/transfer tags.");
}

void verifyDecode(const Fixture& fixture) {
    const auto original = fileBytes(fixture.path);
    auto reader = take(media::SequentialVideoReader::open(sourceFor(fixture.path)), "open sequential reader");
    check(reader->info().fileSize == original.size(), "Reader metadata file size is wrong.");
    std::optional<media::BgrFrame> first;
    std::vector<std::uint8_t> firstSnapshot;
    for (std::size_t index = 0; index < fixture.expectedPts.size(); ++index) {
        auto frame = nextFrame(*reader);
        checkFrame(frame, fixture, index);
        if (index == 0) {
            first = std::move(frame);
            firstSnapshot = *first->pixels;
        } else {
            check(frame.formatEpoch == first->formatEpoch, "Stable stream unexpectedly changed its format epoch.");
            check(*first->pixels == firstSnapshot, "Decoder reused/mutated an earlier retained frame buffer.");
        }
    }
    expectEof(*reader, fixture.expectedPts.size());
    expectEof(*reader, fixture.expectedPts.size());
    reader.reset();
    check(first.has_value() && *first->pixels == firstSnapshot,
          "A retained frame buffer became invalid when the reader was destroyed.");
    check(fileBytes(fixture.path) == original, "Sequential decoding modified the original recording.");
}

void decodeCfr() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / std::filesystem::path{u8"中文 CFR 65x49.mkv"});
    verifyDecode(fixture);
}

void decodeVfr() {
    TestDirectory directory;
    FixtureSpec spec;
    spec.ptsMs = {700, 741, 806, 831, 944, 1'001, 1'153};
    spec.lastDurationMs = 61;
    const auto fixture = writeFixture(directory.path() / "VFR nonzero origin.mkv", spec);
    verifyDecode(fixture);
}

void decodeBFrames() {
    TestDirectory directory;
    FixtureSpec spec;
    spec.codec = FixtureCodec::Mpeg4Yuv;
    spec.width = 64;
    spec.height = 48;
    spec.ptsMs.clear();
    for (std::int64_t index = 0; index < 13; ++index) {
        spec.ptsMs.push_back(index * 40);
    }
    const auto fixture = writeFixture(directory.path() / "IBBP delayed frames.mp4", spec);
    check(fixture.observedPacketReordering, "The B-frame encoder produced no packet PTS/DTS reordering.");
    verifyDecode(fixture);
}

void decodeNonSquarePixels() {
    TestDirectory directory;
    FixtureSpec spec;
    spec.sampleAspectRatioNum = 2;
    spec.sampleAspectRatioDen = 1;
    const auto fixture = writeFixture(directory.path() / "2-to-1 sample aspect.mkv", spec);
    const auto tags = inspectFixtureTags(fixture.path);
    check(tags.streamSampleAspectRatio.num > 0 && tags.streamSampleAspectRatio.den > 0 &&
          tags.streamSampleAspectRatio.num == 2 * tags.streamSampleAspectRatio.den,
          "The non-square-pixel SAR was not actually persisted in the fixture stream.");
    std::cout << "  Authored SAR: stream=" << tags.streamSampleAspectRatio.num << '/'
              << tags.streamSampleAspectRatio.den << ", codec=" << tags.codecSampleAspectRatio.num
              << '/' << tags.codecSampleAspectRatio.den << '\n';
    const auto info = take(media::probeMedia(sourceFor(fixture.path)), "probe non-square pixels");
    check(!info.streams.empty(), "SAR fixture video stream is missing.");
    const auto& stream = info.streams.front();
    check(stream.sampleAspectRatio.has_value() &&
          stream.sampleAspectRatio->num == 2 * stream.sampleAspectRatio->den,
          "Probe ignored the authored stream-level 2:1 SAR.");
    check(stream.width == 65 && stream.height == 49, "Probe stretched the native source raster to apply SAR.");
    verifyDecode(fixture);
}

void unsupportedColorTags() {
    TestDirectory directory;
    struct ColorCase {
        const char* filename;
        AVColorPrimaries primaries;
        AVColorTransferCharacteristic transfer;
    };
    const std::array<ColorCase, 3> cases{{
        {"p3-d65.mkv", AVCOL_PRI_SMPTE432, AVCOL_TRC_BT709},
        {"linear.mkv", AVCOL_PRI_BT709, AVCOL_TRC_LINEAR},
        {"pq-hdr.mkv", AVCOL_PRI_BT709, AVCOL_TRC_SMPTE2084}
    }};
    for (const auto& test : cases) {
        FixtureSpec spec;
        spec.colorPrimaries = test.primaries;
        spec.colorTransfer = test.transfer;
        spec.ptsMs = {0, 40, 80};
        const auto fixture = writeFixture(directory.path() / test.filename, spec);
        const auto bytesBefore = fileBytes(fixture.path);
        const auto tags = inspectFixtureTags(fixture.path);
        check(tags.primaries == test.primaries && tags.transfer == test.transfer,
              "Unsupported color fixture tags were lost during encoding/muxing.");
        auto opened = media::SequentialVideoReader::open(sourceFor(fixture.path));
        if (errorIf(opened)) {
            expectError(opened, ErrorCode::Unsupported, "reject unsupported color while opening");
        } else {
            auto reader = std::get<std::unique_ptr<media::SequentialVideoReader>>(std::move(opened));
            expectError(reader->readNext(), ErrorCode::Unsupported, "reject unsupported decoded color");
            expectError(reader->readNext(), ErrorCode::Unsupported, "preserve terminal color error instead of EOF");
        }
        check(fileBytes(fixture.path) == bytesBefore, "Rejecting unsupported color modified the source file.");
    }
}

void chromaPositionAffectsConversion() {
    TestDirectory directory;
    FixtureSpec spec;
    spec.codec = FixtureCodec::Ffv1Yuv;
    spec.width = 64;
    spec.height = 48;
    spec.ptsMs = {0, 40, 80};
    spec.chromaLocation = AVCHROMA_LOC_LEFT;
    const auto left = writeFixture(directory.path() / "chroma-left.mkv", spec);
    spec.chromaLocation = AVCHROMA_LOC_CENTER;
    const auto center = writeFixture(directory.path() / "chroma-center.mkv", spec);
    check(inspectFixtureTags(left.path).chromaLocation == AVCHROMA_LOC_LEFT &&
          inspectFixtureTags(center.path).chromaLocation == AVCHROMA_LOC_CENTER,
          "Chroma-location pair did not preserve its distinct labels in the actual files.");
    auto leftReader = take(media::SequentialVideoReader::open(sourceFor(left.path)), "open LEFT chroma fixture");
    auto centerReader = take(media::SequentialVideoReader::open(sourceFor(center.path)), "open CENTER chroma fixture");
    const auto leftFrame = nextFrame(*leftReader);
    const auto centerFrame = nextFrame(*centerReader);
    check(leftFrame.width == 64 && centerFrame.width == 64 &&
          leftFrame.height == 48 && centerFrame.height == 48,
          "Chroma-position handling changed native raster dimensions.");
    check(leftFrame.chromaLocation == "left" && centerFrame.chromaLocation == "center",
          "Decoded frame metadata lost the effective chroma-location label.");
    bool flatRegionsEqual = true;
    std::size_t edgeDifferences = 0;
    for (std::int32_t y = 0; y < 48; ++y) {
        for (std::int32_t x = 0; x < 64; ++x) {
            for (std::int32_t channel = 0; channel < 3; ++channel) {
                const auto leftOffset = static_cast<std::size_t>(y) * static_cast<std::size_t>(leftFrame.stride) +
                    static_cast<std::size_t>(x * 3 + channel);
                const auto centerOffset = static_cast<std::size_t>(y) * static_cast<std::size_t>(centerFrame.stride) +
                    static_cast<std::size_t>(x * 3 + channel);
                const bool equal = (*leftFrame.pixels)[leftOffset] == (*centerFrame.pixels)[centerOffset];
                if (x < 20 || x >= 44) {
                    flatRegionsEqual = flatRegionsEqual && equal;
                } else if (x >= 28 && x < 36 && !equal) {
                    ++edgeDifferences;
                }
            }
        }
    }
    check(flatRegionsEqual, "Changing only chroma position changed distant constant-color regions.");
    check(edgeDifferences > 0, "LEFT/CENTER chroma position was ignored by pixel conversion.");
    std::cout << "  Chroma-location edge differences: " << edgeDifferences << " BGR bytes.\n";
}

void independentReaders() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "parallel sessions.mkv");
    auto one = take(media::SequentialVideoReader::open(sourceFor(fixture.path)), "open session one");
    auto two = take(media::SequentialVideoReader::open(sourceFor(fixture.path)), "open session two");
    checkFrame(nextFrame(*one), fixture, 0);
    checkFrame(nextFrame(*one), fixture, 1);
    checkFrame(nextFrame(*two), fixture, 0);
    checkFrame(nextFrame(*one), fixture, 2);
    checkFrame(nextFrame(*two), fixture, 1);
}

void cancellationAndBudget() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "cancellation.mkv");
    const auto source = sourceFor(fixture.path);
    std::stop_source cancelled;
    cancelled.request_stop();
    expectError(media::SequentialVideoReader::open(source, {}, cancelled.get_token()),
                ErrorCode::Cancelled, "cancel reader open");
    auto reader = take(media::SequentialVideoReader::open(source), "open for mid-read cancellation");
    checkFrame(nextFrame(*reader), fixture, 0);
    expectError(reader->readNext(cancelled.get_token()), ErrorCode::Cancelled, "cancel read instead of EOF");

    media::ReaderOptions options;
    options.maxFrameBytes = 3; // Valid one-pixel budget, insufficient for this raster.
    auto limited = media::SequentialVideoReader::open(source, options);
    if (errorIf(limited)) {
        expectError(limited, ErrorCode::ResourceExhausted, "open with insufficient BGR budget");
    } else {
        expectError(std::get<std::unique_ptr<media::SequentialVideoReader>>(limited)->readNext(),
                    ErrorCode::ResourceExhausted, "read with insufficient BGR budget");
    }
    options.maxFrameBytes = 0;
    expectError(media::SequentialVideoReader::open(source, options),
                ErrorCode::InvalidArgument, "zero BGR allocation budget");
}

void sourceChange() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "source change.mkv");
    auto reader = take(media::SequentialVideoReader::open(sourceFor(fixture.path)), "open for identity guard");
    checkFrame(nextFrame(*reader), fixture, 0);
    const auto before = fileBytes(fixture.path);
    bool modified = false;
    {
        std::ofstream out{fixture.path, std::ios::binary | std::ios::app};
        if (out.is_open()) {
            out.put('x');
            out.flush();
            modified = static_cast<bool>(out);
        }
    }
    if (modified) {
        expectError(reader->readNext(), ErrorCode::Conflict, "changed input identity");
    } else {
        // Native Windows read sharing can prevent mutation at the OS boundary.
        check(fileBytes(fixture.path) == before, "A rejected file mutation still changed its bytes.");
        checkFrame(nextFrame(*reader), fixture, 1);
        std::cout << "  Input mutation was prevented by native file sharing.\n";
    }
}

} // namespace

int main() {
    TestRun run;
    run.group("FFV1 CFR nonzero PTS / odd native dimensions / exact BGR / repeated EOF", decodeCfr);
    run.group("FFV1 VFR / original PTS / exact pixels / retained buffers", decodeVfr);
    run.group("MPEG4 B frames / decoder drain / display order / limited-range pixels", decodeBFrames);
    run.group("2:1 stream SAR / unchanged native raster and pixels", decodeNonSquarePixels);
    run.group("Persisted P3 / linear / PQ tags rejected without false EOF", unsupportedColorTags);
    run.group("LEFT/CENTER chroma positions affect edges, preserve constant colors", chromaPositionAffectsConversion);
    run.group("Independent reader sessions", independentReaders);
    run.group("Cancellation, output budget, and error/EOF separation", cancellationAndBudget);
    run.group("Changed input identity / OS sharing protection", sourceChange);
    return run.finish();
}
