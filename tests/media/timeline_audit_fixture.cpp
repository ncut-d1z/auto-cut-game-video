#include "timeline_audit_fixture.hpp"
#include "end_boundary_fixture.hpp"
#include "fixture.hpp"
#include "start_evidence_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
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
constexpr std::size_t maxFixtureBytes = 4U * 1024U * 1024U;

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
    require(std::filesystem::file_size(path) < maxFixtureBytes, "Timeline fixture exceeds the inspection size limit.");
    std::ifstream input{path, std::ios::binary};
    require(input.is_open(), "Cannot open timeline fixture bytes.");
    Bytes result;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        result.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
        require(result.size() < maxFixtureBytes, "Timeline fixture grew beyond its inspection size limit.");
    }
    require(!input.bad(), "Cannot finish reading timeline fixture bytes.");
    return result;
}

void writeFile(const std::filesystem::path& path, const Bytes& bytes) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing timeline fixture.");
    require(bytes.size() < maxFixtureBytes, "Timeline authoring exceeds its size limit.");
    std::ofstream output{path, std::ios::binary};
    require(output.is_open(), "Cannot create timeline fixture.");
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(static_cast<bool>(output), "Cannot finish timeline fixture.");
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
    require(value < ((std::uint64_t{1} << (7U * width)) - 1U), "Timeline VINT is outside finite encoding range.");
    return unsignedBytes(value | (std::uint64_t{1} << (7U * width)), width);
}

Bytes encodedElement(std::uint32_t id, const Bytes& payload) {
    require(payload.size() < maxFixtureBytes, "Timeline EBML element is too large.");
    auto result = unsignedBytes(id);
    append(result, vintBytes(static_cast<std::uint64_t>(payload.size())));
    append(result, payload);
    return result;
}

Bytes unsignedElement(std::uint32_t id, std::uint64_t value) { return encodedElement(id, unsignedBytes(value)); }
Bytes textElement(std::uint32_t id, std::string_view value) { return encodedElement(id, Bytes{value.begin(), value.end()}); }

struct Element { std::uint64_t id; std::size_t offset; std::size_t data; std::size_t end; };

std::uint64_t readVint(const Bytes& bytes, std::size_t& offset, std::size_t end, bool identifier) {
    require(offset < end && end <= bytes.size() && bytes[offset] != 0, "Invalid timeline EBML VINT.");
    std::uint8_t mask = 0x80;
    std::size_t width = 1;
    while ((bytes[offset] & mask) == 0) { mask >>= 1U; ++width; }
    require(width <= (identifier ? 4U : 8U) && width <= end - offset, "Truncated timeline EBML VINT.");
    std::uint64_t result = identifier ? bytes[offset] : bytes[offset] & static_cast<std::uint8_t>(mask - 1U);
    for (std::size_t i = 1; i < width; ++i) result = (result << 8U) | bytes[offset + i];
    offset += width;
    require(identifier || result != ((std::uint64_t{1} << (7U * width)) - 1U), "Expected finite timeline EBML.");
    return result;
}

Element element(const Bytes& bytes, std::size_t offset, std::size_t end) {
    const auto begin = offset;
    const auto id = readVint(bytes, offset, end, true);
    const auto size = readVint(bytes, offset, end, false);
    require(size <= end - offset, "Timeline EBML extent exceeds its parent.");
    return {id, begin, offset, offset + static_cast<std::size_t>(size)};
}

std::uint64_t readUnsigned(const Bytes& bytes, const Element& field) {
    require(field.end > field.data && field.end - field.data <= 8, "Invalid timeline unsigned width.");
    std::uint64_t result = 0;
    for (auto i = field.data; i < field.end; ++i) result = (result << 8U) | bytes[i];
    return result;
}

Bytes slice(const Bytes& bytes, std::size_t begin, std::size_t end) {
    require(begin <= end && end <= bytes.size(), "Invalid timeline byte copy range.");
    return {bytes.begin() + static_cast<std::ptrdiff_t>(begin), bytes.begin() + static_cast<std::ptrdiff_t>(end)};
}

