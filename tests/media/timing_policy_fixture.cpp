#include "timing_policy_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
}

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
constexpr std::uint64_t nanosecondsPerSecond = 1000000000;
constexpr std::uint64_t maxFixtureBytes = 1024U * 1024U;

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
    require(std::filesystem::file_size(path) < maxFixtureBytes, "Timing-policy fixture exceeds its bounded inspection size.");
    std::ifstream input{path, std::ios::binary};
    require(input.is_open(), "Cannot open the timing-policy fixture bytes.");
    Bytes result;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        result.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
        require(result.size() < maxFixtureBytes, "Timing-policy fixture grew beyond its inspection size.");
    }
    require(!input.bad(), "Cannot finish reading the timing-policy fixture bytes.");
    return result;
}

void append(Bytes& target, const Bytes& source) {
    target.insert(target.end(), source.begin(), source.end());
}

Bytes integerBytes(std::uint64_t value) {
    std::size_t width = 1;
    while (width < 8 && value >= (std::uint64_t{1} << (8U * width))) ++width;
    Bytes result;
    for (auto i = width; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(value >> (8U * (i - 1U))));
    }
    return result;
}

Bytes fixedIntegerBytes(std::uint64_t value) {
    Bytes result;
    for (std::size_t i = 8; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(value >> (8U * (i - 1U))));
    }
    return result;
}

Bytes encodedElement(std::uint32_t id, const Bytes& payload) {
    require(payload.size() < maxFixtureBytes, "Timing-policy EBML payload is unexpectedly large.");
    auto result = integerBytes(id);
    std::size_t width = 1;
    while (width < 8 && payload.size() >= ((std::uint64_t{1} << (7U * width)) - 1U)) ++width;
    const auto length = static_cast<std::uint64_t>(payload.size()) | (std::uint64_t{1} << (7U * width));
    for (auto i = width; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(length >> (8U * (i - 1U))));
    }
    append(result, payload);
    return result;
}

Bytes unsignedElement(std::uint32_t id, std::uint64_t value) {
    return encodedElement(id, integerBytes(value));
}

Bytes textElement(std::uint32_t id, std::string_view value) {
    return encodedElement(id, Bytes{value.begin(), value.end()});
}

Bytes ebmlHeader() {
    Bytes fields;
    append(fields, unsignedElement(0x4286, 1)); // EBMLVersion.
    append(fields, unsignedElement(0x42f7, 1)); // EBMLReadVersion.
    append(fields, unsignedElement(0x42f2, 4)); // EBMLMaxIDLength.
    append(fields, unsignedElement(0x42f3, 8)); // EBMLMaxSizeLength.
    append(fields, textElement(0x4282, "matroska"));
    append(fields, unsignedElement(0x4287, 4)); // DocTypeVersion supports padding/delay.
    append(fields, unsignedElement(0x4285, 2));
    return encodedElement(0x1a45dfa3, fields);
}

Bytes audioTracks(const TimingPolicySpec& spec) {
    Bytes audio;
    append(audio, encodedElement(0xb5, fixedIntegerBytes(std::bit_cast<std::uint64_t>(static_cast<double>(spec.sampleRate)))));
    append(audio, unsignedElement(0x9f, 1));
    append(audio, unsignedElement(0x6264, 16));
    Bytes track;
    append(track, unsignedElement(0xd7, 1));
    append(track, unsignedElement(0x73c5, 1));
    append(track, unsignedElement(0x83, 2));
    append(track, unsignedElement(0x9c, 0));
    append(track, textElement(0x86, "A_PCM/INT/LIT"));
    append(track, unsignedElement(0x56aa, spec.codecDelayNs));
    append(track, encodedElement(0xe1, audio));
    return encodedElement(0x1654ae6b, encodedElement(0xae, track));
}

struct Element {
    std::uint64_t id;
    std::size_t payload;
    std::size_t end;
};

