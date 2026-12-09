#include "end_boundary_fixture.hpp"
#include "fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace acgv::testmedia {
namespace {

using Bytes = std::vector<std::uint8_t>;
constexpr std::uint64_t maxFixtureBytes = 4U * 1024U * 1024U;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error{message};
}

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

Bytes readFile(const std::filesystem::path& path) {
    require(std::filesystem::file_size(path) < maxFixtureBytes, "End-boundary fixture exceeds its bounded inspection size.");
    std::ifstream input{path, std::ios::binary};
    require(input.is_open(), "Cannot open end-boundary fixture bytes.");
    Bytes result;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        result.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
        require(result.size() < maxFixtureBytes, "End-boundary fixture grew beyond its inspection size.");
    }
    require(!input.bad(), "Cannot finish reading end-boundary fixture bytes.");
    return result;
}

void writeFile(const std::filesystem::path& path, const Bytes& bytes) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing end-boundary fixture.");
    require(bytes.size() < maxFixtureBytes, "End-boundary authoring exceeds its size bound.");
    std::ofstream output{path, std::ios::binary};
    require(output.is_open(), "Cannot create end-boundary fixture.");
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(static_cast<bool>(output), "Cannot finish end-boundary fixture.");
}

void append(Bytes& target, const Bytes& source) { target.insert(target.end(), source.begin(), source.end()); }

Bytes unsignedBytes(std::uint64_t value, std::size_t fixedWidth = 0) {
    std::size_t width = fixedWidth == 0 ? 1 : fixedWidth;
    while (width < 8 && value >= (std::uint64_t{1} << (8U * width))) ++width;
    Bytes result;
    for (auto i = width; i > 0; --i) result.push_back(static_cast<std::uint8_t>(value >> (8U * (i - 1U))));
    return result;
}

Bytes vintBytes(std::uint64_t value) {
    std::size_t width = 1;
    while (width < 8 && value >= ((std::uint64_t{1} << (7U * width)) - 1U)) ++width;
    require(value < ((std::uint64_t{1} << (7U * width)) - 1U), "End-boundary VINT is outside finite encoding range.");
    return unsignedBytes(value | (std::uint64_t{1} << (7U * width)), width);
}

Bytes encodedElement(std::uint32_t id, const Bytes& payload) {
    require(payload.size() < maxFixtureBytes, "End-boundary EBML element is too large.");
    auto result = unsignedBytes(id);
    append(result, vintBytes(static_cast<std::uint64_t>(payload.size())));
    append(result, payload);
    return result;
}

Bytes unsignedElement(std::uint32_t id, std::uint64_t value) { return encodedElement(id, unsignedBytes(value)); }
Bytes textElement(std::uint32_t id, std::string_view value) { return encodedElement(id, Bytes{value.begin(), value.end()}); }

struct Element { std::uint64_t id; std::size_t data; std::size_t end; };

// Small independent reader. It decodes only on-disk bytes, not values retained
// by the author or any production Matroska parser.
std::uint64_t readVint(const Bytes& bytes, std::size_t& offset, std::size_t end, bool identifier) {
    require(offset < end && end <= bytes.size() && bytes[offset] != 0, "Invalid end-boundary EBML VINT.");
    std::uint8_t mask = 0x80;
    std::size_t width = 1;
    while ((bytes[offset] & mask) == 0) { mask >>= 1U; ++width; }
    require(width <= (identifier ? 4U : 8U) && width <= end - offset, "Truncated end-boundary EBML VINT.");
    std::uint64_t result = identifier ? bytes[offset] : bytes[offset] & static_cast<std::uint8_t>(mask - 1U);
    for (std::size_t i = 1; i < width; ++i) result = (result << 8U) | bytes[offset + i];
    offset += width;
    require(identifier || result != ((std::uint64_t{1} << (7U * width)) - 1U), "Expected finite end-boundary EBML.");
    return result;
}