std::uint32_t skipCount(std::int64_t padding, std::int32_t sampleRate, std::int32_t samples) {
    const auto magnitude = padding < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(padding)
                                      : static_cast<std::uint64_t>(padding);
    require(magnitude <= 1'000'000'000ULL, "Fixture padding exceeds its one-second authoring limit.");
    const auto product = magnitude * static_cast<std::uint64_t>(sampleRate);
    require(product % 1'000'000'000ULL == 0, "Fixture padding must author an exact integral sample count.");
    const auto result = product / 1'000'000'000ULL;
    require(result <= static_cast<std::uint64_t>(samples), "Fixture padding exceeds its authored block samples.");
    return static_cast<std::uint32_t>(result);
}

Bytes audioTrack(const TimelineAuditPcmSpec& spec, std::size_t ordinal) {
    Bytes fields = unsignedElement(0xd7, spec.trackNumber);
    append(fields, unsignedElement(0x73c5, 100 + ordinal));
    append(fields, unsignedElement(0x83, 2));
    append(fields, unsignedElement(0x9c, 0));
    append(fields, textElement(0x86, "A_PCM/INT/LIT"));
    append(fields, textElement(0x536e, "independent PCM track"));
    Bytes audio = encodedElement(0xb5, unsignedBytes(std::bit_cast<std::uint64_t>(static_cast<double>(spec.sampleRate)), 8));
    append(audio, unsignedElement(0x9f, 1));
    append(audio, unsignedElement(0x6264, 16));
    append(fields, encodedElement(0xe1, audio));
    return encodedElement(0xae, fields);
}

Bytes encodedPcm(const std::vector<std::int16_t>& samples) {
    Bytes result;
    result.reserve(samples.size() * 2U);
    for (const auto sample : samples) {
        const auto bits = std::bit_cast<std::uint16_t>(sample);
        result.push_back(static_cast<std::uint8_t>(bits));
        result.push_back(static_cast<std::uint8_t>(bits >> 8U));
    }
    return result;
}

Bytes cluster(const TimelineAuditSpec& spec, std::uint64_t trackNumber, std::int64_t pts, const Bytes& payload,
    std::optional<std::uint64_t> duration, std::optional<std::int64_t> padding) {
    require(pts >= -32768, "Negative authored timeline timestamp exceeds its signed Block field.");
    const auto relative = pts < 0 ? pts : 0;
    auto block = vintBytes(trackNumber);
    const auto bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(relative));
    block.push_back(static_cast<std::uint8_t>(bits >> 8U));
    block.push_back(static_cast<std::uint8_t>(bits));
    block.push_back(0); // One unlaced independent Block inside a BlockGroup.
    append(block, payload);
    Bytes group = encodedElement(0xa1, block);
    if (duration) append(group, unsignedElement(0x9b, *duration));
    if (padding) append(group, encodedElement(0x75a2, unsignedBytes(std::bit_cast<std::uint64_t>(*padding), 8)));
    const auto timestamp = unsignedElement(0xe7, pts < 0 ? 0 : static_cast<std::uint64_t>(pts));
    Bytes contents;
    if (!spec.timestampAfterBlocks) append(contents, timestamp);
    append(contents, encodedElement(0xa0, group));
    if (spec.timestampAfterBlocks) append(contents, timestamp);
    return encodedElement(0x1f43b675, contents);
}

TimelineAuditRawBlock inspectBlock(const Bytes& bytes, const Element& group, std::uint64_t timestamp) {
    std::optional<Element> block;
    TimelineAuditRawBlock result;
    for (auto offset = group.data; offset < group.end;) {
        const auto field = element(bytes, offset, group.end);
        if (field.id == 0xa1) { require(!block, "Timeline group contains two Blocks."); block = field; }
        else if (field.id == 0x9b) result.durationTicks = readUnsigned(bytes, field);
        else if (field.id == 0x75a2) {
            require(field.end - field.data == 8, "Expected fixed-width signed timeline padding.");
            result.discardPaddingNs = std::bit_cast<std::int64_t>(readUnsigned(bytes, field));
        } else throw std::runtime_error{"Timeline group contains an unexpected declaration."};
        offset = field.end;
    }
    require(block.has_value(), "Timeline group has no Block.");
    result.blockOffset = static_cast<std::uint64_t>(block->offset);
    result.packetPosition = static_cast<std::uint64_t>(block->data);
    auto cursor = block->data;
    result.trackNumber = readVint(bytes, cursor, block->end, false);
    require(block->end - cursor > 3, "Timeline Block lacks payload/header.");
    const auto relativeBits = static_cast<std::uint16_t>((static_cast<std::uint32_t>(bytes[cursor]) << 8U) | bytes[cursor + 1U]);
    require(timestamp <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - 32767U,
        "Independent raw timeline timestamp sum exceeds its supported range.");
    result.startTicks = static_cast<std::int64_t>(timestamp) + std::bit_cast<std::int16_t>(relativeBits);
    result.flags = bytes[cursor + 2U];
    require((result.flags & 0x06U) == 0, "Independent raw timeline fixture unexpectedly uses lacing.");
    result.payload = slice(bytes, cursor + 3U, block->end);
    return result;
}

std::optional<std::int64_t> optionalPts(std::int64_t value) {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional<std::int64_t>{value};
}

struct InputCloser { void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); } };
struct CodecCloser { void operator()(AVCodecContext* context) const noexcept { avcodec_free_context(&context); } };
struct PacketCloser { void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); } };
struct FrameCloser { void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); } };
using Input = std::unique_ptr<AVFormatContext, InputCloser>;
using Codec = std::unique_ptr<AVCodecContext, CodecCloser>;
using Packet = std::unique_ptr<AVPacket, PacketCloser>;
using Frame = std::unique_ptr<AVFrame, FrameCloser>;