// Test-only reader is separate from the writer and from the production EBML
// parser. It obtains original values from each element's physical bytes.
std::uint64_t readVint(const Bytes& bytes, std::size_t& offset, std::size_t end, bool identifier) {
    require(offset < end && end <= bytes.size() && bytes[offset] != 0, "Invalid timing-policy EBML VINT.");
    unsigned width = 1;
    std::uint8_t mask = 0x80;
    while ((bytes[offset] & mask) == 0) {
        mask >>= 1U;
        ++width;
    }
    require(width <= (identifier ? 4U : 8U) && width <= end - offset,
        "Timing-policy EBML VINT exceeds its available header.");
    std::uint64_t value = identifier ? bytes[offset] : bytes[offset] & static_cast<std::uint8_t>(mask - 1U);
    for (unsigned i = 1; i < width; ++i) value = (value << 8U) | bytes[offset + i];
    offset += width;
    require(identifier || value != ((std::uint64_t{1} << (width * 7U)) - 1U),
        "Timing-policy authoring requires finite EBML lengths and track numbers.");
    return value;
}

Element readElement(const Bytes& bytes, std::size_t offset, std::size_t end) {
    const auto id = readVint(bytes, offset, end, true);
    const auto length = readVint(bytes, offset, end, false);
    require(length <= end - offset, "Timing-policy EBML extent exceeds its parent.");
    return {id, offset, offset + static_cast<std::size_t>(length)};
}

std::uint64_t readUnsigned(const Bytes& bytes, const Element& field) {
    require(field.end > field.payload && field.end - field.payload <= 8,
        "Timing-policy unsigned field has an invalid width.");
    std::uint64_t value = 0;
    for (auto at = field.payload; at < field.end; ++at) value = (value << 8U) | bytes[at];
    return value;
}

std::int64_t readSigned(const Bytes& bytes, const Element& field) {
    auto bits = readUnsigned(bytes, field);
    const auto width = field.end - field.payload;
    if (width < 8 && (bytes[field.payload] & 0x80U) != 0) {
        bits |= std::numeric_limits<std::uint64_t>::max() << (width * 8U);
    }
    return std::bit_cast<std::int64_t>(bits);
}

std::string readText(const Bytes& bytes, const Element& field) {
    return {reinterpret_cast<const char*>(bytes.data() + field.payload), field.end - field.payload};
}

void inspectAudioFields(const Bytes& bytes, const Element& audio, RawTimingPolicyInspection& result) {
    bool sawRate = false;
    bool sawChannels = false;
    bool sawDepth = false;
    for (auto at = audio.payload; at < audio.end;) {
        const auto field = readElement(bytes, at, audio.end);
        if (field.id == 0xb5) {
            require(!sawRate && field.end - field.payload == 8, "Missing or ambiguous authored sampling-frequency double.");
            const auto rate = std::bit_cast<double>(readUnsigned(bytes, field));
            require(std::isfinite(rate) && rate >= 8000 && rate <= 192000 && std::floor(rate) == rate,
                "Authored sampling frequency is outside the integral test scope.");
            result.sampleRate = static_cast<std::int32_t>(rate);
            sawRate = true;
        } else if (field.id == 0x9f) {
            require(!sawChannels, "Duplicate authored Channels.");
            result.channels = readUnsigned(bytes, field);
            sawChannels = true;
        } else if (field.id == 0x6264) {
            require(!sawDepth, "Duplicate authored BitDepth.");
            result.bitDepth = readUnsigned(bytes, field);
            sawDepth = true;
        }
        at = field.end;
    }
    require(sawRate && sawChannels && sawDepth, "Authored PCM track lacks its explicit audio layout.");
}

