#include "adversarial_timeline_fixture.hpp"
#include "fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace acgv::testmedia {
namespace {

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

struct InputCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
};
struct OutputCloser {
    void operator()(AVFormatContext* context) const noexcept {
        if (context != nullptr) {
            if (context->pb != nullptr) static_cast<void>(avio_closep(&context->pb));
            avformat_free_context(context);
        }
    }
};
struct CodecCloser {
    void operator()(AVCodecContext* context) const noexcept { avcodec_free_context(&context); }
};
struct PacketCloser {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};
struct FrameCloser {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};
using Input = std::unique_ptr<AVFormatContext, InputCloser>;
using Output = std::unique_ptr<AVFormatContext, OutputCloser>;
using Codec = std::unique_ptr<AVCodecContext, CodecCloser>;
using Packet = std::unique_ptr<AVPacket, PacketCloser>;
using Frame = std::unique_ptr<AVFrame, FrameCloser>;

Input openInput(const std::filesystem::path& path) {
    AVFormatContext* raw = avformat_alloc_context();
    require(raw != nullptr, "Cannot allocate independent input context.");
    raw->error_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    const auto result = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    Input input{raw};
    checked(result, "open authored adversarial timeline");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect authored adversarial streams");
    require(input->nb_streams == 1 && input->streams[0]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO,
            "Adversarial fixture must have one authored video stream.");
    return input;
}

Output openOutput(const std::filesystem::path& path, const char* formatName) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing adversarial fixture.");
    AVFormatContext* raw = nullptr;
    const auto result = avformat_alloc_output_context2(&raw, nullptr, formatName, utf8Path(path).c_str());
    Output output{raw};
    checked(result, "allocate adversarial muxer");
    require(output != nullptr, "Adversarial muxer returned no context.");
    output->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    checked(avio_open(&output->pb, utf8Path(path).c_str(), AVIO_FLAG_WRITE), "create adversarial output IO");
    return output;
}

std::optional<std::int64_t> optionalPts(std::int64_t value) {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional<std::int64_t>{value};
}

std::vector<std::uint8_t> bytes(const std::filesystem::path& path) {
    std::ifstream input{path, std::ios::binary};
    require(input.is_open(), "Cannot read the authored fixture bytes.");
    std::vector<std::uint8_t> result;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        result.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
    }
    require(!input.bad(), "Cannot finish reading fixture bytes.");
    return result;
}

void writeBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& value) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing patched fixture.");
    require(value.size() <= static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()),
            "Fixture is too large for the test writer.");
    std::ofstream output{path, std::ios::binary};
    require(output.is_open(), "Cannot create patched fixture.");
    output.write(reinterpret_cast<const char*>(value.data()), static_cast<std::streamsize>(value.size()));
    output.close();
    require(static_cast<bool>(output), "Cannot finish patched fixture.");
}

void remuxWithoutCrc(const std::filesystem::path& inputPath, const std::filesystem::path& outputPath) {
    auto input = openInput(inputPath);
    auto output = openOutput(outputPath, "matroska");
    auto* stream = avformat_new_stream(output.get(), nullptr);
    require(stream != nullptr, "Cannot allocate CRC-free fixture stream.");
    checked(avcodec_parameters_copy(stream->codecpar, input->streams[0]->codecpar), "copy FFV1 parameters");
    stream->codecpar->codec_tag = 0;
    stream->time_base = input->streams[0]->time_base;
    stream->avg_frame_rate = input->streams[0]->avg_frame_rate;
    stream->sample_aspect_ratio = input->streams[0]->sample_aspect_ratio;
    AVDictionary* options = nullptr;
    // FFmpeg 7.1 matroskaenc.c exposes this option. RFC 9559 6.2 recommends
    // CRC elements but does not require them. No checksum is left stale by
    // the later timestamp-only edit.
    checked(av_dict_set(&options, "write_crc32", "0", 0), "disable optional CRC fields for timestamp authoring");
    const auto header = avformat_write_header(output.get(), &options);
    const auto remaining = av_dict_count(options);
    av_dict_free(&options);
    checked(header, "write CRC-free Matroska header");
    require(remaining == 0, "The pinned muxer did not recognize write_crc32.");
    require(stream->time_base.num == 1 && stream->time_base.den == 1000,
            "The timestamp mutation requires the independently authored 1ms track tick.");
    Packet packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate CRC-free remux packet.");
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) break;
        checked(read, "read FFV1 seed packet");
        av_packet_rescale_ts(packet.get(), input->streams[0]->time_base, stream->time_base);
        packet->stream_index = 0;
        checked(av_interleaved_write_frame(output.get(), packet.get()), "remux unmodified FFV1 payload");
        av_packet_unref(packet.get());
    }
    checked(av_write_trailer(output.get()), "finish CRC-free control");
    checked(avio_closep(&output->pb), "close CRC-free control");
}

