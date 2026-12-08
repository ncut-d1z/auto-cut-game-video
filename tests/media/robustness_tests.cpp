#include "fixture.hpp"
#include "test_support.hpp"
#include "acgv/media/reader.hpp"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/error.h>
}

#include <array>
#include <algorithm>
#include <cstddef>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace {

using namespace acgv;
using namespace acgv::testmedia;

void checked(int result, const char* operation) {
    if (result < 0) {
        std::array<char, AV_ERROR_MAX_STRING_SIZE> message{};
        av_strerror(result, message.data(), message.size());
        throw std::runtime_error{std::string{operation} + ": " + message.data()};
    }
}

std::string utf8Path(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

struct InputCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
};
struct OutputCloser {
    void operator()(AVFormatContext* context) const noexcept {
        if (context != nullptr) {
            if (context->pb != nullptr) {
                static_cast<void>(avio_closep(&context->pb));
            }
            avformat_free_context(context);
        }
    }
};
struct PacketCloser {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};
using Input = std::unique_ptr<AVFormatContext, InputCloser>;
using Packet = std::unique_ptr<AVPacket, PacketCloser>;

Input independentOpen(const std::filesystem::path& path) {
    AVFormatContext* raw = nullptr;
    const auto opened = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    Input input{raw};
    checked(opened, "open authored fixture independently");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect authored fixture independently");
    check(input->nb_streams == 1, "Robustness control must have its one authored video stream.");
    return input;
}

struct PacketExtent {
    std::uint64_t position;
    std::uint64_t size;
};

struct PacketInventory {
    std::vector<PacketExtent> packets;
    std::int64_t declaredFrames;
};

PacketInventory packetInventory(const std::filesystem::path& path) {
    auto input = independentOpen(path);
    PacketInventory inventory{{}, input->streams[0]->nb_frames};
    Packet packet{av_packet_alloc()};
    check(packet != nullptr, "Cannot allocate independent packet inspector.");
    for (;;) {
        const auto result = av_read_frame(input.get(), packet.get());
        if (result == AVERROR_EOF) {
            break;
        }
        checked(result, "inspect complete control packets");
        check(packet->stream_index == 0 && packet->pos >= 0 && packet->size > 0,
              "Control packet has no usable independent file position.");
        inventory.packets.push_back({static_cast<std::uint64_t>(packet->pos),
            static_cast<std::uint64_t>(packet->size)});
        av_packet_unref(packet.get());
    }
    return inventory;
}

void writeBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes, std::uint64_t count) {
    check(!std::filesystem::exists(path), "Refusing to overwrite an existing robustness fixture.");
    check(count <= bytes.size() && count <= static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()),
          "A fixture write must stay inside its authored, representable byte range.");
    std::ofstream output{path, std::ios::binary};
    check(output.is_open(), "Cannot create a truncated fixture.");
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(count));
    output.close();
    check(static_cast<bool>(output), "Cannot finish a truncated fixture.");
}

void verifyComplete(const std::filesystem::path& path, std::size_t count, media::ReaderOptions options = {}) {
    auto reader = take(media::SequentialVideoReader::open(sourceFor(path), options), "open complete control");
    for (std::size_t index = 0; index < count; ++index) {
        const auto outcome = take(reader->readNext(), "read complete control frame");
        const auto* frame = std::get_if<media::BgrFrame>(&outcome);
        check(frame && frame->key.displayIndex == index, "Complete control lost an authored presentation frame.");
        check(frame->pixels && frame->pixels->size() == static_cast<std::size_t>(frame->width) *
              static_cast<std::size_t>(frame->height) * 3U, "Complete control produced an invalid BGR allocation.");
        check(frame->pixels->size() <= options.maxFrameBytes, "Reader exceeded its public BGR allocation limit.");
    }
    const auto outcome = take(reader->readNext(), "read complete control EOF");
    const auto* eof = std::get_if<media::EndOfStream>(&outcome);
    check(eof && eof->decodedFrames == count, "Complete control did not end after its authored frame count.");
}