void inspectTrack(const Bytes& bytes, const Element& track, RawTimingPolicyInspection& result) {
    bool sawNumber = false;
    bool sawUid = false;
    bool sawCodec = false;
    bool sawType = false;
    bool sawLacing = false;
    bool sawAudio = false;
    for (auto at = track.payload; at < track.end;) {
        const auto field = readElement(bytes, at, track.end);
        switch (field.id) {
        case 0xd7:
            require(!sawNumber, "Duplicate authored TrackNumber.");
            result.trackNumber = readUnsigned(bytes, field);
            sawNumber = true;
            break;
        case 0x73c5:
            require(!sawUid, "Duplicate authored TrackUID.");
            result.trackUid = readUnsigned(bytes, field);
            sawUid = true;
            break;
        case 0x83:
            require(!sawType && readUnsigned(bytes, field) == 2, "Authored track is not one ordinary audio track.");
            sawType = true;
            break;
        case 0x9c:
            require(!sawLacing, "Duplicate authored FlagLacing.");
            result.flagLacing = readUnsigned(bytes, field) != 0;
            sawLacing = true;
            break;
        case 0x86:
            require(!sawCodec, "Duplicate authored CodecID.");
            result.codecId = readText(bytes, field);
            sawCodec = true;
            break;
        case 0x56aa:
            require(!result.codecDelayNs, "Duplicate authored CodecDelay.");
            result.codecDelayNs = readUnsigned(bytes, field);
            break;
        case 0xe1:
            require(!sawAudio, "Duplicate authored Audio settings.");
            inspectAudioFields(bytes, field, result);
            sawAudio = true;
            break;
        default:
            break;
        }
        at = field.end;
    }
    require(sawNumber && sawUid && sawCodec && sawType && sawLacing && sawAudio && result.codecDelayNs,
        "Authored PCM track is missing explicit timing/layout fields.");
}

RawTimingPolicyBlock inspectBlockGroup(const Bytes& bytes, const Element& group, std::uint64_t clusterTime) {
    RawTimingPolicyBlock result;
    result.clusterTimestampTicks = clusterTime;
    bool sawBlock = false;
    for (auto at = group.payload; at < group.end;) {
        const auto field = readElement(bytes, at, group.end);
        if (field.id == 0xa1) {
            require(!sawBlock, "Duplicate authored Block in one BlockGroup.");
            auto cursor = field.payload;
            result.blockPosition = static_cast<std::int64_t>(cursor);
            result.trackNumber = readVint(bytes, cursor, field.end, false);
            require(field.end - cursor >= 4, "Authored PCM Block has no complete header/payload.");
            const auto timestamp = static_cast<std::uint16_t>((static_cast<std::uint32_t>(bytes[cursor]) << 8U) | bytes[cursor + 1U]);
            result.relativeTimestampTicks = std::bit_cast<std::int16_t>(timestamp);
            result.flags = bytes[cursor + 2U];
            require((result.flags & 0x06U) == 0, "Timing-policy authoring unexpectedly produced a lace.");
            cursor += 3U;
            result.payload.assign(bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
                bytes.begin() + static_cast<std::ptrdiff_t>(field.end));
            sawBlock = true;
        } else if (field.id == 0x75a2) {
            require(!result.discardPaddingNs, "Duplicate authored DiscardPadding in one BlockGroup.");
            result.discardPaddingNs = readSigned(bytes, field);
        }
        at = field.end;
    }
    require(sawBlock, "Authored BlockGroup has no PCM Block.");
    return result;
}

struct InputCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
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

std::optional<std::int64_t> optionalPts(std::int64_t value) {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional<std::int64_t>{value};
}

TimingSkipObservation inspectSkip(const std::uint8_t* bytes, std::size_t count) {
    if (bytes == nullptr) return {};
    require(count >= 10, "Timing-policy inspector received incomplete skip-samples side data.");
    return {true, count, AV_RL32(bytes), AV_RL32(bytes + 4), bytes[8], bytes[9]};
}

} // namespace