struct Vint { std::uint64_t value; std::size_t length; bool unknown; };

Vint vint(const std::vector<std::uint8_t>& value, std::size_t start, bool identifier) {
    require(start < value.size() && value[start] != 0, "Invalid authored EBML integer.");
    std::uint8_t marker = 0x80;
    std::size_t length = 1;
    while ((value[start] & marker) == 0) { marker >>= 1U; ++length; }
    require(length <= (identifier ? 4U : 8U) && length <= value.size() - start,
            "Authored EBML integer exceeds its available header.");
    std::uint64_t number = identifier ? value[start] : static_cast<std::uint8_t>(value[start] & (marker - 1U));
    bool unknown = !identifier && number == marker - 1U;
    for (std::size_t i = 1; i < length; ++i) {
        number = (number << 8U) | value[start + i];
        unknown = unknown && value[start + i] == 0xff;
    }
    return {number, length, unknown};
}

struct Element { std::uint64_t id; std::size_t data; std::size_t end; };

Element element(const std::vector<std::uint8_t>& value, std::size_t start, std::size_t parentEnd) {
    const auto id = vint(value, start, true);
    const auto size = vint(value, start + id.length, false);
    const auto data = start + id.length + size.length;
    require(!size.unknown && data <= parentEnd && size.value <= parentEnd - data,
            "The generated timestamp fixture needs finite bounded EBML elements.");
    return {id.value, data, data + static_cast<std::size_t>(size.value)};
}

std::uint64_t unsignedValue(const std::vector<std::uint8_t>& value, const Element& field) {
    require(field.end > field.data && field.end - field.data <= 8, "Invalid authored unsigned EBML value.");
    std::uint64_t result = 0;
    for (auto i = field.data; i < field.end; ++i) result = (result << 8U) | value[i];
    return result;
}

struct BlockPosition {
    std::size_t timestampOffset;
    std::uint64_t clusterTimestamp;
    std::int16_t relativeTimestamp;
    bool key;
};

std::vector<BlockPosition> blockPositions(const std::vector<std::uint8_t>& value, std::uint64_t& crcCount) {
    const auto header = element(value, 0, value.size());
    require(header.id == 0x1a45dfa3, "No authored EBML header.");
    const auto segment = element(value, header.end, value.size());
    require(segment.id == 0x18538067 && segment.end == value.size(), "No complete finite Matroska Segment.");
    std::vector<BlockPosition> result;
    for (auto offset = segment.data; offset < segment.end;) {
        const auto top = element(value, offset, segment.end);
        if (top.id == 0xbf) ++crcCount;
        if (top.id == 0x1549a966) { // Info: confirm actual TimestampScale.
            bool scaleSeen = false;
            for (auto cursor = top.data; cursor < top.end;) {
                const auto child = element(value, cursor, top.end);
                if (child.id == 0x2ad7b1) {
                    require(unsignedValue(value, child) == 1000000, "Fixture TimestampScale is not 1ms.");
                    scaleSeen = true;
                }
                cursor = child.end;
            }
            require(scaleSeen, "Generated fixture did not explicitly store its intended TimestampScale.");
        }
        if (top.id == 0x1f43b675) { // Cluster
            std::optional<std::uint64_t> timestamp;
            std::vector<Element> blocks;
            for (auto cursor = top.data; cursor < top.end;) {
                const auto child = element(value, cursor, top.end);
                if (child.id == 0xbf) ++crcCount;
                if (child.id == 0xe7) {
                    require(!timestamp, "Generated Cluster has duplicate timestamps.");
                    timestamp = unsignedValue(value, child);
                }
                if (child.id == 0xa3) blocks.push_back(child);
                cursor = child.end;
            }
            require(timestamp.has_value(), "Generated Cluster has no timestamp.");
            for (const auto& block : blocks) {
                const auto track = vint(value, block.data, false);
                require(!track.unknown && track.value == 1 && block.end - block.data > track.length + 3,
                        "Generated SimpleBlock has unexpected track/header/payload.");
                const auto timestampOffset = block.data + track.length;
                const auto flags = value[timestampOffset + 2];
                require((flags & 0x06U) == 0, "Timestamp fixture unexpectedly uses lacing.");
                const auto raw = (static_cast<std::uint32_t>(value[timestampOffset]) << 8U) | value[timestampOffset + 1];
                const auto signedValue = raw < 0x8000U ? static_cast<std::int32_t>(raw) : static_cast<std::int32_t>(raw) - 0x10000;
                result.push_back({timestampOffset, *timestamp, static_cast<std::int16_t>(signedValue), (flags & 0x80U) != 0});
            }
        }
        offset = top.end;
    }
    return result;
}