void rejectMalformedContainer(const std::filesystem::path& path, std::size_t originalFrameCount) {
    const auto before = fileBytes(path);
    const auto probed = media::probeMedia(sourceFor(path));
    if (errorIf(probed) != nullptr) {
        expectError(probed, ErrorCode::DecodeError, "report a malformed finite container in probe");
    }
    auto opened = media::SequentialVideoReader::open(sourceFor(path));
    if (errorIf(opened) != nullptr) {
        expectError(opened, ErrorCode::DecodeError, "reject a malformed finite container while opening");
    } else {
        auto reader = std::get<std::unique_ptr<media::SequentialVideoReader>>(std::move(opened));
        bool failed = false;
        for (std::size_t index = 0; index <= originalFrameCount; ++index) {
            const auto outcome = reader->readNext();
            if (const auto* error = errorIf(outcome)) {
                expectError(outcome, ErrorCode::DecodeError, "report malformed container data during decoding");
                const auto again = reader->readNext();
                expectError(again, ErrorCode::DecodeError, "keep the malformed-container error terminal rather than changing to EOF");
                check(errorIf(again)->message == error->message, "Terminal container error changed on a repeated read.");
                failed = true;
                break;
            }
            const auto& value = std::get<media::ReadOutcome>(outcome);
            check(std::holds_alternative<media::BgrFrame>(value),
                  "A malformed finite container was incorrectly reported as a successful EOF.");
        }
        check(failed, "A malformed recording never produced its required terminal error.");
    }
    check(fileBytes(path) == before, "Malformed-container handling modified its input.");
}

void exactBgrBudget() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "65x49 exact output budget.mkv");
    const auto before = fileBytes(fixture.path);
    constexpr std::uint64_t required = 65ULL * 49ULL * 3ULL;
    media::ReaderOptions options;
    options.maxFrameBytes = 0;
    expectError(media::probeMedia(sourceFor(fixture.path), options), ErrorCode::InvalidArgument,
        "reject zero BGR output budget in probe");
    expectError(media::SequentialVideoReader::open(sourceFor(fixture.path), options), ErrorCode::InvalidArgument,
        "reject zero BGR output budget");
    options.maxFrameBytes = required - 1;
    expectError(media::SequentialVideoReader::open(sourceFor(fixture.path), options), ErrorCode::ResourceExhausted,
        "reject one byte below the exact BGR allocation");
    options.maxFrameBytes = required;
    // The limit describes owned BGR bytes. Codec-private alignment/padding must
    // not turn a representable 65x49 image into a decode error at this boundary.
    verifyComplete(fixture.path, fixture.expectedPts.size(), options);
    check(fileBytes(fixture.path) == before, "BGR budget handling modified its source.");
}

struct EbmlInteger {
    std::uint64_t value;
    std::size_t length;
    bool unknown;
};

EbmlInteger ebmlInteger(const std::vector<std::uint8_t>& bytes, std::size_t offset, bool identifier) {
    check(offset < bytes.size() && bytes[offset] != 0, "Control has an invalid EBML integer.");
    std::uint8_t marker = 0x80;
    std::size_t length = 1;
    while ((bytes[offset] & marker) == 0) {
        marker >>= 1U;
        ++length;
    }
    check(length <= (identifier ? 4U : 8U) && length <= bytes.size() - offset,
          "Control EBML integer exceeds its available header.");
    std::uint64_t value = identifier ? bytes[offset] : static_cast<std::uint8_t>(bytes[offset] & (marker - 1U));
    bool unknown = !identifier && value == marker - 1U;
    for (std::size_t index = 1; index < length; ++index) {
        value = (value << 8U) | bytes[offset + index];
        unknown = unknown && bytes[offset + index] == 0xff;
    }
    return {value, length, unknown};
}

struct FiniteSegmentDeclaration {
    std::size_t sizePosition;
    std::size_t sizeLength;
    std::uint64_t end;
};

