#include "start_evidence_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/mathematics.h>
}

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace acgv::testmedia {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error{message};
    }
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
            if (context->pb != nullptr) {
                static_cast<void>(avio_closep(&context->pb));
            }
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

std::optional<std::int64_t> optionalPts(std::int64_t value) {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional<std::int64_t>{value};
}

struct Element {
    std::uint64_t id;
    std::size_t payload;
    std::size_t end;
};

Element element(const std::vector<std::uint8_t>& bytes, std::size_t at, std::size_t end) {
    require(at < end, "Missing fixture EBML element.");
    const auto vint = [&](bool identifier, std::size_t& offset) {
        require(offset < end && bytes[offset] != 0, "Invalid fixture EBML VINT.");
        unsigned width = 1;
        std::uint8_t mask = 0x80;
        while ((bytes[offset] & mask) == 0) {
            mask >>= 1;
            ++width;
        }
        require(width <= (identifier ? 4U : 8U) && width <= end - offset, "Oversized fixture EBML VINT.");
        std::uint64_t result = identifier ? bytes[offset] : bytes[offset] & static_cast<std::uint8_t>(mask - 1U);
        for (unsigned i = 1; i < width; ++i) {
            result = (result << 8U) | bytes[offset + i];
        }
        offset += width;
        if (!identifier) {
            require(result != ((std::uint64_t{1} << (width * 7U)) - 1U), "Fixture mutation requires finite EBML lengths.");
        }
        return result;
    };
    const auto id = vint(true, at);
    const auto length = vint(false, at);
    require(length <= end - at, "Fixture EBML extent exceeds the physical file.");
    return {id, at, at + static_cast<std::size_t>(length)};
}

void makeLeadingDiscard(const std::filesystem::path& path, const std::vector<std::int64_t>& expected) {
    if (expected.empty()) {
        return;
    }
    std::ifstream input{path, std::ios::binary};
    require(input.is_open(), "Cannot open PCM fixture for its signed-padding construction.");
    std::vector<std::uint8_t> bytes;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        bytes.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
    }
    require(!input.bad() && bytes.size() < 1024U * 1024U, "PCM fixture is unexpectedly large or unreadable.");
    input.close();
    std::size_t changed = 0;
    const auto visit = [&](const auto& self, std::size_t at, std::size_t end, unsigned depth) -> void {
        require(depth <= 3, "Unexpected fixture EBML nesting.");
        while (at < end) {
            const auto current = element(bytes, at, end);
            if (current.id == 0x18538067 || current.id == 0x1F43B675 || current.id == 0xA0) {
                self(self, current.payload, current.end, depth + 1U);
            } else if (current.id == 0x75A2) {
                const auto width = current.end - current.payload;
                require(width > 0 && width <= 8 && (bytes[current.payload] & 0x80U) == 0,
                        "Expected a positive signed DiscardPadding payload.");
                std::uint64_t positive = 0;
                for (auto i = current.payload; i < current.end; ++i) {
                    positive = (positive << 8U) | bytes[i];
                }
                require(changed < expected.size() && expected[changed] > 0
                        && positive == static_cast<std::uint64_t>(expected[changed]),
                        "Independent EBML inspection did not find the authored padding duration.");
                auto negativeBits = std::uint64_t{0} - positive;
                for (auto i = current.end; i > current.payload; --i) {
                    bytes[i - 1U] = static_cast<std::uint8_t>(negativeBits & 0xFFU);
                    negativeBits >>= 8U;
                }
                ++changed;
            }
            at = current.end;
        }
    };
    visit(visit, 0, bytes.size(), 0);
    require(changed == expected.size(), "Fixture did not preserve each authored DiscardPadding element.");
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    require(output.is_open(), "Cannot write the fixture's same-length signed padding.");
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(output), "Cannot finish the fixture's signed-padding construction.");
}

using ByteVector = std::vector<std::uint8_t>;