Element element(const Bytes& bytes, std::size_t offset, std::size_t end) {
    const auto id = readVint(bytes, offset, end, true);
    const auto size = readVint(bytes, offset, end, false);
    require(size <= end - offset, "End-boundary EBML extent exceeds its parent.");
    return {id, offset, offset + static_cast<std::size_t>(size)};
}

std::uint64_t readUnsigned(const Bytes& bytes, const Element& field) {
    require(field.end > field.data && field.end - field.data <= 8, "Invalid end-boundary unsigned width.");
    std::uint64_t result = 0;
    for (auto i = field.data; i < field.end; ++i) result = (result << 8U) | bytes[i];
    return result;
}

Bytes slice(const Bytes& bytes, std::size_t begin, std::size_t end) {
    require(begin <= end && end <= bytes.size(), "Invalid end-boundary byte copy range.");
    return {bytes.begin() + static_cast<std::ptrdiff_t>(begin), bytes.begin() + static_cast<std::ptrdiff_t>(end)};
}

struct InputCloser { void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); } };
struct CodecCloser { void operator()(AVCodecContext* context) const noexcept { avcodec_free_context(&context); } };
struct PacketCloser { void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); } };
struct FrameCloser { void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); } };
using Input = std::unique_ptr<AVFormatContext, InputCloser>;
using Codec = std::unique_ptr<AVCodecContext, CodecCloser>;
using Packet = std::unique_ptr<AVPacket, PacketCloser>;
using Frame = std::unique_ptr<AVFrame, FrameCloser>;

Input openInput(const std::filesystem::path& path) {
    AVFormatContext* raw = avformat_alloc_context();
    require(raw != nullptr, "Cannot allocate end-boundary input.");
    raw->error_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    const auto opened = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    Input result{raw};
    checked(opened, "open end-boundary input");
    checked(avformat_find_stream_info(result.get(), nullptr), "inspect end-boundary stream");
    require(result->nb_streams == 1 && result->streams[0]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
        result->streams[0]->codecpar->codec_id == AV_CODEC_ID_FFV1, "End-boundary fixture must retain one FFV1 video stream.");
    return result;
}

std::vector<Bytes> seedPackets(const std::filesystem::path& path) {
    auto input = openInput(path);
    Packet packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate end-boundary seed packet.");
    std::vector<Bytes> result;
    for (;;) {
        const auto status = av_read_frame(input.get(), packet.get());
        if (status == AVERROR_EOF) break;
        checked(status, "read end-boundary seed packet");
        require(packet->stream_index == 0 && packet->size > 0 && (packet->flags & AV_PKT_FLAG_KEY) != 0,
            "All end-boundary seed pictures must be independent keyframes.");
        result.emplace_back(packet->data, packet->data + packet->size);
        av_packet_unref(packet.get());
    }
    require(result.size() == endBoundaryFrameCount, "End-boundary seed must have six coded pictures.");
    return result;
}

Bytes rewriteTracks(const Bytes& seed, const Element& tracks, const EndBoundarySpec& spec) {
    Bytes result;
    std::size_t entries = 0;
    for (auto offset = tracks.data; offset < tracks.end;) {
        const auto entry = element(seed, offset, tracks.end);
        if (entry.id == 0xae) {
            ++entries;
            Bytes fields;
            for (auto cursor = entry.data; cursor < entry.end;) {
                const auto field = element(seed, cursor, entry.end);
                if (field.id != 0xbf && field.id != 0xd7 && field.id != 0x73c5 && field.id != 0x9c &&
                    field.id != 0x23e383 && field.id != 0x234e7a) append(fields, slice(seed, cursor, field.end));
                cursor = field.end;
            }
            append(fields, unsignedElement(0xd7, spec.trackNumber));
            append(fields, unsignedElement(0x73c5, 47));
            append(fields, unsignedElement(0x9c, spec.laceLastTwo ? 1 : 0));
            if (spec.defaultDurationNs) append(fields, unsignedElement(0x23e383, *spec.defaultDurationNs));
            append(result, encodedElement(0xae, fields));
        } else {
            require(entry.id == 0xbf || entry.id == 0xec, "Unexpected seed Tracks child.");
        }
        offset = entry.end;
    }
    require(entries == 1, "End-boundary author requires exactly one seed TrackEntry.");
    return encodedElement(0x1654ae6b, result);
}