TimelineAuditFrameObservation observeFrame(const AVFrame& frame, bool video, std::size_t ordinal) {
    TimelineAuditFrameObservation result;
    result.pts = optionalPts(frame.pts);
    result.bestEffortPts = optionalPts(frame.best_effort_timestamp);
    result.duration = frame.duration;
    result.corrupt = (frame.flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame.decode_error_flags != 0;
    if (video) {
        require(ordinal < 6 && frame.format == AV_PIX_FMT_BGR0 && frame.width == 65 && frame.height == 49,
            "Independent timeline FFV1 frame has an unexpected layout.");
        result.allPixelsMatchAuthoringTruth = true;
        for (int y = 0; y < frame.height; ++y) {
            const auto* row = frame.data[0] + static_cast<std::ptrdiff_t>(y) * frame.linesize[0];
            for (int x = 0; x < frame.width; ++x) {
                for (int channel = 0; channel < 3; ++channel) {
                    ++result.pixelBytesChecked;
                    if (row[x * 4 + channel] != expectedBgrByte(ordinal, x, y, channel)) result.allPixelsMatchAuthoringTruth = false;
                }
            }
        }
    } else {
        require(frame.format == AV_SAMPLE_FMT_S16 && frame.ch_layout.nb_channels == 1 && frame.nb_samples > 0
            && frame.data[0] != nullptr, "Independent timeline PCM frame has an unexpected layout.");
        result.sampleRate = frame.sample_rate;
        result.samples.resize(static_cast<std::size_t>(frame.nb_samples));
        std::memcpy(result.samples.data(), frame.data[0], result.samples.size() * sizeof(std::int16_t));
        if (const auto* side = av_frame_get_side_data(&frame, AV_FRAME_DATA_SKIP_SAMPLES)) {
            require(side->size >= 10 && side->data != nullptr, "Independent PCM frame has incomplete skip data.");
            result.leadingSkip = AV_RL32(side->data);
            result.trailingSkip = AV_RL32(side->data + 4);
        }
    }
    return result;
}

} // namespace