std::vector<std::vector<std::uint8_t>> codedPackets(const std::filesystem::path& path) {
    auto input = openInput(path);
    Packet packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate coded-payload comparison packet.");
    std::vector<std::vector<std::uint8_t>> result;
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) break;
        checked(read, "read coded payload for exact comparison");
        require(packet->size > 0 && packet->data != nullptr, "Empty authored coded packet.");
        result.emplace_back(packet->data, packet->data + packet->size);
        av_packet_unref(packet.get());
    }
    return result;
}

using ByteVector = std::vector<std::uint8_t>;

void append(ByteVector& target, const ByteVector& source) {
    target.insert(target.end(), source.begin(), source.end());
}

void appendRange(ByteVector& target, const ByteVector& source, std::size_t start, std::size_t end) {
    require(start <= end && end <= source.size(), "Invalid authored EBML copy range.");
    target.insert(target.end(), source.begin() + static_cast<std::ptrdiff_t>(start),
                  source.begin() + static_cast<std::ptrdiff_t>(end));
}

ByteVector ebmlElement(std::uint32_t id, const ByteVector& payload) {
    ByteVector result;
    std::size_t idBytes = 1;
    while (idBytes < 4 && id >= (std::uint64_t{1} << (8U * idBytes))) ++idBytes;
    for (auto i = idBytes; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(id >> (8U * (i - 1U))));
    }
    std::size_t length = 1;
    while (length < 8 && payload.size() >= ((std::uint64_t{1} << (7U * length)) - 1U)) ++length;
    require(payload.size() < ((std::uint64_t{1} << (7U * length)) - 1U), "Authored EBML payload is too large.");
    const auto encoded = static_cast<std::uint64_t>(payload.size()) | (std::uint64_t{1} << (7U * length));
    for (auto i = length; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(encoded >> (8U * (i - 1U))));
    }
    append(result, payload);
    return result;
}

ByteVector lacePermittedTracks(const ByteVector& original, const Element& tracks) {
    ByteVector contents;
    std::size_t entries = 0;
    for (auto offset = tracks.data; offset < tracks.end;) {
        const auto track = element(original, offset, tracks.end);
        if (track.id == 0xae) {
            ++entries;
            ByteVector fields;
            for (auto cursor = track.data; cursor < track.end;) {
                const auto field = element(original, cursor, track.end);
                // DefaultDuration and DefaultDecodedFieldDuration are optional;
                // absence is valid, whereas an explicit zero would be invalid.
                if (field.id != 0x23e383 && field.id != 0x234e7a && field.id != 0x9c && field.id != 0xbf) {
                    appendRange(fields, original, cursor, field.end);
                }
                cursor = field.end;
            }
            append(fields, ebmlElement(0x9c, {1})); // Track FlagLacing explicitly enabled.
            append(contents, ebmlElement(0xae, fields));
        } else {
            require(track.id == 0xbf || track.id == 0xec, "Unexpected generated Tracks child.");
        }
        offset = track.end;
    }
    require(entries == 1, "Laced fixture requires one authored TrackEntry.");
    return ebmlElement(0x1654ae6b, contents);
}