Bytes authoredBlock(const EndBoundarySpec& spec, const std::vector<Bytes>& packets, std::size_t picture, bool final) {
    const bool group = final || (picture == 0 && spec.firstBlockDurationTicks.has_value());
    auto block = vintBytes(spec.trackNumber);
    const auto relative = spec.ptsTicks[picture] < 0 ? spec.ptsTicks[picture] : 0;
    require(relative >= -32768 && relative <= 32767, "Negative authored Block time exceeds its signed field.");
    const auto bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(relative));
    block.push_back(static_cast<std::uint8_t>(bits >> 8U));
    block.push_back(static_cast<std::uint8_t>(bits));
    block.push_back(group ? (final && spec.laceLastTwo ? 0x02 : 0) : 0x80);
    if (final && spec.laceLastTwo) {
        block.push_back(1); // Xiph lace count minus one.
        auto firstSize = packets[picture].size();
        while (firstSize >= 255) { block.push_back(255); firstSize -= 255; }
        block.push_back(static_cast<std::uint8_t>(firstSize));
    }
    append(block, packets[picture]);
    if (final && spec.laceLastTwo) append(block, packets[picture + 1U]);
    if (!group) return encodedElement(0xa3, block);
    Bytes fields = encodedElement(0xa1, block);
    const auto duration = final ? spec.lastBlockDurationTicks : spec.firstBlockDurationTicks;
    if (duration) append(fields, unsignedElement(0x9b, *duration));
    return encodedElement(0xa0, fields);
}

EndBoundaryRawBlock inspectBlock(const Bytes& bytes, const Element& block, bool simple, std::uint64_t timestamp) {
    EndBoundaryRawBlock result;
    result.simple = simple;
    result.clusterTimestampTicks = timestamp;
    result.blockPosition = static_cast<std::uint64_t>(block.data);
    auto cursor = block.data;
    result.trackNumber = readVint(bytes, cursor, block.end, false);
    require(block.end - cursor >= 4, "Authored Block lacks its complete header/payload.");
    const auto bits = static_cast<std::uint16_t>((static_cast<std::uint32_t>(bytes[cursor]) << 8U) | bytes[cursor + 1U]);
    result.relativeTimestampTicks = std::bit_cast<std::int16_t>(bits);
    result.flags = bytes[cursor + 2U];
    cursor += 3U;
    const auto lacing = result.flags & 0x06U;
    if (lacing == 0) {
        result.payloads.push_back(slice(bytes, cursor, block.end));
    } else {
        require(lacing == 0x02 && cursor < block.end && bytes[cursor++] == 1, "Expected the authored two-picture Xiph lace.");
        std::size_t firstSize = 0;
        std::uint8_t sizeByte;
        do {
            require(cursor < block.end, "Truncated Xiph lace length.");
            sizeByte = bytes[cursor++];
            firstSize += sizeByte;
        } while (sizeByte == 255);
        require(firstSize > 0 && firstSize < block.end - cursor, "Invalid two-picture Xiph payload extent.");
        result.payloads.push_back(slice(bytes, cursor, cursor + firstSize));
        result.payloads.push_back(slice(bytes, cursor + firstSize, block.end));
    }
    return result;
}

std::optional<std::int64_t> optionalPts(std::int64_t value) {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional<std::int64_t>{value};
}