TimelineAuditFixture writeTimelineAuditFixture(const std::filesystem::path& path, const TimelineAuditSpec& spec) {
    require(!std::filesystem::exists(path), "Refusing to overwrite existing timeline output.");
    require(spec.timestampScaleNs == 1 || spec.timestampScaleNs == 1'000'000, "Timeline author supports 1ns or 1ms ticks.");
    require(spec.videoTrackNumber > 0 && spec.videoTrackNumber < 127 && spec.audio.size() <= 4,
        "Timeline fixture track inventory exceeds its small-fixture authoring scope.");
    TimelineAuditFixture result{path, spec, path, {}, {}};
    result.videoSeedPath += ".video.mkv";
    EndBoundarySpec videoSpec;
    videoSpec.timestampScaleNs = spec.timestampScaleNs;
    videoSpec.ptsTicks = spec.videoPtsTicks;
    videoSpec.lastBlockDurationTicks = spec.lastVideoDurationTicks;
    videoSpec.trackNumber = spec.videoTrackNumber;
    videoSpec.segmentDurationTicks.reset();
    videoSpec.defaultDurationNs.reset();
    const auto video = writeEndBoundaryFixture(result.videoSeedPath, videoSpec);
    result.videoPayloads = video.codedPayloads;
    const auto seed = readFile(result.videoSeedPath);
    const auto header = element(seed, 0, seed.size());
    const auto segment = element(seed, header.end, seed.size());
    require(header.id == 0x1a45dfa3 && segment.id == 0x18538067, "Timeline author requires finite Matroska seed.");
    Bytes tracks;
    for (auto offset = segment.data; offset < segment.end;) {
        const auto field = element(seed, offset, segment.end);
        if (field.id == 0x1654ae6b) tracks = slice(seed, field.data, field.end);
        offset = field.end;
    }
    require(!tracks.empty(), "Timeline seed has no video Tracks.");
    std::vector<std::uint64_t> trackNumbers{spec.videoTrackNumber};
    for (std::size_t i = 0; i < spec.audio.size(); ++i) {
        const auto& audio = spec.audio[i];
        require(audio.trackNumber > 0 && audio.trackNumber < 127 && audio.sampleRate > 0 && audio.sampleRate <= 192000
            && audio.samplesPerPacket > 0 && audio.samplesPerPacket <= 96000 && audio.ptsTicks.size() <= 16
            && audio.discardPaddingNs.size() <= audio.ptsTicks.size(), "Timeline PCM authoring fields exceed fixture scope.");
        require(std::find(trackNumbers.begin(), trackNumbers.end(), audio.trackNumber) == trackNumbers.end(),
            "Timeline fixture TrackNumbers must be unique.");
        trackNumbers.push_back(audio.trackNumber);
        append(tracks, audioTrack(audio, i));
        std::vector<std::vector<std::int16_t>> packets;
        for (std::size_t packet = 0; packet < audio.ptsTicks.size(); ++packet) {
            const auto padding = packet < audio.discardPaddingNs.size() ? audio.discardPaddingNs[packet] : 0;
            const auto skip = skipCount(padding, audio.sampleRate, audio.samplesPerPacket);
            const auto leading = padding < 0 ? skip : 0;
            const auto trailing = padding > 0 ? skip : 0;
            std::vector<std::int16_t> samples(static_cast<std::size_t>(audio.samplesPerPacket));
            for (std::size_t sample = 0; sample < samples.size(); ++sample) {
                samples[sample] = sample < leading || sample >= samples.size() - trailing ? 0 :
                    pcmMarker(static_cast<std::uint32_t>(i * 10000U + packet * samples.size() + sample));
            }
            packets.push_back(std::move(samples));
        }
        result.audioSamples.push_back(std::move(packets));
    }
    Bytes info = unsignedElement(0x2ad7b1, spec.timestampScaleNs);
    append(info, textElement(0x4d80, "acgv timeline fixture"));
    append(info, textElement(0x5741, "acgv independent timing author"));
    Bytes contents = encodedElement(0x1549a966, info);
    append(contents, encodedElement(0x1654ae6b, tracks));
    std::size_t rounds = spec.videoPtsTicks.size();
    for (const auto& audio : spec.audio) rounds = std::max(rounds, audio.ptsTicks.size());
    for (std::size_t round = 0; round < rounds; ++round) {
        if (round < spec.videoPtsTicks.size()) append(contents, cluster(spec, spec.videoTrackNumber, spec.videoPtsTicks[round],
            result.videoPayloads[round], round + 1U == spec.videoPtsTicks.size() ? spec.lastVideoDurationTicks : std::nullopt, {}));
        for (std::size_t i = 0; i < spec.audio.size(); ++i) {
            const auto& audio = spec.audio[i];
            if (round >= audio.ptsTicks.size()) continue;
            std::optional<std::int64_t> padding;
            if (round < audio.discardPaddingNs.size()) padding = audio.discardPaddingNs[round];
            append(contents, cluster(spec, audio.trackNumber, audio.ptsTicks[round], encodedPcm(result.audioSamples[i][round]),
                audio.blockDurationTicks, padding));
        }
    }
    auto output = slice(seed, 0, header.end);
    append(output, encodedElement(0x18538067, contents));
    writeFile(path, output);
    return result;
}