ByteVector fileBytes(const std::filesystem::path& path) {
    std::ifstream input{path, std::ios::binary};
    require(input.is_open(), "Cannot read the PCM fixture container.");
    ByteVector result;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        result.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
    }
    require(!input.bad() && result.size() < 1024U * 1024U, "PCM fixture is unexpectedly large or unreadable.");
    return result;
}

void append(ByteVector& target, const ByteVector& source) {
    target.insert(target.end(), source.begin(), source.end());
}

void appendRange(ByteVector& target, const ByteVector& source, std::size_t start, std::size_t end) {
    require(start <= end && end <= source.size(), "Invalid PCM fixture EBML copy range.");
    target.insert(target.end(), source.begin() + static_cast<std::ptrdiff_t>(start),
                  source.begin() + static_cast<std::ptrdiff_t>(end));
}

ByteVector encodedElement(std::uint32_t id, const ByteVector& payload) {
    ByteVector result;
    std::size_t width = 1;
    while (width < 4 && id >= (std::uint64_t{1} << (8U * width))) ++width;
    for (auto i = width; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(id >> (8U * (i - 1U))));
    }
    width = 1;
    while (width < 8 && payload.size() >= ((std::uint64_t{1} << (7U * width)) - 1U)) ++width;
    require(payload.size() < ((std::uint64_t{1} << (7U * width)) - 1U), "PCM fixture EBML payload is too large.");
    const auto size = static_cast<std::uint64_t>(payload.size()) | (std::uint64_t{1} << (7U * width));
    for (auto i = width; i > 0; --i) {
        result.push_back(static_cast<std::uint8_t>(size >> (8U * (i - 1U))));
    }
    append(result, payload);
    return result;
}

std::vector<ByteVector> pcmPacketBytes(const std::filesystem::path& path) {
    AVFormatContext* raw = nullptr;
    const auto opened = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    std::unique_ptr<AVFormatContext, InputCloser> input{raw};
    checked(opened, "open authored PCM for byte-preserving lace construction");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect authored PCM for lace construction");
    require(input->nb_streams == 1 && input->streams[0]->codecpar->codec_id == AV_CODEC_ID_PCM_S16LE
        && input->streams[0]->codecpar->sample_rate == 48000
        && input->streams[0]->codecpar->ch_layout.nb_channels == 1,
        "PCM lace construction requires its one 48kHz mono S16 track.");
    std::unique_ptr<AVPacket, PacketCloser> packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate PCM lace comparison packet.");
    std::vector<ByteVector> result;
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) break;
        checked(read, "read PCM packet for byte-preserving lace construction");
        require(packet->stream_index == 0 && packet->size == 192 && packet->data != nullptr,
            "PCM lace input differs from its 96-sample authoring plan.");
        result.emplace_back(packet->data, packet->data + packet->size);
        av_packet_unref(packet.get());
    }
    require(result.size() == 2, "PCM lace construction must preserve exactly two coded pictures.");
    return result;
}