void verifyLacedStructure(const ByteVector& value, const std::vector<ByteVector>& expectedPackets) {
    const auto header = element(value, 0, value.size());
    require(header.id == 0x1a45dfa3, "Rebuilt laced fixture has no EBML header.");
    const auto segment = element(value, header.end, value.size());
    require(segment.id == 0x18538067 && segment.end == value.size(), "Rebuilt laced fixture has an invalid Segment extent.");
    std::size_t topCount = 0;
    std::size_t trackCount = 0;
    std::size_t laceFlagCount = 0;
    std::size_t blockCount = 0;
    std::size_t packetCount = 0;
    std::size_t clusterTimestampCount = 0;
    std::size_t timestampScaleCount = 0;
    constexpr std::array<std::uint16_t, 5> blockTimes{0, 40, 120, 160, 200};
    const auto checkPacket = [&](std::size_t start, std::size_t size, std::size_t blockEnd) {
        require(packetCount < expectedPackets.size() && start <= blockEnd && size <= blockEnd - start,
                "Rebuilt lace exceeds its declared block or authored packet count.");
        const auto& expected = expectedPackets[packetCount++];
        require(size == expected.size() && std::equal(expected.begin(), expected.end(),
                value.begin() + static_cast<std::ptrdiff_t>(start)),
                "Independent EBML inspection found altered coded picture bytes.");
    };
    for (auto offset = segment.data; offset < segment.end;) {
        const auto top = element(value, offset, segment.end);
        ++topCount;
        if (top.id == 0x1549a966) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(value, cursor, top.end);
                require(field.id != 0xbf && field.id != 0x4489, "Unexpected checksum or duration in laced Info.");
                if (field.id == 0x2ad7b1) {
                    ++timestampScaleCount;
                    require(unsignedValue(value, field) == 1000000, "Laced fixture is not authored in millisecond ticks.");
                }
                cursor = field.end;
            }
        } else if (top.id == 0x1654ae6b) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto track = element(value, cursor, top.end);
                require(track.id == 0xae, "Rebuilt Tracks must contain only the intended TrackEntry.");
                ++trackCount;
                for (auto fieldOffset = track.data; fieldOffset < track.end;) {
                    const auto field = element(value, fieldOffset, track.end);
                    require(field.id != 0xbf && field.id != 0x23e383 && field.id != 0x234e7a,
                            "Laced TrackEntry contains an unwanted checksum or default duration.");
                    if (field.id == 0x9c) {
                        ++laceFlagCount;
                        require(unsignedValue(value, field) == 1, "TrackEntry does not permit the authored lace.");
                    }
                    if (field.id == 0xd7 || field.id == 0x83) {
                        require(unsignedValue(value, field) == 1, "Laced fixture must be video track number 1.");
                    }
                    fieldOffset = field.end;
                }
                cursor = track.end;
            }
        } else if (top.id == 0x1f43b675) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto child = element(value, cursor, top.end);
                if (child.id == 0xe7) {
                    ++clusterTimestampCount;
                    require(unsignedValue(value, child) == 1000, "Rebuilt Cluster starts at an unexpected timestamp.");
                } else {
                    require(child.id == 0xa3 && blockCount < blockTimes.size() && child.end - child.data > 4,
                            "Rebuilt Cluster contains an unexpected block type or truncated header.");
                    require(value[child.data] == 0x81, "Rebuilt Block does not refer to track 1.");
                    const auto timestamp = (static_cast<std::uint16_t>(value[child.data + 1]) << 8U) |
                        value[child.data + 2];
                    require(timestamp == blockTimes[blockCount], "Rebuilt Block timestamp differs from authoring truth.");
                    auto data = child.data + 4;
                    const auto flags = value[child.data + 3];
                    if (blockCount == 1) {
                        require(flags == 0x02 && value[data++] == 1, "Expected two non-key pictures in an Xiph lace.");
                        std::size_t firstSize = 0;
                        std::uint8_t sizeByte = 0;
                        do {
                            require(data < child.end, "Truncated Xiph lace size.");
                            sizeByte = value[data++];
                            firstSize += sizeByte;
                        } while (sizeByte == 255);
                        checkPacket(data, firstSize, child.end);
                        data += firstSize;
                        checkPacket(data, child.end - data, child.end);
                    } else {
                        require(flags == (blockCount == 0 ? 0x80 : 0), "Rebuilt SimpleBlock key/lacing flags differ from truth.");
                        checkPacket(data, child.end - data, child.end);
                    }
                    ++blockCount;
                }
                cursor = child.end;
            }
        } else {
            throw std::runtime_error{"Rebuilt Segment contains an unexpected element or stale physical index."};
        }
        offset = top.end;
    }
    require(topCount == 3 && trackCount == 1 && laceFlagCount == 1 && blockCount == 5 && packetCount == 6 &&
            timestampScaleCount == 1 && clusterTimestampCount == 1,
            "Rebuilt Matroska structure differs from its declared six-picture authoring plan.");
}

