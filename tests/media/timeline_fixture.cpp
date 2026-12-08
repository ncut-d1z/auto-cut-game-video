#include "timeline_fixture.hpp"
#include "fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
}

#include <array>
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
using Input = std::unique_ptr<AVFormatContext, InputCloser>;
using Packet = std::unique_ptr<AVPacket, PacketCloser>;

Input openInput(const std::filesystem::path& path) {
    AVFormatContext* raw = nullptr;
    const auto status = avformat_open_input(&raw, utf8Path(path).c_str(), nullptr, nullptr);
    Input input{raw};
    checked(status, "open local timeline fixture");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect local timeline fixture");
    require(input->nb_streams == 1 && input->streams[0]->codecpar->codec_id == AV_CODEC_ID_FFV1,
            "Timeline fixture must contain its one authored FFV1 video stream.");
    return input;
}

std::optional<std::int64_t> optionalPts(std::int64_t value) {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional<std::int64_t>{value};
}

} // namespace

TimelineFixture writeTimelineFixture(const std::filesystem::path& path,
    const std::vector<std::optional<std::int64_t>>& ptsMilliseconds) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing timeline fixture.");
    require(!ptsMilliseconds.empty() && ptsMilliseconds.size() <= 16,
            "Timeline fixture requires 1..16 authored frames.");
    auto seedPath = path;
    seedPath += ".seed.mkv";
    FixtureSpec specification;
    specification.ptsMs.clear();
    for (std::size_t index = 0; index < ptsMilliseconds.size(); ++index) {
        specification.ptsMs.push_back(1000 + static_cast<std::int64_t>(index) * 40);
    }
    static_cast<void>(writeFixture(seedPath, specification));
    auto input = openInput(seedPath);
    AVFormatContext* raw = nullptr;
    const auto allocation = avformat_alloc_output_context2(&raw, nullptr, "matroska", utf8Path(path).c_str());
    std::unique_ptr<AVFormatContext, OutputCloser> output{raw};
    checked(allocation, "allocate timeline muxer");
    require(output != nullptr, "Timeline muxer returned no context.");
    output->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    auto* stream = avformat_new_stream(output.get(), nullptr);
    require(stream != nullptr, "Cannot allocate timeline fixture stream.");
    checked(avcodec_parameters_copy(stream->codecpar, input->streams[0]->codecpar), "copy timeline video parameters");
    stream->codecpar->codec_tag = 0;
    stream->time_base = AVRational{1, 1000};
    stream->avg_frame_rate = input->streams[0]->avg_frame_rate;
    stream->sample_aspect_ratio = input->streams[0]->sample_aspect_ratio;
    checked(avio_open(&output->pb, utf8Path(path).c_str(), AVIO_FLAG_WRITE), "create timeline fixture IO");
    checked(avformat_write_header(output.get(), nullptr), "write timeline fixture header");
    TimelineFixture result{path, stream->time_base.num, stream->time_base.den, {}};
    for (const auto pts : ptsMilliseconds) {
        result.authoredPts.push_back(pts ? std::optional<std::int64_t>{
            av_rescale_q(*pts, AVRational{1, 1000}, stream->time_base)} : std::nullopt);
    }
    Packet packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate timeline fixture packet.");
    std::size_t index = 0;
    for (;;) {
        const auto status = av_read_frame(input.get(), packet.get());
        if (status == AVERROR_EOF) {
            break;
        }
        checked(status, "read authored timeline seed packet");
        require(index < result.authoredPts.size(), "Timeline seed contains more packets than authored frames.");
        packet->pts = result.authoredPts[index].value_or(AV_NOPTS_VALUE);
        packet->dts = packet->pts;
        packet->duration = av_rescale_q(40, AVRational{1, 1000}, stream->time_base);
        packet->stream_index = stream->index;
        checked(av_interleaved_write_frame(output.get(), packet.get()), "mux requested timeline timestamp");
        av_packet_unref(packet.get());
        ++index;
    }
    require(index == ptsMilliseconds.size(), "Timeline seed lost an authored frame.");
    checked(av_write_trailer(output.get()), "finish timeline fixture");
    checked(avio_closep(&output->pb), "close timeline fixture IO");
    return result;
}

InspectedTimeline inspectTimelineFixture(const std::filesystem::path& path) {
    auto input = openInput(path);
    const auto* stream = input->streams[0];
    const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    require(decoder != nullptr, "The required FFV1 decoder is absent; anomaly coverage is not passed.");
    std::unique_ptr<AVCodecContext, CodecCloser> codec{avcodec_alloc_context3(decoder)};
    Packet packet{av_packet_alloc()};
    std::unique_ptr<AVFrame, FrameCloser> frame{av_frame_alloc()};
    require(codec && packet && frame, "Cannot allocate independent timeline inspection resources.");
    checked(avcodec_parameters_to_context(codec.get(), stream->codecpar), "copy inspector codec parameters");
    codec->pkt_timebase = stream->time_base;
    codec->thread_count = 1;
    checked(avcodec_open2(codec.get(), decoder, nullptr), "open independent FFV1 decoder");
    InspectedTimeline result{stream->time_base.num, stream->time_base.den, {}, {}};
    const auto drain = [&]() {
        std::size_t produced = 0;
        for (;;) {
            const auto received = avcodec_receive_frame(codec.get(), frame.get());
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) {
                return std::pair{received, produced};
            }
            checked(received, "independently decode timeline frame");
            require(frame->format == AV_PIX_FMT_BGR0 && frame->width == 65 && frame->height == 49 && frame->data[0],
                    "Independent FFV1 decode lost the authored raw raster.");
            result.frames.push_back({optionalPts(frame->pts), optionalPts(frame->best_effort_timestamp), frame->data[0][0]});
            ++produced;
            av_frame_unref(frame.get());
        }
    };
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) {
            break;
        }
        checked(read, "independently read timeline packet");
        require(packet->stream_index == 0, "Timeline inspector encountered an unexpected stream.");
        result.packetPts.push_back(optionalPts(packet->pts));
        for (;;) {
            const auto sent = avcodec_send_packet(codec.get(), packet.get());
            if (sent == AVERROR(EAGAIN)) {
                require(drain().second > 0, "Independent timeline decoder made no send/receive progress.");
                continue;
            }
            checked(sent, "send timeline packet to independent decoder");
            break;
        }
        av_packet_unref(packet.get());
        static_cast<void>(drain());
    }
    for (;;) {
        const auto sent = avcodec_send_packet(codec.get(), nullptr);
        if (sent == AVERROR(EAGAIN)) {
            require(drain().second > 0, "Independent timeline decoder made no drain progress.");
            continue;
        }
        checked(sent, "flush independent timeline decoder");
        break;
    }
    require(drain().first == AVERROR_EOF, "Independent timeline decoder did not reach drained EOF.");
    return result;
}

} // namespace acgv::testmedia