ByteVector lacedPcmContainer(const ByteVector& control, const std::vector<ByteVector>& packets,
    std::uint32_t leadingSkip, std::uint32_t trailingSkip, bool nanosecondUnlaced = false) {
    const auto header = element(control, 0, control.size());
    require(header.id == 0x1a45dfa3, "PCM lace control has no EBML header.");
    const auto segment = element(control, header.end, control.size());
    require(segment.id == 0x18538067 && segment.end == control.size(), "PCM lace control has no complete finite Segment.");
    ByteVector info;
    ByteVector tracks;
    for (auto at = segment.payload; at < segment.end;) {
        const auto top = element(control, at, segment.end);
        if (top.id == 0x1549a966) {
            require(info.empty(), "PCM lace control contains duplicate Info.");
            ByteVector contents;
            for (auto cursor = top.payload; cursor < top.end;) {
                const auto field = element(control, cursor, top.end);
                if (field.id != 0xbf && field.id != 0x4489
                    && !(nanosecondUnlaced && field.id == 0x2ad7b1)) {
                    appendRange(contents, control, cursor, field.end);
                }
                cursor = field.end;
            }
            if (nanosecondUnlaced) append(contents, encodedElement(0x2ad7b1, {1}));
            info = encodedElement(0x1549a966, contents);
        } else if (top.id == 0x1654ae6b) {
            require(tracks.empty(), "PCM lace control contains duplicate Tracks.");
            ByteVector contents;
            std::size_t count = 0;
            for (auto cursor = top.payload; cursor < top.end;) {
                const auto entry = element(control, cursor, top.end);
                require(entry.id == 0xae, "PCM lace control contains an unexpected Tracks child.");
                ++count;
                ByteVector fields;
                for (auto fieldAt = entry.payload; fieldAt < entry.end;) {
                    const auto field = element(control, fieldAt, entry.end);
                    if (field.id != 0xbf && field.id != 0x9c && field.id != 0x23e383 && field.id != 0x234e7a) {
                        appendRange(fields, control, fieldAt, field.end);
                    }
                    fieldAt = field.end;
                }
                append(fields, encodedElement(0x9c, {1})); // Track explicitly permits lacing.
                append(contents, encodedElement(0xae, fields));
                cursor = entry.end;
            }
            require(count == 1, "PCM lace control has more than one authored track.");
            tracks = encodedElement(0x1654ae6b, contents);
        }
        at = top.end;
    }
    require(!info.empty() && !tracks.empty() && packets.size() == 2
        && packets[0].size() == 192 && packets[1].size() == 192, "PCM lace construction lacks its authored inputs.");
    // RFC 9559 10.3.4: fixed lacing carries only count-minus-one; both
    // pictures are 192 bytes. BlockDuration is 4ms, so each lace is 2ms.
    ByteVector block = nanosecondUnlaced ? ByteVector{0x81, 0, 0, 0} : ByteVector{0x81, 0, 0, 0x04, 0x01};
    append(block, packets[0]);
    append(block, packets[1]);
    ByteVector group = encodedElement(0xa1, block);
    append(group, encodedElement(0x9b, nanosecondUnlaced ? ByteVector{0x3d, 0x09, 0x00} : ByteVector{4}));
    if (leadingSkip || trailingSkip) {
        const auto count = leadingSkip ? leadingSkip : trailingSkip;
        const auto nanoseconds = av_rescale_q(count, AVRational{1, 48000}, AVRational{1, 1000000000});
        require(nanoseconds > 0, "PCM lace padding duration must be positive before applying its sign.");
        const auto bits = leadingSkip ? std::uint64_t{0} - static_cast<std::uint64_t>(nanoseconds)
                                      : static_cast<std::uint64_t>(nanoseconds);
        ByteVector padding;
        for (std::size_t i = 8; i > 0; --i) padding.push_back(static_cast<std::uint8_t>(bits >> (8U * (i - 1U))));
        // RFC 9559 5.1.3.5.7 applies this signed duration to the entire
        // Block. A demuxer repeating it on each lace must not establish a
        // falsely empty stream or a later first usable sample.
        append(group, encodedElement(0x75a2, padding));
    }
    ByteVector cluster = encodedElement(0xe7,
        nanosecondUnlaced ? ByteVector{0x3b, 0x9a, 0xca, 0x00} : ByteVector{0x03, 0xe8});
    append(cluster, encodedElement(0xa0, group));
    ByteVector contents;
    append(contents, info);
    append(contents, tracks);
    append(contents, encodedElement(0x1f43b675, cluster));
    ByteVector result;
    appendRange(result, control, 0, header.end);
    append(result, encodedElement(0x18538067, contents));
    return result;
}

} // namespace

std::int16_t pcmMarker(std::uint32_t absoluteSample) noexcept {
    return static_cast<std::int16_t>(100U + absoluteSample % 30000U);
}