EndBoundaryFrameObservation observeFrame(const AVFrame& frame, std::size_t picture) {
    require(picture < endBoundaryFrameCount && frame.format == AV_PIX_FMT_BGR0 && frame.width == 65 && frame.height == 49,
        "Independent FFV1 decode has an unexpected picture count/layout.");
    EndBoundaryFrameObservation result;
    result.pts = optionalPts(frame.pts);
    result.bestEffortPts = optionalPts(frame.best_effort_timestamp);
    result.duration = frame.duration;
    result.timeBaseNum = frame.time_base.num;
    result.timeBaseDen = frame.time_base.den;
    result.pixelFormat = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame.format));
    result.corrupt = (frame.flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame.decode_error_flags != 0;
    result.allPixelsMatchAuthoringTruth = true;
    for (int y = 0; y < frame.height; ++y) {
        const auto* row = frame.data[0] + static_cast<std::ptrdiff_t>(y) * frame.linesize[0];
        for (int x = 0; x < frame.width; ++x) {
            for (int channel = 0; channel < 3; ++channel) {
                ++result.pixelBytesChecked;
                if (row[x * 4 + channel] != expectedBgrByte(picture, x, y, channel)) result.allPixelsMatchAuthoringTruth = false;
            }
        }
    }
    return result;
}

} // namespace

EndBoundaryFixture writeEndBoundaryFixture(const std::filesystem::path& path, const EndBoundarySpec& spec) {
    require(!std::filesystem::exists(path), "Refusing to overwrite existing end-boundary output.");
    require(spec.timestampScaleNs == 1 || spec.timestampScaleNs == 1'000'000, "End-boundary authoring supports 1ns or 1ms ticks.");
    require(spec.trackNumber > 0 && spec.trackNumber < 127, "End-boundary author requires a one-byte positive TrackNumber.");
    if (spec.segmentDurationTicks) require(std::isfinite(*spec.segmentDurationTicks) && *spec.segmentDurationTicks > 0,
        "Info.Duration authoring must be positive finite.");
    EndBoundaryFixture result{path, spec, path, {}};
    result.seedPath += ".seed.mkv";
    FixtureSpec seedSpec;
    seedSpec.ptsMs = {1000, 1040, 1080, 1120, 1160, 1200};
    seedSpec.gopSize = 1;
    static_cast<void>(writeFixture(result.seedPath, seedSpec));
    result.codedPayloads = seedPackets(result.seedPath);
    const auto seed = readFile(result.seedPath);
    const auto header = element(seed, 0, seed.size());
    const auto segment = element(seed, header.end, seed.size());
    require(header.id == 0x1a45dfa3 && segment.id == 0x18538067 && segment.end == seed.size(), "Expected finite FFV1 seed Matroska.");
    Bytes tracks;
    for (auto offset = segment.data; offset < segment.end;) {
        const auto child = element(seed, offset, segment.end);
        if (child.id == 0x1654ae6b) {
            require(tracks.empty(), "Seed unexpectedly repeats Tracks.");
            tracks = rewriteTracks(seed, child, spec);
        }
        offset = child.end;
    }
    require(!tracks.empty(), "Seed lacks video Tracks.");
    Bytes info = unsignedElement(0x2ad7b1, spec.timestampScaleNs);
    append(info, textElement(0x4d80, "acgv end-boundary fixture"));
    append(info, textElement(0x5741, "acgv independent timing author"));
    if (spec.segmentDurationTicks) append(info, encodedElement(0x4489, unsignedBytes(std::bit_cast<std::uint64_t>(*spec.segmentDurationTicks), 8)));
    Bytes contents = encodedElement(0x1549a966, info);
    append(contents, tracks);
    const auto finalPicture = spec.laceLastTwo ? endBoundaryFrameCount - 2U : endBoundaryFrameCount - 1U;
    for (std::size_t picture = 0; picture <= finalPicture; ++picture) {
        const auto rawStart = spec.ptsTicks[picture];
        const auto timestamp = rawStart >= 0 ? static_cast<std::uint64_t>(rawStart) : 0;
        const auto timestampField = unsignedElement(0xe7, timestamp);
        const auto block = authoredBlock(spec, result.codedPayloads, picture, picture == finalPicture);
        Bytes cluster;
        if (!spec.timestampAfterBlocks) append(cluster, timestampField);
        append(cluster, block);
        if (spec.timestampAfterBlocks) append(cluster, timestampField);
        append(contents, encodedElement(0x1f43b675, cluster));
    }
    auto output = slice(seed, 0, header.end);
    append(output, encodedElement(0x18538067, contents));
    writeFile(path, output);
    // Independent raw walk must find exactly the unmodified coded pictures.
    const auto raw = inspectEndBoundaryContainer(path);
    std::vector<Bytes> payloads;
    for (const auto& block : raw.blocks) for (const auto& payload : block.payloads) payloads.push_back(payload);
    require(payloads == result.codedPayloads, "Raw end-boundary author changed coded picture bytes.");
    return result;
}