ByteVector lacedMatroska(const ByteVector& control, const std::vector<ByteVector>& packets) {
    require(packets.size() == 6, "Laced fixture requires six intact authored coded pictures.");
    const auto header = element(control, 0, control.size());
    require(header.id == 0x1a45dfa3, "Laced control has no EBML header.");
    const auto segment = element(control, header.end, control.size());
    require(segment.id == 0x18538067 && segment.end == control.size(), "Laced control has no complete Segment.");
    ByteVector info;
    ByteVector tracks;
    for (auto offset = segment.data; offset < segment.end;) {
        const auto child = element(control, offset, segment.end);
        if (child.id == 0x1549a966) {
            require(info.empty(), "Laced control contains duplicate Info.");
            ByteVector fields;
            for (auto cursor = child.data; cursor < child.end;) {
                const auto field = element(control, cursor, child.end);
                if (field.id != 0x4489 && field.id != 0xbf) appendRange(fields, control, cursor, field.end);
                cursor = field.end;
            }
            info = ebmlElement(0x1549a966, fields);
        } else if (child.id == 0x1654ae6b) {
            require(tracks.empty(), "Laced control contains duplicate Tracks.");
            tracks = lacePermittedTracks(control, child);
        }
        offset = child.end;
    }
    require(!info.empty() && !tracks.empty(), "Laced control is missing required Info or Tracks.");
    ByteVector cluster = ebmlElement(0xe7, {0x03, 0xe8}); // Cluster Timestamp = 1000ms.
    const auto singleBlock = [&](std::size_t index, std::uint16_t relative, bool key) {
        ByteVector block{0x81, static_cast<std::uint8_t>(relative >> 8U),
            static_cast<std::uint8_t>(relative & 0xffU), static_cast<std::uint8_t>(key ? 0x80 : 0)};
        append(block, packets[index]);
        append(cluster, ebmlElement(0xa3, block));
    };
    singleBlock(0, 0, true);
    ByteVector lace{0x81, 0x00, 0x28, 0x02, 0x01}; // Track 1, +40ms, Xiph, 2 pictures.
    auto firstSize = packets[1].size();
    while (firstSize >= 255) { lace.push_back(255); firstSize -= 255; }
    lace.push_back(static_cast<std::uint8_t>(firstSize));
    append(lace, packets[1]);
    append(lace, packets[2]);
    append(cluster, ebmlElement(0xa3, lace));
    singleBlock(3, 120, false);
    singleBlock(4, 160, false);
    singleBlock(5, 200, false);
    ByteVector segmentContents;
    append(segmentContents, info);
    append(segmentContents, tracks);
    append(segmentContents, ebmlElement(0x1f43b675, cluster));
    ByteVector result;
    appendRange(result, control, 0, header.end);
    // Rebuild every enclosing size. Optional SeekHead/Cues are omitted, so no
    // old physical offset can accidentally point into the rewritten container.
    append(result, ebmlElement(0x18538067, segmentContents));
    verifyLacedStructure(result, packets);
    return result;
}

std::uint8_t elementaryLuma(std::size_t index) {
    return static_cast<std::uint8_t>(32U + index * 32U);
}

bool verifyPixels(const AVFrame& frame, std::size_t index, AdversarialTimelineKind kind) {
    if (kind == AdversarialTimelineKind::ReversedMatroska || kind == AdversarialTimelineKind::MissingLacedMatroska) {
        require(frame.format == AV_PIX_FMT_BGR0 && frame.width == 65 && frame.height == 49,
                "Independent FFV1 decoder returned an unexpected pixel layout.");
        for (int y = 0; y < frame.height; ++y) {
            const auto* row = frame.data[0] + static_cast<std::ptrdiff_t>(y) * frame.linesize[0];
            for (int x = 0; x < frame.width; ++x) {
                for (int c = 0; c < 3; ++c) if (row[x * 4 + c] != expectedBgrByte(index, x, y, c)) return false;
            }
        }
        return true;
    }
    require(frame.format == AV_PIX_FMT_YUV420P && frame.width == 64 && frame.height == 48,
            "Independent elementary decoder returned an unexpected pixel layout.");
    // Fixed tolerance declared before execution for the native lossy encoder.
    // Every plane is checked; separated luma levels identify all six pictures.
    for (int plane = 0; plane < 3; ++plane) {
        const int expected = plane == 0 ? elementaryLuma(index) : 128;
        for (int y = 0; y < (plane == 0 ? frame.height : frame.height / 2); ++y) {
            const auto* row = frame.data[plane] + static_cast<std::ptrdiff_t>(y) * frame.linesize[plane];
            for (int x = 0; x < (plane == 0 ? frame.width : frame.width / 2); ++x) {
                if (std::abs(static_cast<int>(row[x]) - expected) > 4) return false;
            }
        }
    }
    return true;
}

} // namespace