TimingPolicyFixture writeTimingPolicyFixture(const std::filesystem::path& path, const TimingPolicySpec& spec) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing timing-policy fixture.");
    require(spec.sampleRate >= 8000 && spec.sampleRate <= 192000,
        "Timing-policy authoring sample rate is outside 8k..192k.");
    require(spec.timestampScaleNs == 1 || spec.timestampScaleNs == 1000000,
        "Timing-policy authoring supports explicit 1ns or 1ms ticks.");
    require(spec.codecDelayNs <= nanosecondsPerSecond, "Timing-policy authoring CodecDelay exceeds one second.");
    const auto paddingMagnitude = spec.discardPaddingNs < 0
        ? std::uint64_t{0} - static_cast<std::uint64_t>(spec.discardPaddingNs)
        : static_cast<std::uint64_t>(spec.discardPaddingNs);
    const auto rate = static_cast<std::uint64_t>(spec.sampleRate);
    require(spec.allowOversizedPadding || paddingMagnitude <= (timingPolicySamplesPerBlock * nanosecondsPerSecond) / rate,
        "Timing-policy authored padding must fit the first 96-sample Block.");
    require(paddingMagnitude <= (std::numeric_limits<std::uint64_t>::max() - (nanosecondsPerSecond - 1U)) / rate,
        "Timing-policy oversized-padding sample calculation would overflow.");
    const auto silence = std::min<std::uint64_t>(timingPolicySamplesPerBlock,
        (paddingMagnitude * rate + nanosecondsPerSecond - 1U) / nanosecondsPerSecond);
    TimingPolicyFixture fixture;
    fixture.path = path;
    fixture.authored = spec;
    fixture.authoredSilenceSamplesFirstBlock = static_cast<std::uint32_t>(silence);
    Bytes info;
    append(info, unsignedElement(0x2ad7b1, spec.timestampScaleNs));
    append(info, textElement(0x4d80, "acgv independent timing author"));
    append(info, textElement(0x5741, "acgv independent timing author"));
    Bytes segment = encodedElement(0x1549a966, info);
    append(segment, audioTracks(spec));
    const auto tickDenominator = rate * spec.timestampScaleNs;
    for (std::size_t i = 0; i < timingPolicyBlockCount; ++i) {
        const auto numerator = static_cast<std::uint64_t>(i) * timingPolicySamplesPerBlock * nanosecondsPerSecond;
        fixture.authoredBlockTimestampTicks[i] = nanosecondsPerSecond / spec.timestampScaleNs
            + (numerator + tickDenominator / 2U) / tickDenominator;
        Bytes payload;
        for (std::size_t j = 0; j < timingPolicySamplesPerBlock; ++j) {
            const bool silent = i == 0 && ((spec.discardPaddingNs < 0 && j < silence)
                || (spec.discardPaddingNs > 0 && j >= timingPolicySamplesPerBlock - silence));
            const auto marker = static_cast<std::int16_t>(100U + i * timingPolicySamplesPerBlock + j);
            const auto sample = silent ? std::int16_t{0} : marker;
            fixture.authoredSamples[i][j] = sample;
            const auto bits = std::bit_cast<std::uint16_t>(sample);
            payload.push_back(static_cast<std::uint8_t>(bits & 0xffU));
            payload.push_back(static_cast<std::uint8_t>(bits >> 8U));
        }
        // One independent PCM frame per BlockGroup. A separate Cluster keeps
        // relative Block ticks at zero even with a 1ns TimestampScale.
        Bytes block{0x81, 0, 0, 0};
        append(block, payload);
        Bytes group = encodedElement(0xa1, block);
        if (i == 0) {
            append(group, encodedElement(0x75a2, fixedIntegerBytes(std::bit_cast<std::uint64_t>(spec.discardPaddingNs))));
        }
        Bytes cluster = unsignedElement(0xe7, fixture.authoredBlockTimestampTicks[i]);
        append(cluster, encodedElement(0xa0, group));
        append(segment, encodedElement(0x1f43b675, cluster));
    }
    auto bytes = ebmlHeader();
    append(bytes, encodedElement(0x18538067, segment));
    require(bytes.size() < maxFixtureBytes, "Timing-policy authoring exceeded its expected file size.");
    std::ofstream output{path, std::ios::binary};
    require(output.is_open(), "Cannot create timing-policy fixture.");
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(static_cast<bool>(output), "Cannot finish writing timing-policy fixture.");
    return fixture;
}