TimelineAuditRawInspection inspectTimelineAuditContainer(const std::filesystem::path& path) {
    const auto bytes = readFile(path);
    const auto header = element(bytes, 0, bytes.size());
    const auto segment = element(bytes, header.end, bytes.size());
    require(header.id == 0x1a45dfa3 && segment.id == 0x18538067 && segment.end == bytes.size(),
        "Independent timeline walk requires one finite Segment.");
    TimelineAuditRawInspection result;
    result.finiteSegment = true;
    for (auto offset = segment.data; offset < segment.end;) {
        const auto top = element(bytes, offset, segment.end);
        if (top.id == 0x1549a966) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(bytes, cursor, top.end);
                if (field.id == 0x2ad7b1) result.timestampScaleNs = readUnsigned(bytes, field);
                cursor = field.end;
            }
        } else if (top.id == 0x1654ae6b) {
            for (auto cursor = top.data; cursor < top.end;) {
                const auto entry = element(bytes, cursor, top.end);
                require(entry.id == 0xae, "Rebuilt timeline Tracks must contain only TrackEntry declarations.");
                TimelineAuditRawTrack track;
                for (auto fieldOffset = entry.data; fieldOffset < entry.end;) {
                    const auto field = element(bytes, fieldOffset, entry.end);
                    if (field.id == 0xd7) track.number = readUnsigned(bytes, field);
                    if (field.id == 0x83) track.type = readUnsigned(bytes, field);
                    if (field.id == 0x86) track.codecId = {reinterpret_cast<const char*>(bytes.data() + field.data), field.end - field.data};
                    if (field.id == 0xe1) {
                        for (auto audioOffset = field.data; audioOffset < field.end;) {
                            const auto audio = element(bytes, audioOffset, field.end);
                            if (audio.id == 0xb5) {
                                require(audio.end - audio.data == 8, "Fixture PCM rate must use a double.");
                                const auto rate = std::bit_cast<double>(readUnsigned(bytes, audio));
                                require(rate >= 1 && rate <= 192000 && static_cast<double>(static_cast<std::int32_t>(rate)) == rate,
                                    "Fixture PCM sample rate must be a positive exact integer.");
                                track.sampleRate = static_cast<std::int32_t>(rate);
                            }
                            if (audio.id == 0x9f) track.channels = readUnsigned(bytes, audio);
                            if (audio.id == 0x6264) track.bitDepth = readUnsigned(bytes, audio);
                            audioOffset = audio.end;
                        }
                    }
                    fieldOffset = field.end;
                }
                result.tracks.push_back(std::move(track));
                cursor = entry.end;
            }
        } else if (top.id == 0x1f43b675) {
            std::optional<std::uint64_t> timestamp;
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(bytes, cursor, top.end);
                if (field.id == 0xe7) { require(!timestamp, "Duplicate authored timeline Cluster timestamp."); timestamp = readUnsigned(bytes, field); }
                cursor = field.end;
            }
            require(timestamp.has_value(), "Authored timeline Cluster lacks Timestamp.");
            for (auto cursor = top.data; cursor < top.end;) {
                const auto field = element(bytes, cursor, top.end);
                if (field.id == 0xa0) result.blocks.push_back(inspectBlock(bytes, field, *timestamp));
                else require(field.id == 0xe7, "Unexpected stale declaration in authored timeline Cluster.");
                cursor = field.end;
            }
        } else throw std::runtime_error{"Rebuilt timeline Segment retained unexpected metadata."};
        offset = top.end;
    }
    require(!result.tracks.empty() && result.timestampScaleNs > 0 && !result.blocks.empty(), "Independent timeline inventory is incomplete.");
    return result;
}