FiniteSegmentDeclaration finiteSegmentDeclaration(const std::vector<std::uint8_t>& bytes) {
    // Minimal fixture inspection only: the seekable muxer writes one EBML
    // header immediately followed by one finite Segment. We do not reuse the
    // production container validator or attempt a general Matroska parser.
    const auto header = ebmlInteger(bytes, 0, true);
    check(header.value == 0x1a45dfa3, "Control has no EBML header.");
    const auto headerSize = ebmlInteger(bytes, header.length, false);
    check(!headerSize.unknown && headerSize.value < bytes.size(), "Control EBML header size is not finite.");
    const auto segmentOffset = header.length + headerSize.length + static_cast<std::size_t>(headerSize.value);
    const auto segment = ebmlInteger(bytes, segmentOffset, true);
    check(segment.value == 0x18538067, "Control has no immediate Matroska Segment.");
    const auto sizePosition = segmentOffset + segment.length;
    const auto size = ebmlInteger(bytes, sizePosition, false);
    check(!size.unknown, "Truncation fixture must retain an explicitly finite Segment declaration.");
    const auto end = segmentOffset + segment.length + size.length + size.value;
    check(end == bytes.size(), "Control finite Segment does not reach its actual file end.");
    return {sizePosition, size.length, end};
}

std::uint64_t declaredMatroskaEnd(const std::vector<std::uint8_t>& bytes) {
    return finiteSegmentDeclaration(bytes).end;
}

void truncatedMatroska() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "complete finite segment.mkv");
    const auto before = fileBytes(fixture.path);
    const auto declaredEnd = declaredMatroskaEnd(before);
    const auto packets = packetInventory(fixture.path);
    check(packets.packets.size() == fixture.expectedPts.size(), "Independent MKV packet count differs from authoring truth.");
    verifyComplete(fixture.path, fixture.expectedPts.size());
    for (const auto packetIndex : std::array<std::size_t, 2>{0, 2}) {
        const auto cut = packets.packets.at(packetIndex).position;
        check(cut > 0 && cut < declaredEnd, "MKV cut does not remove a declared part of its finite Segment.");
        const auto path = directory.path() / ("cut-before-packet-" + std::to_string(packetIndex) + ".mkv");
        writeBytes(path, before, cut);
        rejectMalformedContainer(path, fixture.expectedPts.size());
    }
    check(fileBytes(fixture.path) == before, "MKV mutation fixtures changed the original control.");
}

void malformedSimpleBlock() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "complete block control.mkv");
    const auto before = fileBytes(fixture.path);
    const auto declaredEnd = declaredMatroskaEnd(before);
    const auto inventory = packetInventory(fixture.path);
    check(inventory.packets.size() == fixture.expectedPts.size(), "SimpleBlock control lost an authored packet.");
    const auto& packet = inventory.packets.at(2);
    check(packet.position >= 3 && packet.size > 4 && packet.position + packet.size <= before.size(),
          "The third packet is outside the complete control.");
    const auto position = static_cast<std::size_t>(packet.position);
    // For this authored single-track FFV1 fixture, libavformat's packet.pos
    // points at the Block TrackNumber VINT, not at the coded image bytes.
    // The local muxer used a one-byte SimpleBlock ID and a two-byte size VINT.
    check(before[position - 3] == 0xa3 && before[position] == 0x81,
          "The mutation location is not the authored SimpleBlock/track-one header.");
    const auto blockSize = ebmlInteger(before, position - 2, false);
    check(blockSize.length == 2 && !blockSize.unknown && blockSize.value == packet.size + 4,
          "Independent Block framing does not match packet size plus its four-byte fixed header.");
    verifyComplete(fixture.path, fixture.expectedPts.size());
    for (const auto fill : std::array<std::uint8_t, 2>{0x00, 0xff}) {
        auto changed = before;
        std::fill(changed.begin() + static_cast<std::ptrdiff_t>(packet.position),
                  changed.begin() + static_cast<std::ptrdiff_t>(packet.position + packet.size), fill);
        check(changed.size() == before.size() && declaredMatroskaEnd(changed) == declaredEnd,
              "Same-size Block mutation unexpectedly changed physical size or the finite Segment declaration.");
        const auto path = directory.path() / ("bad-block-header-" + std::to_string(fill) + ".mkv");
        writeBytes(path, changed, changed.size());
        rejectMalformedContainer(path, fixture.expectedPts.size());
    }
    check(fileBytes(fixture.path) == before, "Same-size Block mutation changed the original complete control.");
}