RawTimingPolicyInspection inspectTimingPolicyContainer(const std::filesystem::path& path) {
    const auto bytes = readFile(path);
    const auto header = readElement(bytes, 0, bytes.size());
    require(header.id == 0x1a45dfa3, "Timing-policy container lacks an EBML header.");
    bool matroska = false;
    for (auto at = header.payload; at < header.end;) {
        const auto field = readElement(bytes, at, header.end);
        if (field.id == 0x4282) matroska = readText(bytes, field) == "matroska";
        at = field.end;
    }
    require(matroska, "Timing-policy container declares an unexpected DocType.");
    const auto segment = readElement(bytes, header.end, bytes.size());
    require(segment.id == 0x18538067 && segment.end == bytes.size(), "Timing-policy container lacks one finite complete Segment.");
    RawTimingPolicyInspection result;
    result.finiteSegment = true;
    bool sawInfo = false;
    bool sawTrack = false;
    for (auto at = segment.payload; at < segment.end;) {
        const auto top = readElement(bytes, at, segment.end);
        if (top.id == 0x1549a966) {
            require(!sawInfo, "Timing-policy container has ambiguous Info elements.");
            bool sawScale = false;
            for (auto cursor = top.payload; cursor < top.end;) {
                const auto field = readElement(bytes, cursor, top.end);
                if (field.id == 0x2ad7b1) {
                    require(!sawScale, "Timing-policy container has duplicate TimestampScale.");
                    result.timestampScaleNs = readUnsigned(bytes, field);
                    sawScale = true;
                }
                cursor = field.end;
            }
            require(sawScale && result.timestampScaleNs != 0, "Timing-policy container lacks its explicit positive TimestampScale.");
            sawInfo = true;
        } else if (top.id == 0x1654ae6b) {
            for (auto cursor = top.payload; cursor < top.end;) {
                const auto entry = readElement(bytes, cursor, top.end);
                require(entry.id == 0xae && !sawTrack, "Timing-policy container must have exactly one authored TrackEntry.");
                inspectTrack(bytes, entry, result);
                sawTrack = true;
                cursor = entry.end;
            }
        } else if (top.id == 0x1f43b675) {
            std::optional<std::uint64_t> clusterTime;
            std::vector<Element> groups;
            for (auto cursor = top.payload; cursor < top.end;) {
                const auto field = readElement(bytes, cursor, top.end);
                if (field.id == 0xe7) {
                    require(!clusterTime, "Timing-policy container has duplicate Cluster timestamps.");
                    clusterTime = readUnsigned(bytes, field);
                } else if (field.id == 0xa0) {
                    groups.push_back(field);
                }
                cursor = field.end;
            }
            require(clusterTime.has_value() && !groups.empty(), "Timing-policy Cluster lacks a timestamp or BlockGroup.");
            for (const auto& group : groups) result.blocks.push_back(inspectBlockGroup(bytes, group, *clusterTime));
        }
        at = top.end;
    }
    require(sawInfo && sawTrack && result.blocks.size() == timingPolicyBlockCount,
        "Timing-policy container differs from its four-Block authoring structure.");
    require(readFile(path) == bytes, "Independent raw timing-policy inspection changed its source file.");
    return result;
}