AdversarialTimelineFixture writeReversedPtsFixture(const std::filesystem::path& path, std::int64_t thirdFramePtsMilliseconds) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing reversed-PTS fixture.");
    require(thirdFramePtsMilliseconds >= 0 && thirdFramePtsMilliseconds < 1040,
        "The reversed third-frame timestamp must be nonnegative and earlier than the second frame.");
    auto seedPath = path;
    seedPath += ".seed.mkv";
    auto controlPath = path;
    controlPath += ".control.mkv";
    FixtureSpec specification;
    specification.ptsMs = {1000, 1040, 1080, 1120, 1160, 1200};
    static_cast<void>(writeFixture(seedPath, specification));
    remuxWithoutCrc(seedPath, controlPath);
    const auto original = bytes(controlPath);
    auto changed = original;
    AdversarialTimelineFixture fixture{path, AdversarialTimelineKind::ReversedMatroska};
    fixture.unmodifiedControl = controlPath;
    fixture.expectedPtsMilliseconds = {1000, 1040, thirdFramePtsMilliseconds, 1120, 1160, 1200};
    for (const auto pts : fixture.expectedPtsMilliseconds) fixture.expectedFramePtsMilliseconds.push_back(pts);
    const auto blocks = blockPositions(original, fixture.crcElementsInMutatedAncestors);
    require(blocks.size() == fixture.authoredFrameCount && fixture.crcElementsInMutatedAncestors == 0,
            "Timestamp-only edit requires all authored blocks and no enclosing CRC field.");
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        require(blocks[i].clusterTimestamp <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) &&
                static_cast<std::int64_t>(blocks[i].clusterTimestamp) + blocks[i].relativeTimestamp == specification.ptsMs[i],
                "Independent EBML inspection differs from the original authoring timestamps.");
    }
    const auto& target = blocks[2];
    // RFC 9559 10/11.2: preserve coding order/dependencies; only author a new
    // signed relative PTS. This is a non-key FFV1 block whose context comes
    // from already decoded frames, not a damaged image payload.
    require(!target.key, "The reversed target must retain an already established non-key coding context.");
    const auto relative = fixture.expectedPtsMilliseconds[2] - static_cast<std::int64_t>(target.clusterTimestamp);
    require(relative >= -32768 && relative <= 32767, "Requested Block timestamp exceeds its signed 16-bit field.");
    const auto encoded = static_cast<std::uint16_t>(static_cast<std::int16_t>(relative));
    changed[target.timestampOffset] = static_cast<std::uint8_t>(encoded >> 8U);
    changed[target.timestampOffset + 1] = static_cast<std::uint8_t>(encoded & 0xffU);
    for (std::size_t i = 0; i < original.size(); ++i) {
        if (original[i] != changed[i]) {
            require(i == target.timestampOffset || i == target.timestampOffset + 1, "A non-timestamp byte was changed.");
            fixture.changedFileOffsets.push_back(i);
        }
    }
    require(!fixture.changedFileOffsets.empty(), "Timestamp mutation changed no bytes.");
    writeBytes(path, changed);
    const auto beforePackets = codedPackets(controlPath);
    const auto afterPackets = codedPackets(path);
    require(beforePackets.size() == fixture.authoredFrameCount && beforePackets == afterPackets,
            "Timestamp mutation changed a coded FFV1 packet or packet count.");
    fixture.codedPacketBytesUnchanged = true;
    return fixture;
}

AdversarialTimelineFixture writeEarlierThanFirstPtsFixture(const std::filesystem::path& path) {
    return writeReversedPtsFixture(path, 900);
}

AdversarialTimelineFixture writeMissingPtsFixture(const std::filesystem::path& path) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing laced-PTS fixture.");
    auto seedPath = path;
    seedPath += ".seed.mkv";
    auto controlPath = path;
    controlPath += ".control.mkv";
    FixtureSpec specification;
    specification.ptsMs = {1000, 1040, 1080, 1120, 1160, 1200};
    static_cast<void>(writeFixture(seedPath, specification));
    remuxWithoutCrc(seedPath, controlPath);
    const auto control = bytes(controlPath);
    AdversarialTimelineFixture fixture{path, AdversarialTimelineKind::MissingLacedMatroska};
    fixture.unmodifiedControl = controlPath;
    fixture.expectedFramePtsMilliseconds = {1000, 1040, std::nullopt, 1120, 1160, 1200};
    const auto blocks = blockPositions(control, fixture.crcElementsInMutatedAncestors);
    require(blocks.size() == 6 && blocks[0].key && !blocks[1].key && !blocks[2].key &&
            !blocks[3].key && !blocks[4].key && !blocks[5].key && fixture.crcElementsInMutatedAncestors == 0,
            "Laced fixture requires the authored key/non-key dependencies and no stale enclosing CRC.");
    const auto beforePackets = codedPackets(controlPath);
    // RFC 9559 10.3.2 and 10.3.5 define Xiph lacing and underdetermined
    // timestamps after the first picture. Pictures 1/2 are consecutive and
    // contiguous in the authoring plan; their FFV1 payload and order survive.
    // https://www.rfc-editor.org/rfc/rfc9559.html#section-10.3.5
    writeBytes(path, lacedMatroska(control, beforePackets));
    require(beforePackets == codedPackets(path), "Lacing changed a coded FFV1 packet or packet count.");
    fixture.codedPacketBytesUnchanged = true;
    return fixture;
}