void unknownSizeSegment() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "complete finite source.mkv");
    const auto before = fileBytes(fixture.path);
    const auto declaration = finiteSegmentDeclaration(before);
    auto changed = before;
    std::fill(changed.begin() + static_cast<std::ptrdiff_t>(declaration.sizePosition),
              changed.begin() + static_cast<std::ptrdiff_t>(declaration.sizePosition + declaration.sizeLength), 0xff);
    changed[declaration.sizePosition] = static_cast<std::uint8_t>(0xffU >> (declaration.sizeLength - 1U));
    const auto unknown = ebmlInteger(changed, declaration.sizePosition, false);
    check(unknown.unknown && unknown.length == declaration.sizeLength && changed.size() == before.size(),
          "Unknown-size mutation changed more than the Segment's same-width size declaration.");
    const auto path = directory.path() / "complete open-ended segment.mkv";
    writeBytes(path, changed, changed.size());
    const auto inventory = packetInventory(path);
    check(inventory.packets.size() == fixture.expectedPts.size(), "Valid unknown-size control lost authored packets.");
    const auto info = take(media::probeMedia(sourceFor(path)), "probe valid unknown-size Segment");
    check(std::any_of(info.diagnostics.begin(), info.diagnostics.end(), [](const auto& message) {
        return message.find("unknown-size") != std::string::npos &&
            message.find("not proof of intact media") != std::string::npos;
    }), "Probe omitted the explicit uncertainty of an open-ended container declaration.");
    verifyComplete(path, fixture.expectedPts.size());
    check(fileBytes(path) == changed && fileBytes(fixture.path) == before,
          "Unknown-size probing/decoding modified an original source.");
}

void remuxFastStart(const std::filesystem::path& original, const std::filesystem::path& path) {
    check(!std::filesystem::exists(path), "Refusing to overwrite a faststart control.");
    auto input = independentOpen(original);
    AVFormatContext* raw = nullptr;
    checked(avformat_alloc_output_context2(&raw, nullptr, "mp4", utf8Path(path).c_str()), "allocate faststart muxer");
    std::unique_ptr<AVFormatContext, OutputCloser> output{raw};
    auto* stream = avformat_new_stream(output.get(), nullptr);
    check(stream != nullptr, "Cannot allocate faststart stream.");
    checked(avcodec_parameters_copy(stream->codecpar, input->streams[0]->codecpar), "copy faststart codec parameters");
    stream->time_base = input->streams[0]->time_base;
    stream->sample_aspect_ratio = input->streams[0]->sample_aspect_ratio;
    output->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    checked(avio_open(&output->pb, utf8Path(path).c_str(), AVIO_FLAG_WRITE), "create faststart fixture IO");
    AVDictionary* options = nullptr;
    checked(av_dict_set(&options, "movflags", "+faststart", 0), "request faststart muxing");
    const auto header = avformat_write_header(output.get(), &options);
    const auto unrecognized = av_dict_count(options);
    av_dict_free(&options);
    checked(header, "write faststart header");
    check(unrecognized == 0, "The faststart muxer option was not recognized.");
    Packet packet{av_packet_alloc()};
    check(packet != nullptr, "Cannot allocate faststart remux packet.");
    for (;;) {
        const auto result = av_read_frame(input.get(), packet.get());
        if (result == AVERROR_EOF) {
            break;
        }
        checked(result, "read faststart control packet");
        av_packet_rescale_ts(packet.get(), input->streams[0]->time_base, stream->time_base);
        packet->stream_index = stream->index;
        checked(av_interleaved_write_frame(output.get(), packet.get()), "write faststart control packet");
        av_packet_unref(packet.get());
    }
    checked(av_write_trailer(output.get()), "finish faststart control");
    checked(avio_closep(&output->pb), "close faststart control");
}