void writePcmStartFixture(const std::filesystem::path& path, const PcmStartSpec& spec) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing PCM fixture.");
    require(spec.sampleRate > 0 && spec.samplesPerPacket > 0 && spec.samplesPerPacket <= 4096
        && spec.packetCount <= 16 && spec.startMilliseconds >= 0 && spec.startMilliseconds <= 10000,
        "PCM fixture parameters exceed the bounded authoring scope.");
    require(spec.leadingSkips.empty() || spec.trailingSkips.empty(),
        "Fixture construction intentionally separates beginning and end discard cases.");
    AVFormatContext* raw = nullptr;
    const auto allocated = avformat_alloc_output_context2(&raw, nullptr, "matroska", utf8Path(path).c_str());
    std::unique_ptr<AVFormatContext, OutputCloser> output{raw};
    checked(allocated, "allocate PCM Matroska muxer");
    require(output != nullptr, "PCM muxer allocation returned no context.");
    output->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    auto* stream = avformat_new_stream(output.get(), nullptr);
    require(stream != nullptr, "Cannot allocate PCM fixture stream.");
    stream->time_base = AVRational{1, spec.sampleRate};
    auto* parameters = stream->codecpar;
    parameters->codec_type = AVMEDIA_TYPE_AUDIO;
    parameters->codec_id = spec.pcm24 ? AV_CODEC_ID_PCM_S24LE : AV_CODEC_ID_PCM_S16LE;
    parameters->format = spec.pcm24 ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
    parameters->sample_rate = spec.sampleRate;
    parameters->bits_per_coded_sample = spec.pcm24 ? 24 : 16;
    parameters->bits_per_raw_sample = parameters->bits_per_coded_sample;
    parameters->block_align = spec.pcm24 ? 3 : 2;
    parameters->initial_padding = spec.initialPadding;
    av_channel_layout_default(&parameters->ch_layout, 1);
    checked(avio_open(&output->pb, utf8Path(path).c_str(), AVIO_FLAG_WRITE), "create PCM fixture IO");
    AVDictionary* dictionary = nullptr;
    checked(av_dict_set(&dictionary, "write_crc32", "0", 0), "disable fixture CRC before deterministic mutation");
    const auto header = avformat_write_header(output.get(), &dictionary);
    av_dict_free(&dictionary);
    checked(header, "write PCM fixture header");
    std::vector<std::int64_t> leadingNanoseconds;
    std::unique_ptr<AVPacket, PacketCloser> packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate PCM fixture packet.");
    for (std::uint32_t index = 0; index < spec.packetCount; ++index) {
        const auto leading = index < spec.leadingSkips.size() ? spec.leadingSkips[index] : 0U;
        const auto trailing = index < spec.trailingSkips.size() ? spec.trailingSkips[index] : 0U;
        const int bytesPerSample = spec.pcm24 ? 3 : 2;
        checked(av_new_packet(packet.get(), spec.samplesPerPacket * bytesPerSample), "allocate authored PCM payload");
        for (std::int32_t j = 0; j < spec.samplesPerPacket; ++j) {
            const auto sampleIndex = static_cast<std::uint32_t>(j);
            const auto packetSamples = static_cast<std::uint32_t>(spec.samplesPerPacket);
            const auto silent = sampleIndex < leading || trailing >= packetSamples - sampleIndex;
            const auto sample = silent ? std::uint16_t{0} : static_cast<std::uint16_t>(pcmMarker(index * packetSamples + sampleIndex));
            const auto offset = static_cast<std::size_t>(j) * static_cast<std::size_t>(bytesPerSample);
            AV_WL16(packet->data + offset, sample);
            if (spec.pcm24) {
                packet->data[offset + 2U] = 0;
            }
        }
        if (leading || trailing) {
            auto* skip = av_packet_new_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, 10);
            require(skip != nullptr, "Cannot allocate authored PCM skip side data.");
            std::fill_n(skip, 10, std::uint8_t{0});
            // FFmpeg7.1's MKV muxer preserves only end discard. A same-width
            // signed-element mutation below supplies genuine beginning discard.
            AV_WL32(skip + 4, leading ? leading : trailing);
            if (leading) {
                leadingNanoseconds.push_back(av_rescale_q(leading, AVRational{1, spec.sampleRate}, AVRational{1, 1000000000}));
            }
        }
        packet->pts = av_rescale_q(spec.startMilliseconds, AVRational{1, 1000}, AVRational{1, spec.sampleRate})
            + static_cast<std::int64_t>(index) * spec.samplesPerPacket;
        packet->dts = packet->pts;
        packet->duration = spec.samplesPerPacket;
        packet->stream_index = 0;
        packet->flags = AV_PKT_FLAG_KEY;
        av_packet_rescale_ts(packet.get(), AVRational{1, spec.sampleRate}, stream->time_base);
        checked(av_interleaved_write_frame(output.get(), packet.get()), "mux authored PCM block");
        av_packet_unref(packet.get());
    }
    checked(av_write_trailer(output.get()), "finish PCM fixture");
    checked(avio_closep(&output->pb), "close PCM fixture output");
    makeLeadingDiscard(path, leadingNanoseconds);
}