AdversarialTimelineFixture writeElementaryTimelineFixture(const std::filesystem::path& path, AdversarialTimelineKind kind) {
    require(kind == AdversarialTimelineKind::Mpeg2Elementary || kind == AdversarialTimelineKind::Mpeg4Elementary,
            "Unknown elementary fixture codec.");
    const bool mpeg2 = kind == AdversarialTimelineKind::Mpeg2Elementary;
    const auto* encoder = avcodec_find_encoder(mpeg2 ? AV_CODEC_ID_MPEG2VIDEO : AV_CODEC_ID_MPEG4);
    require(encoder != nullptr, "Required native MPEG encoder is unavailable; real missing-PTS coverage is not passed.");
    auto output = openOutput(path, mpeg2 ? "mpeg2video" : "m4v");
    Codec codec{avcodec_alloc_context3(encoder)};
    Frame frame{av_frame_alloc()};
    Packet packet{av_packet_alloc()};
    require(codec && frame && packet, "Cannot allocate elementary fixture encoder resources.");
    codec->width = 64;
    codec->height = 48;
    codec->pix_fmt = AV_PIX_FMT_YUV420P;
    codec->time_base = {1, 25};
    codec->framerate = {25, 1};
    codec->gop_size = 1;
    codec->max_b_frames = 0;
    codec->thread_count = 1;
    codec->bit_rate = 2000000;
    codec->color_range = AVCOL_RANGE_MPEG;
    codec->colorspace = AVCOL_SPC_BT709;
    codec->color_primaries = AVCOL_PRI_BT709;
    codec->color_trc = AVCOL_TRC_BT709;
    codec->flags |= AV_CODEC_FLAG_QSCALE;
    codec->global_quality = 2 * FF_QP2LAMBDA;
    checked(avcodec_open2(codec.get(), encoder, nullptr), "open native elementary encoder");
    auto* stream = avformat_new_stream(output.get(), nullptr);
    require(stream != nullptr, "Cannot allocate elementary output stream.");
    stream->time_base = codec->time_base;
    checked(avcodec_parameters_from_context(stream->codecpar, codec.get()), "copy elementary codec parameters");
    checked(avformat_write_header(output.get(), nullptr), "write elementary-stream header");
    frame->format = codec->pix_fmt;
    frame->width = codec->width;
    frame->height = codec->height;
    frame->quality = codec->global_quality;
    frame->color_range = codec->color_range;
    frame->colorspace = codec->colorspace;
    frame->color_primaries = codec->color_primaries;
    frame->color_trc = codec->color_trc;
    checked(av_frame_get_buffer(frame.get(), 32), "allocate elementary input pixels");
    std::size_t packets = 0;
    const auto drain = [&]() {
        std::size_t progress = 0;
        for (;;) {
            const auto received = avcodec_receive_packet(codec.get(), packet.get());
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) return std::pair{received, progress};
            checked(received, "receive elementary encoded packet");
            av_packet_rescale_ts(packet.get(), codec->time_base, stream->time_base);
            packet->stream_index = 0;
            checked(av_interleaved_write_frame(output.get(), packet.get()), "write complete elementary coded packet");
            av_packet_unref(packet.get());
            ++packets;
            ++progress;
        }
    };
    AdversarialTimelineFixture fixture{path, kind};
    for (std::size_t i = 0; i < fixture.authoredFrameCount; ++i) {
        checked(av_frame_make_writable(frame.get()), "make elementary pixels writable");
        for (int plane = 0; plane < 3; ++plane) {
            for (int y = 0; y < (plane == 0 ? frame->height : frame->height / 2); ++y) {
                auto* row = frame->data[plane] + static_cast<std::ptrdiff_t>(y) * frame->linesize[plane];
                std::fill_n(row, plane == 0 ? frame->width : frame->width / 2, plane == 0 ? elementaryLuma(i) : std::uint8_t{128});
            }
        }
        frame->pts = static_cast<std::int64_t>(i);
        frame->duration = 1;
        frame->pict_type = AV_PICTURE_TYPE_I;
        for (;;) {
            const auto sent = avcodec_send_frame(codec.get(), frame.get());
            if (sent == AVERROR(EAGAIN)) { require(drain().second > 0, "Elementary encoder made no progress."); continue; }
            checked(sent, "send authored elementary frame");
            break;
        }
        static_cast<void>(drain());
    }
    for (;;) {
        const auto sent = avcodec_send_frame(codec.get(), nullptr);
        if (sent == AVERROR(EAGAIN)) { require(drain().second > 0, "Elementary encoder flush made no progress."); continue; }
        checked(sent, "flush elementary encoder");
        break;
    }
    require(drain().first == AVERROR_EOF && packets == fixture.authoredFrameCount,
            "Elementary encoder lost an authored frame at EOF.");
    checked(av_write_trailer(output.get()), "finish complete elementary stream");
    checked(avio_closep(&output->pb), "close elementary-stream IO");
    return fixture;
}