EndBoundaryRawInspection inspectEndBoundaryContainer(const std::filesystem::path& path) {
    const auto bytes = readFile(path);
    const auto header = element(bytes, 0, bytes.size());
    const auto segment = element(bytes, header.end, bytes.size());
    require(header.id == 0x1a45dfa3 && segment.id == 0x18538067 && segment.end == bytes.size(), "Independent end-boundary walk needs one finite Segment.");
    EndBoundaryRawInspection result;
    result.finiteSegment = true;
    std::size_t trackCount = 0;
    for (auto offset = segment.data; offset < segment.end;) {
        const auto top = element(bytes, offset, segment.end);
        if (top.id == 0x1549a966) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(bytes, cursor, top.end);
                if (field.id == 0x2ad7b1) result.timestampScaleNs = readUnsigned(bytes, field);
                if (field.id == 0x4489) {
                    require(field.end - field.data == 8, "Authored Info.Duration must be an eight-byte float.");
                    result.segmentDurationTicks = std::bit_cast<double>(readUnsigned(bytes, field));
                }
                cursor = field.end;
            }
        } else if (top.id == 0x1654ae6b) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto entry = element(bytes, cursor, top.end);
                require(entry.id == 0xae, "Rebuilt Tracks must contain only its TrackEntry.");
                ++trackCount;
                for (auto fieldOffset = entry.data; fieldOffset < entry.end;) {
                    const auto field = element(bytes, fieldOffset, entry.end);
                    if (field.id == 0xd7) result.trackNumber = readUnsigned(bytes, field);
                    if (field.id == 0x86) result.codecId = {reinterpret_cast<const char*>(bytes.data() + field.data), field.end - field.data};
                    if (field.id == 0x9c) result.flagLacing = readUnsigned(bytes, field) != 0;
                    if (field.id == 0x23e383) result.defaultDurationNs = readUnsigned(bytes, field);
                    fieldOffset = field.end;
                }
                cursor = entry.end;
            }
        } else if (top.id == 0x1f43b675) {
            std::optional<std::uint64_t> timestamp;
            // A legal Cluster timestamp may physically follow its Block.
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(bytes, cursor, top.end);
                if (field.id == 0xe7) { require(!timestamp, "Duplicate authored Cluster timestamp."); timestamp = readUnsigned(bytes, field); }
                cursor = field.end;
            }
            require(timestamp.has_value(), "Authored Cluster is missing its timestamp.");
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(bytes, cursor, top.end);
                if (field.id == 0xa3) result.blocks.push_back(inspectBlock(bytes, field, true, *timestamp));
                if (field.id == 0xa0) {
                    std::optional<EndBoundaryRawBlock> block;
                    std::optional<std::uint64_t> duration;
                    for (auto childOffset = field.data; childOffset < field.end;) {
                        const auto child = element(bytes, childOffset, field.end);
                        if (child.id == 0xa1) { require(!block, "Duplicate authored Block."); block = inspectBlock(bytes, child, false, *timestamp); }
                        if (child.id == 0x9b) { require(!duration, "Duplicate authored BlockDuration."); duration = readUnsigned(bytes, child); }
                        childOffset = child.end;
                    }
                    require(block.has_value(), "Authored BlockGroup has no Block.");
                    block->durationTicks = duration;
                    result.blocks.push_back(std::move(*block));
                }
                cursor = field.end;
            }
        } else {
            throw std::runtime_error{"Rebuilt Segment retained unexpected stale metadata or offsets."};
        }
        offset = top.end;
    }
    require(trackCount == 1 && result.trackNumber > 0 && result.timestampScaleNs > 0 && !result.blocks.empty(),
        "Independent end-boundary raw inventory is incomplete.");
    return result;
}