void writeLacedPcmStartFixture(const std::filesystem::path& path,
    std::uint32_t leadingSkip, std::uint32_t trailingSkip) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing laced PCM fixture.");
    require(leadingSkip <= 96 && trailingSkip <= 96 && (leadingSkip == 0 || trailingSkip == 0),
        "PCM lace padding must be one signed within-Block leading or trailing duration of at most 96 samples.");
    auto controlPath = path;
    controlPath += ".unlaced-control.mkv";
    PcmStartSpec specification;
    specification.packetCount = 2;
    if (leadingSkip) specification.leadingSkips = {leadingSkip};
    if (trailingSkip) specification.trailingSkips = {0, trailingSkip};
    writePcmStartFixture(controlPath, specification);
    const auto beforePackets = pcmPacketBytes(controlPath);
    const auto outputBytes = lacedPcmContainer(fileBytes(controlPath), beforePackets, leadingSkip, trailingSkip);
    {
        std::ofstream output{path, std::ios::binary};
        require(output.is_open(), "Cannot write the laced PCM fixture.");
        output.write(reinterpret_cast<const char*>(outputBytes.data()), static_cast<std::streamsize>(outputBytes.size()));
        output.close();
        require(static_cast<bool>(output), "Cannot finish the laced PCM fixture.");
    }
    require(beforePackets == pcmPacketBytes(path), "Lacing changed authored PCM sample bytes or packet count.");
}

void writeNanosecondPcmStartFixture(const std::filesystem::path& path) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing nanosecond PCM fixture.");
    auto controlPath = path;
    controlPath += ".millisecond-control.mkv";
    PcmStartSpec specification;
    specification.packetCount = 2;
    specification.leadingSkips = {17};
    writePcmStartFixture(controlPath, specification);
    const auto packets = pcmPacketBytes(controlPath);
    const auto outputBytes = lacedPcmContainer(fileBytes(controlPath), packets, 17, 0, true);
    std::ofstream output{path, std::ios::binary};
    require(output.is_open(), "Cannot write the nanosecond PCM fixture.");
    output.write(reinterpret_cast<const char*>(outputBytes.data()), static_cast<std::streamsize>(outputBytes.size()));
    output.close();
    require(static_cast<bool>(output), "Cannot finish the nanosecond PCM fixture.");
}