TimelineAuditDecodeInspection inspectTimelineAuditFfmpeg(const TimelineAuditFixture& fixture) {
    const auto before = readFile(fixture.path);
    try {
        AVFormatContext* raw = avformat_alloc_context();
        require(raw != nullptr, "Cannot allocate independent timeline input.");
        raw->error_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
        const auto opened = avformat_open_input(&raw, utf8Path(fixture.path).c_str(), nullptr, nullptr);
        Input input{raw};
        checked(opened, "open independent timeline input");
        checked(avformat_find_stream_info(input.get(), nullptr), "inspect independent timeline streams");
        require(input->nb_streams == 1U + fixture.specification.audio.size(), "Independent timeline inventory changed.");
        TimelineAuditDecodeInspection result;
        result.streams.resize(input->nb_streams);
        std::vector<Codec> codecs;
        Packet packet{av_packet_alloc()};
        Frame frame{av_frame_alloc()};
        require(packet && frame, "Cannot allocate independent timeline packet/frame.");
        for (unsigned int i = 0; i < input->nb_streams; ++i) {
            const auto* stream = input->streams[i];
            require(stream->codecpar->codec_id == (i == 0 ? AV_CODEC_ID_FFV1 : AV_CODEC_ID_PCM_S16LE),
                "Independent timeline codec identity changed.");
            const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
            require(decoder != nullptr, "Independent timeline decoder unavailable.");
            Codec codec{avcodec_alloc_context3(decoder)};
            require(codec != nullptr, "Cannot allocate independent timeline decoder.");
            checked(avcodec_parameters_to_context(codec.get(), stream->codecpar), "copy independent timeline decoder parameters");
            codec->pkt_timebase = stream->time_base;
            codec->thread_count = 1;
            codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
            codec->error_concealment = 0;
            if (i != 0) codec->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;
            checked(avcodec_open2(codec.get(), decoder, nullptr), "open independent timeline decoder");
            codecs.push_back(std::move(codec));
            result.streams[i].streamIndex = static_cast<std::int32_t>(i);
            result.streams[i].codecName = avcodec_get_name(stream->codecpar->codec_id);
            result.streams[i].timeBaseNum = stream->time_base.num;
            result.streams[i].timeBaseDen = stream->time_base.den;
        }
        const auto receive = [&](std::size_t streamIndex) {
            bool progress = false;
            auto& stream = result.streams[streamIndex];
            for (;;) {
                const auto status = avcodec_receive_frame(codecs[streamIndex].get(), frame.get());
                if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return std::pair{status, progress};
                checked(status, "receive independent timeline frame");
                progress = true;
                stream.frames.push_back(observeFrame(*frame, streamIndex == 0, stream.frames.size()));
                av_frame_unref(frame.get());
            }
        };
        for (;;) {
            const auto status = av_read_frame(input.get(), packet.get());
            if (status == AVERROR_EOF) { result.demuxEof = true; break; }
            checked(status, "demux independent timeline packet");
            require(packet->stream_index >= 0 && static_cast<unsigned int>(packet->stream_index) < input->nb_streams
                && packet->size > 0, "Independent timeline packet has an unexpected extent/stream.");
            const auto streamIndex = static_cast<std::size_t>(packet->stream_index);
            TimelineAuditPacketObservation observation;
            observation.streamIndex = packet->stream_index;
            observation.pts = optionalPts(packet->pts);
            observation.duration = packet->duration;
            observation.position = packet->pos;
            observation.payload = Bytes{packet->data, packet->data + packet->size};
            std::size_t sideSize = 0;
            if (const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &sideSize)) {
                require(sideSize >= 10, "Independent timeline packet has incomplete skip data.");
                observation.leadingSkip = AV_RL32(side);
                observation.trailingSkip = AV_RL32(side + 4);
            }
            result.packets.push_back(std::move(observation));
            for (;;) {
                const auto sent = avcodec_send_packet(codecs[streamIndex].get(), packet.get());
                if (sent == AVERROR(EAGAIN)) { require(receive(streamIndex).second, "Independent timeline send made no progress."); continue; }
                checked(sent, "send independent timeline packet");
                break;
            }
            av_packet_unref(packet.get());
            static_cast<void>(receive(streamIndex));
        }
        for (std::size_t i = 0; i < codecs.size(); ++i) {
            for (;;) {
                const auto sent = avcodec_send_packet(codecs[i].get(), nullptr);
                if (sent == AVERROR(EAGAIN)) { require(receive(i).second, "Independent timeline flush made no progress."); continue; }
                checked(sent, "flush independent timeline decoder");
                break;
            }
            result.streams[i].drainedEof = receive(i).first == AVERROR_EOF;
        }
        result.allPayloadsMatch = true;
        std::vector<std::size_t> packetOrdinals(result.streams.size());
        for (const auto& observation : result.packets) {
            const auto index = static_cast<std::size_t>(observation.streamIndex);
            const auto ordinal = packetOrdinals[index]++;
            if (index == 0) {
                if (ordinal >= fixture.videoPayloads.size() || observation.payload != fixture.videoPayloads[ordinal]) result.allPayloadsMatch = false;
            } else if (ordinal >= fixture.audioSamples[index - 1U].size()
                || observation.payload != encodedPcm(fixture.audioSamples[index - 1U][ordinal])) result.allPayloadsMatch = false;
        }
        if (packetOrdinals[0] != fixture.videoPayloads.size()) result.allPayloadsMatch = false;
        for (std::size_t i = 0; i < fixture.audioSamples.size(); ++i) {
            if (packetOrdinals[i + 1U] != fixture.audioSamples[i].size()) result.allPayloadsMatch = false;
        }
        result.sourceBytesUnchanged = before == readFile(fixture.path);
        return result;
    } catch (...) {
        require(before == readFile(fixture.path), "Failed independent timeline inspection changed source bytes.");
        throw;
    }
}

} // namespace acgv::testmedia