EndBoundaryDecodeInspection inspectEndBoundaryFfmpeg(const EndBoundaryFixture& fixture) {
    const auto before = readFile(fixture.path);
    try {
        auto input = openInput(fixture.path);
        const auto* stream = input->streams[0];
        const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        require(decoder != nullptr, "Independent FFV1 decoder unavailable.");
        Codec codec{avcodec_alloc_context3(decoder)};
        Packet packet{av_packet_alloc()};
        Frame frame{av_frame_alloc()};
        require(codec && packet && frame, "Cannot allocate independent end-boundary decode resources.");
        checked(avcodec_parameters_to_context(codec.get(), stream->codecpar), "copy FFV1 decode parameters");
        codec->pkt_timebase = stream->time_base;
        codec->thread_count = 1;
        codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
        checked(avcodec_open2(codec.get(), decoder, nullptr), "open independent FFV1 decoder");
        EndBoundaryDecodeInspection result;
        result.formatName = input->iformat->name;
        result.codecName = avcodec_get_name(stream->codecpar->codec_id);
        result.timeBaseNum = stream->time_base.num;
        result.timeBaseDen = stream->time_base.den;
        const auto receive = [&]() {
            bool progress = false;
            for (;;) {
                const auto status = avcodec_receive_frame(codec.get(), frame.get());
                if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return std::pair{status, progress};
                checked(status, "receive independent FFV1 frame");
                progress = true;
                result.frames.push_back(observeFrame(*frame, result.frames.size()));
                av_frame_unref(frame.get());
            }
        };
        for (;;) {
            const auto status = av_read_frame(input.get(), packet.get());
            if (status == AVERROR_EOF) { result.demuxEof = true; break; }
            checked(status, "demux independent end-boundary packet");
            require(packet->stream_index == 0 && packet->size > 0, "Unexpected independent end-boundary packet.");
            result.packets.push_back({optionalPts(packet->pts), optionalPts(packet->dts), packet->duration, packet->pos,
                (packet->flags & AV_PKT_FLAG_KEY) != 0, Bytes{packet->data, packet->data + packet->size}});
            for (;;) {
                const auto sent = avcodec_send_packet(codec.get(), packet.get());
                if (sent == AVERROR(EAGAIN)) { require(receive().second, "Independent FFV1 decode made no send/receive progress."); continue; }
                checked(sent, "send independent FFV1 packet");
                break;
            }
            av_packet_unref(packet.get());
            static_cast<void>(receive());
        }
        for (;;) {
            const auto sent = avcodec_send_packet(codec.get(), nullptr);
            if (sent == AVERROR(EAGAIN)) { require(receive().second, "Independent FFV1 flush made no progress."); continue; }
            checked(sent, "flush independent FFV1 decoder");
            break;
        }
        result.drainedEof = receive().first == AVERROR_EOF;
        std::vector<Bytes> payloads;
        for (const auto& observation : result.packets) payloads.push_back(observation.payload);
        result.codedPayloadsMatch = payloads == fixture.codedPayloads;
        result.sourceBytesUnchanged = before == readFile(fixture.path);
        return result;
    } catch (...) {
        require(before == readFile(fixture.path), "Failed independent end-boundary decode modified the source bytes.");
        throw;
    }
}

} // namespace acgv::testmedia