TimingPolicyDecodeInspection inspectTimingPolicyFfmpeg(const std::filesystem::path& path, bool manualSkip) {
    const auto before = readFile(path);
    AVFormatContext* raw = avformat_alloc_context();
    require(raw != nullptr, "Cannot allocate timing-policy inspector input.");
    raw->error_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    const auto opened = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    std::unique_ptr<AVFormatContext, InputCloser> input{raw};
    checked(opened, "open timing-policy fixture independently");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect timing-policy fixture streams");
    require(input->nb_streams == 1 && input->streams[0]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO
        && input->streams[0]->codecpar->codec_id == AV_CODEC_ID_PCM_S16LE
        && input->streams[0]->codecpar->ch_layout.nb_channels == 1,
        "Independent timing-policy inspector requires the authored mono S16 PCM stream.");
    const auto* stream = input->streams[0];
    const auto* decoder = avcodec_find_decoder(AV_CODEC_ID_PCM_S16LE);
    require(decoder != nullptr, "Required PCM decoder is unavailable; timing-policy fixture inspection cannot pass.");
    std::unique_ptr<AVCodecContext, CodecCloser> codec{avcodec_alloc_context3(decoder)};
    std::unique_ptr<AVPacket, PacketCloser> packet{av_packet_alloc()};
    std::unique_ptr<AVFrame, FrameCloser> frame{av_frame_alloc()};
    require(codec && packet && frame, "Cannot allocate timing-policy inspection codec buffers.");
    checked(avcodec_parameters_to_context(codec.get(), stream->codecpar), "copy timing-policy inspector parameters");
    codec->pkt_timebase = stream->time_base;
    codec->thread_count = 1;
    codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    codec->error_concealment = 0;
    if (manualSkip) codec->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;
    checked(avcodec_open2(codec.get(), decoder, nullptr), "open timing-policy inspector decoder");
    TimingPolicyDecodeInspection result;
    result.formatName = input->iformat->name;
    result.codecName = avcodec_get_name(stream->codecpar->codec_id);
    result.timeBaseNum = stream->time_base.num;
    result.timeBaseDen = stream->time_base.den;
    result.sampleRate = stream->codecpar->sample_rate;
    result.initialPadding = stream->codecpar->initial_padding;
    result.trailingPadding = stream->codecpar->trailing_padding;
    result.seekPreroll = stream->codecpar->seek_preroll;
    result.decoderDelay = codec->delay;
    result.manualSkip = manualSkip;
    const auto drain = [&]() {
        std::size_t produced = 0;
        for (;;) {
            const auto received = avcodec_receive_frame(codec.get(), frame.get());
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) return std::pair{received, produced};
            checked(received, "independently decode timing-policy PCM samples");
            require(result.frames.size() < 128 && frame->format == AV_SAMPLE_FMT_S16
                && frame->ch_layout.nb_channels == 1 && frame->nb_samples > 0 && frame->nb_samples <= 4096
                && frame->data[0] != nullptr && frame->decode_error_flags == 0
                && (frame->flags & AV_FRAME_FLAG_CORRUPT) == 0,
                "Independent timing-policy decode violated the authored PCM layout or integrity.");
            TimingFrameObservation observation;
            observation.pts = optionalPts(frame->pts);
            observation.bestEffortPts = optionalPts(frame->best_effort_timestamp);
            observation.timeBaseNum = frame->time_base.num;
            observation.timeBaseDen = frame->time_base.den;
            observation.sampleRate = frame->sample_rate;
            if (const auto* side = av_frame_get_side_data(frame.get(), AV_FRAME_DATA_SKIP_SAMPLES)) {
                observation.skip = inspectSkip(side->data, side->size);
            }
            observation.samples.resize(static_cast<std::size_t>(frame->nb_samples));
            std::memcpy(observation.samples.data(), frame->data[0], observation.samples.size() * sizeof(std::int16_t));
            result.frames.push_back(std::move(observation));
            av_frame_unref(frame.get());
            ++produced;
        }
    };
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) {
            result.demuxEof = true;
            break;
        }
        checked(read, "independently demux timing-policy PCM packet");
        require(result.packets.size() < 128 && packet->stream_index == 0 && packet->size > 0 && packet->data != nullptr,
            "Timing-policy demux output exceeds the authored packet scope.");
        TimingPacketObservation observation;
        observation.pts = optionalPts(packet->pts);
        observation.dts = optionalPts(packet->dts);
        observation.duration = packet->duration;
        observation.position = packet->pos;
        observation.payload.assign(packet->data, packet->data + packet->size);
        std::size_t sideSize = 0;
        const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &sideSize);
        observation.skip = inspectSkip(side, sideSize);
        result.packets.push_back(std::move(observation));
        for (;;) {
            const auto sent = avcodec_send_packet(codec.get(), packet.get());
            if (sent == AVERROR(EAGAIN)) {
                require(drain().second > 0, "Timing-policy inspector send/receive made no progress.");
                continue;
            }
            checked(sent, "send independent timing-policy PCM packet");
            break;
        }
        av_packet_unref(packet.get());
        static_cast<void>(drain());
    }
    for (;;) {
        const auto sent = avcodec_send_packet(codec.get(), nullptr);
        if (sent == AVERROR(EAGAIN)) {
            require(drain().second > 0, "Timing-policy inspector flush made no progress.");
            continue;
        }
        checked(sent, "flush independent timing-policy PCM decoder");
        break;
    }
    result.drainedEof = drain().first == AVERROR_EOF;
    require(result.drainedEof, "Timing-policy inspector did not reach actual drained EOF.");
    input.reset();
    result.sourceBytesUnchanged = readFile(path) == before;
    require(result.sourceBytesUnchanged, "Independent timing-policy decoding changed its source file.");
    return result;
}

} // namespace acgv::testmedia