std::uint64_t readBigEndian(const std::vector<std::uint8_t>& bytes, std::size_t offset, std::size_t count) {
    check(count <= 8 && offset <= bytes.size() && count <= bytes.size() - offset,
          "Control MP4 box integer exceeds its available bytes.");
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < count; ++index) {
        value = (value << 8U) | bytes[offset + index];
    }
    return value;
}

struct Mp4Bounds {
    std::uint64_t moovEnd{};
    std::uint64_t mdatBegin{};
    std::uint64_t mdatEnd{};
};

Mp4Bounds inspectFaststartBounds(const std::vector<std::uint8_t>& bytes) {
    Mp4Bounds result;
    for (std::size_t offset = 0; offset < bytes.size();) {
        check(bytes.size() - offset >= 8, "Control MP4 has an incomplete top-level box.");
        const auto shortSize = readBigEndian(bytes, offset, 4);
        const auto type = readBigEndian(bytes, offset + 4, 4);
        const auto size = shortSize == 1 ? readBigEndian(bytes, offset + 8, 8) : shortSize;
        check(size >= (shortSize == 1 ? 16U : 8U) && size <= bytes.size() - offset,
              "Control MP4 must use valid finite top-level box extents.");
        if (type == 0x6d6f6f76) { // moov
            result.moovEnd = offset + size;
        } else if (type == 0x6d646174) { // mdat
            result.mdatBegin = offset;
            result.mdatEnd = offset + size;
        }
        offset += static_cast<std::size_t>(size);
    }
    check(result.moovEnd > 0 && result.moovEnd <= result.mdatBegin && result.mdatEnd > result.mdatBegin,
          "Control is not actually a faststart MP4 with moov before finite mdat.");
    return result;
}

void truncatedFaststartMp4() {
    TestDirectory directory;
    FixtureSpec spec;
    spec.codec = FixtureCodec::Mpeg4Yuv;
    spec.width = 64;
    spec.height = 48;
    spec.ptsMs = {0, 40, 80, 120, 160, 200, 240};
    const auto original = writeFixture(directory.path() / "complete source.mp4", spec);
    const auto originalBefore = fileBytes(original.path);
    const auto path = directory.path() / "complete faststart.mp4";
    remuxFastStart(original.path, path);
    const auto before = fileBytes(path);
    const auto bounds = inspectFaststartBounds(before);
    const auto packets = packetInventory(path);
    check(packets.declaredFrames == 7 && packets.packets.size() == spec.ptsMs.size(),
          "Faststart control lost the independently authored sample count.");
    verifyComplete(path, spec.ptsMs.size());
    const auto cut = packets.packets.at(2).position;
    check(cut > bounds.moovEnd && cut > bounds.mdatBegin && cut < bounds.mdatEnd,
          "Faststart cut must preserve all metadata but remove declared media payload.");
    const auto truncated = directory.path() / "faststart cut before third packet.mp4";
    writeBytes(truncated, before, cut);
    rejectMalformedContainer(truncated, spec.ptsMs.size());
    check(fileBytes(path) == before && fileBytes(original.path) == originalBefore,
          "Faststart mutation fixture changed an original complete control.");
}

} // namespace

int main() {
    TestRun tests;
    tests.group("exact BGR output budget excludes codec-private padding", exactBgrBudget);
    tests.group("finite Matroska truncation cannot become successful EOF", truncatedMatroska);
    tests.group("same-size Matroska SimpleBlock header damage cannot become successful EOF", malformedSimpleBlock);
    tests.group("faststart MP4 truncation cannot become successful EOF", truncatedFaststartMp4);
    tests.group("valid unknown-size Matroska retains explicit scope uncertainty", unknownSizeSegment);
    return tests.finish();
}