InspectedPcm inspectPcmStartFixture(const std::filesystem::path& path, bool manualSkip) {
    AVFormatContext* raw = nullptr;
    const auto opened = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    std::unique_ptr<AVFormatContext, InputCloser> input{raw};
    checked(opened, "open independent PCM inspector");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect PCM streams");
    require(input->nb_streams == 1 && input->streams[0]->codecpar->codec_id == AV_CODEC_ID_PCM_S16LE,
        "Independent PCM inspector requires its one mono S16 stream.");
    const auto* stream = input->streams[0];
    const auto* decoder = avcodec_find_decoder(AV_CODEC_ID_PCM_S16LE);
    require(decoder != nullptr, "PCM decoder is unavailable; this test cannot count as passed.");
    std::unique_ptr<AVCodecContext, CodecCloser> codec{avcodec_alloc_context3(decoder)};
    std::unique_ptr<AVPacket, PacketCloser> packet{av_packet_alloc()};
    std::unique_ptr<AVFrame, FrameCloser> frame{av_frame_alloc()};
    require(codec && packet && frame, "Cannot allocate independent PCM inspector.");
    checked(avcodec_parameters_to_context(codec.get(), stream->codecpar), "copy PCM inspector parameters");
    codec->pkt_timebase = stream->time_base;
    codec->thread_count = 1;
    if (manualSkip) {
        codec->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;
    }
    checked(avcodec_open2(codec.get(), decoder, nullptr), "open PCM inspector decoder");
    InspectedPcm result{stream->time_base.num, stream->time_base.den, stream->codecpar->sample_rate,
        stream->codecpar->initial_padding, {}, {}, false};
    const auto drain = [&]() {
        std::size_t produced = 0;
        for (;;) {
            const auto received = avcodec_receive_frame(codec.get(), frame.get());
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) {
                return std::pair{received, produced};
            }
            checked(received, "independently decode PCM samples");
            require(frame->format == AV_SAMPLE_FMT_S16 && frame->ch_layout.nb_channels == 1
                && frame->nb_samples > 0 && frame->nb_samples <= 4096 && frame->data[0] != nullptr,
                "Independent PCM decode violated the authored sample layout.");
            InspectedPcmFrame record{optionalPts(frame->pts), optionalPts(frame->best_effort_timestamp), 0, 0, {}};
            if (const auto* side = av_frame_get_side_data(frame.get(), AV_FRAME_DATA_SKIP_SAMPLES)) {
                require(side->size >= 10, "Malformed skip side data in independent PCM decoding.");
                record.leadingSkip = AV_RL32(side->data);
                record.trailingSkip = AV_RL32(side->data + 4);
            }
            const auto* samples = reinterpret_cast<const std::int16_t*>(frame->data[0]);
            record.samples.assign(samples, samples + frame->nb_samples);
            result.frames.push_back(std::move(record));
            av_frame_unref(frame.get());
            ++produced;
        }
    };
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) {
            break;
        }
        checked(read, "independently demux PCM packet");
        InspectedPcmPacket evidence{optionalPts(packet->pts), 0, 0, packet->pos};
        std::size_t size = 0;
        if (const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &size)) {
            require(size >= 10, "Malformed packet skip side data in independent inspection.");
            evidence.leadingSkip = AV_RL32(side);
            evidence.trailingSkip = AV_RL32(side + 4);
        }
        result.packets.push_back(evidence);
        for (;;) {
            const auto sent = avcodec_send_packet(codec.get(), packet.get());
            if (sent == AVERROR(EAGAIN)) {
                require(drain().second > 0, "Independent PCM send/receive made no progress.");
                continue;
            }
            checked(sent, "send independent PCM packet");
            break;
        }
        av_packet_unref(packet.get());
        static_cast<void>(drain());
    }
    for (;;) {
        const auto sent = avcodec_send_packet(codec.get(), nullptr);
        if (sent == AVERROR(EAGAIN)) {
            require(drain().second > 0, "Independent PCM flush made no progress.");
            continue;
        }
        checked(sent, "flush independent PCM decoder");
        break;
    }
    result.drainedEof = drain().first == AVERROR_EOF;
    require(result.drainedEof, "Independent PCM inspector did not reach actual drained EOF.");
    return result;
}

} // namespace acgv::testmedia