AdversarialTimelineInspection inspectAdversarialTimeline(const AdversarialTimelineFixture& fixture) {
    const auto sourceBytesBefore = bytes(fixture.path);
    auto input = openInput(fixture.path);
    const auto* stream = input->streams[0];
    const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    require(decoder != nullptr, "Required independent video decoder is unavailable.");
    Codec codec{avcodec_alloc_context3(decoder)};
    Frame frame{av_frame_alloc()};
    Packet packet{av_packet_alloc()};
    require(codec && frame && packet, "Cannot allocate independent decoder resources.");
    checked(avcodec_parameters_to_context(codec.get(), stream->codecpar), "copy independent decoder parameters");
    codec->pkt_timebase = stream->time_base;
    codec->thread_count = 1;
    codec->error_concealment = 0;
    codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    checked(avcodec_open2(codec.get(), decoder, nullptr), "open independent CPU decoder");
    AdversarialTimelineInspection result{input->iformat->name, avcodec_get_name(stream->codecpar->codec_id),
        stream->time_base.num, stream->time_base.den, (input->flags & AVFMT_FLAG_GENPTS) != 0, {}, {}};
    const auto drain = [&]() {
        std::size_t produced = 0;
        for (;;) {
            const auto received = avcodec_receive_frame(codec.get(), frame.get());
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) return std::pair{received, produced};
            checked(received, "independently decode adversarial timeline frame");
            require(result.frames.size() < fixture.authoredFrameCount, "Decoder produced more frames than authored.");
            const auto* pixelName = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame->format));
            result.frames.push_back({optionalPts(frame->pts), optionalPts(frame->best_effort_timestamp),
                optionalPts(frame->pkt_dts), pixelName ? pixelName : "unknown", frame->data[0][0],
                verifyPixels(*frame, result.frames.size(), fixture.kind),
                (frame->flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame->decode_error_flags != 0});
            av_frame_unref(frame.get());
            ++produced;
        }
    };
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) break;
        checked(read, "independently read adversarial timeline packet");
        result.packets.push_back({optionalPts(packet->pts), optionalPts(packet->dts), packet->pos,
            packet->size, (packet->flags & AV_PKT_FLAG_KEY) != 0});
        for (;;) {
            const auto sent = avcodec_send_packet(codec.get(), packet.get());
            if (sent == AVERROR(EAGAIN)) { require(drain().second > 0, "Independent decoder made no progress."); continue; }
            checked(sent, "send unmodified demuxed packet to independent decoder");
            break;
        }
        av_packet_unref(packet.get());
        static_cast<void>(drain());
    }
    for (;;) {
        const auto sent = avcodec_send_packet(codec.get(), nullptr);
        if (sent == AVERROR(EAGAIN)) { require(drain().second > 0, "Independent decoder flush made no progress."); continue; }
        checked(sent, "flush independent decoder");
        break;
    }
    require(drain().first == AVERROR_EOF && result.frames.size() == fixture.authoredFrameCount,
            "Independent decoder did not produce the authored frame count at drained EOF.");
    require(std::all_of(result.frames.begin(), result.frames.end(), [](const auto& observed) {
        return observed.allPixelsMatchAuthoringTruth && !observed.corrupt;
    }), "Independent decode found damaged or misidentified picture data.");
    require(!result.generatedPtsRequested, "Independent inspection unexpectedly enabled generated PTS.");
    if (!fixture.expectedFramePtsMilliseconds.empty()) {
        require(result.timeBaseNum == 1 && result.timeBaseDen == 1000 &&
                result.packets.size() == fixture.expectedFramePtsMilliseconds.size() &&
                result.frames.size() == fixture.expectedFramePtsMilliseconds.size(),
                "Independent Matroska timestamps do not have the expected count or tick unit.");
        for (std::size_t i = 0; i < result.frames.size(); ++i) {
            const auto expected = fixture.expectedFramePtsMilliseconds[i];
            require(result.packets[i].pts == expected && result.packets[i].dts == expected &&
                    result.frames[i].originalPts == expected && result.frames[i].bestEffortPts == expected,
                    "Independent Matroska demux/decode did not preserve the intended real PTS anomaly.");
        }
    }
    require(sourceBytesBefore == bytes(fixture.path), "Independent inspection changed the authored media source.");
    return result;
}

} // namespace acgv::testmedia
