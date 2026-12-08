#include "metadata_fixture.hpp"
#include "fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
}

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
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

struct InputCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
};
struct CodecCloser {
    void operator()(AVCodecContext* context) const noexcept { avcodec_free_context(&context); }
};
struct FrameCloser {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};
struct PacketCloser {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};
struct OutputCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_free_context(context); }
};
struct IoCloser {
    void operator()(AVIOContext* context) const noexcept {
        if (context != nullptr) {
            av_freep(&context->buffer);
            avio_context_free(&context);
        }
    }
};
using Input = std::unique_ptr<AVFormatContext, InputCloser>;
using Packet = std::unique_ptr<AVPacket, PacketCloser>;

Input openSeed(const std::filesystem::path& path) {
    const auto encoded = path.u8string();
    const std::string filename{reinterpret_cast<const char*>(encoded.data()), encoded.size()};
    AVFormatContext* raw = nullptr;
    const auto result = avformat_open_input(&raw, filename.c_str(), nullptr, nullptr);
    Input input{raw};
    checked(result, "open local generated seed");
    checked(avformat_find_stream_info(input.get(), nullptr), "inspect generated seed");
    require(input->nb_streams == 1, "A seed must contain exactly one authored video stream.");
    return input;
}

struct LocalOutput {
    std::fstream file;
    std::unique_ptr<AVIOContext, IoCloser> io;
    std::unique_ptr<AVFormatContext, OutputCloser> format;

    LocalOutput(const std::filesystem::path& path, const char* formatName) {
        require(!std::filesystem::exists(path), "Refusing to overwrite an existing metadata fixture.");
        file.open(path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
        require(file.is_open(), "Cannot create a metadata fixture file.");
        auto* buffer = static_cast<std::uint8_t*>(av_malloc(4096));
        require(buffer != nullptr, "Cannot allocate metadata fixture IO buffer.");
        io.reset(avio_alloc_context(buffer, 4096, 1, this, nullptr, write, seek));
        if (!io) {
            av_free(buffer);
            throw std::runtime_error{"Cannot allocate metadata fixture IO context."};
        }
        AVFormatContext* raw = nullptr;
        const auto result = avformat_alloc_output_context2(&raw, nullptr, formatName, nullptr);
        format.reset(raw);
        checked(result, "allocate metadata muxer");
        require(format != nullptr, "Metadata muxer allocation returned no context.");
        format->pb = io.get();
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        format->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    }

    static int write(void* opaque, const std::uint8_t* data, int length) noexcept {
        try {
            auto& out = static_cast<LocalOutput*>(opaque)->file;
            out.write(reinterpret_cast<const char*>(data), length);
            return out ? length : AVERROR(EIO);
        } catch (...) {
            return AVERROR(EIO);
        }
    }

    static std::int64_t seek(void* opaque, std::int64_t offset, int whence) noexcept {
        try {
            auto& out = static_cast<LocalOutput*>(opaque)->file;
            if ((whence & AVSEEK_SIZE) != 0) {
                const auto before = out.tellp();
                out.seekp(0, std::ios::end);
                const auto size = out.tellp();
                out.seekp(before);
                return out ? static_cast<std::int64_t>(size) : AVERROR(EIO);
            }
            whence &= ~AVSEEK_FORCE;
            std::ios::seekdir direction;
            switch (whence) {
            case SEEK_SET: direction = std::ios::beg; break;
            case SEEK_CUR: direction = std::ios::cur; break;
            case SEEK_END: direction = std::ios::end; break;
            default: return AVERROR(EINVAL);
            }
            out.seekp(offset, direction);
            return out ? static_cast<std::int64_t>(out.tellp()) : AVERROR(EIO);
        } catch (...) {
            return AVERROR(EIO);
        }
    }

    AVStream* addStream() {
        auto* stream = avformat_new_stream(format.get(), nullptr);
        require(stream != nullptr, "Cannot allocate a metadata fixture stream.");
        return stream;
    }

    AVStream* copyVideo(const AVStream& seed) {
        auto* stream = addStream();
        checked(avcodec_parameters_copy(stream->codecpar, seed.codecpar), "copy seed codec parameters");
        stream->codecpar->codec_tag = 0;
        stream->time_base = seed.time_base;
        stream->avg_frame_rate = seed.avg_frame_rate;
        stream->sample_aspect_ratio = seed.sample_aspect_ratio;
        return stream;
    }

    void header(bool matroska) {
        AVDictionary* options = nullptr;
        if (matroska) {
            checked(av_dict_set(&options, "default_mode", "passthrough", 0), "set default disposition policy");
        }
        const auto result = avformat_write_header(format.get(), &options);
        const auto unused = av_dict_count(options);
        av_dict_free(&options);
        checked(result, "write metadata fixture header");
        require(unused == 0, "A metadata fixture muxer option was not recognized.");
    }

    void finish() {
        checked(av_write_trailer(format.get()), "finish metadata fixture");
        avio_flush(io.get());
        checked(io->error, "metadata fixture output IO");
        file.flush();
        require(static_cast<bool>(file), "Metadata fixture file flush failed.");
    }
};

void tag(AVDictionary** metadata, const char* name, const char* value) {
    checked(av_dict_set(metadata, name, value, 0), "set fixture metadata");
}

void copyVideoPackets(Input& input, LocalOutput& output, AVStream& destination) {
    Packet packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate metadata remux packet.");
    for (;;) {
        const auto read = av_read_frame(input.get(), packet.get());
        if (read == AVERROR_EOF) {
            break;
        }
        checked(read, "read generated video packet");
        av_packet_rescale_ts(packet.get(), input->streams[0]->time_base, destination.time_base);
        packet->stream_index = destination.index;
        checked(av_interleaved_write_frame(output.format.get(), packet.get()), "mux generated video packet");
        av_packet_unref(packet.get());
    }
}

AVStream* addPcm(LocalOutput& output, int channels, const char* language, const char* title) {
    auto* stream = output.addStream();
    stream->time_base = AVRational{1, 48000};
    stream->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    stream->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
    stream->codecpar->format = AV_SAMPLE_FMT_S16;
    stream->codecpar->sample_rate = 48000;
    stream->codecpar->bits_per_coded_sample = 16;
    stream->codecpar->block_align = channels * 2;
    stream->codecpar->bit_rate = 48000 * channels * 16;
    av_channel_layout_default(&stream->codecpar->ch_layout, channels);
    tag(&stream->metadata, "language", language);
    tag(&stream->metadata, "title", title);
    return stream;
}

void writePcm(LocalOutput& output, AVStream& stream, std::int64_t startMs) {
    const auto channels = stream.codecpar->ch_layout.nb_channels;
    constexpr int samples = 1200;
    for (std::int64_t index = 0; index < 3; ++index) {
        Packet packet{av_packet_alloc()};
        require(packet != nullptr, "Cannot allocate PCM fixture packet.");
        checked(av_new_packet(packet.get(), samples * channels * 2), "allocate PCM sample payload");
        std::memset(packet->data, 0, static_cast<std::size_t>(packet->size));
        packet->pts = startMs * 48 + index * samples;
        packet->dts = packet->pts;
        packet->duration = samples;
        packet->flags = AV_PKT_FLAG_KEY;
        av_packet_rescale_ts(packet.get(), AVRational{1, 48000}, stream.time_base);
        packet->stream_index = stream.index;
        checked(av_interleaved_write_frame(output.format.get(), packet.get()), "mux PCM fixture packet");
    }
}

void writeSubtitle(LocalOutput& output, AVStream& stream) {
    constexpr char payload[] = "Synthetic metadata subtitle";
    Packet packet{av_packet_alloc()};
    require(packet != nullptr, "Cannot allocate subtitle fixture packet.");
    checked(av_new_packet(packet.get(), static_cast<int>(sizeof(payload) - 1)), "allocate subtitle payload");
    std::memcpy(packet->data, payload, sizeof(payload) - 1);
    packet->pts = 1200;
    packet->dts = 1200;
    packet->duration = 200;
    av_packet_rescale_ts(packet.get(), AVRational{1, 1000}, stream.time_base);
    packet->stream_index = stream.index;
    checked(av_interleaved_write_frame(output.format.get(), packet.get()), "mux subtitle fixture packet");
}

Packet createCoverPacket(AVStream& stream) {
    const auto* encoder = avcodec_find_encoder(AV_CODEC_ID_PNG);
    require(encoder != nullptr, "The required PNG fixture encoder is missing; cover coverage is not passed.");
    std::unique_ptr<AVCodecContext, CodecCloser> context{avcodec_alloc_context3(encoder)};
    std::unique_ptr<AVFrame, FrameCloser> frame{av_frame_alloc()};
    Packet packet{av_packet_alloc()};
    require(context && frame && packet, "Cannot allocate PNG fixture resources.");
    context->width = 16;
    context->height = 16;
    context->pix_fmt = AV_PIX_FMT_RGB24;
    context->time_base = AVRational{1, 1000};
    context->thread_count = 1;
    checked(avcodec_open2(context.get(), encoder, nullptr), "open PNG fixture encoder");
    frame->format = context->pix_fmt;
    frame->width = context->width;
    frame->height = context->height;
    frame->pts = 0;
    checked(av_frame_get_buffer(frame.get(), 32), "allocate cover pixels");
    for (int y = 0; y < 16; ++y) {
        auto* row = frame->data[0] + static_cast<std::ptrdiff_t>(y) * frame->linesize[0];
        for (int x = 0; x < 16; ++x) {
            row[x * 3] = 20;
            row[x * 3 + 1] = 40;
            row[x * 3 + 2] = 60;
        }
    }
    checked(avcodec_send_frame(context.get(), frame.get()), "encode PNG cover");
    checked(avcodec_receive_packet(context.get(), packet.get()), "receive PNG cover");
    checked(avcodec_parameters_from_context(stream.codecpar, context.get()), "copy PNG cover parameters");
    stream.time_base = context->time_base;
    // The pinned MP4 muxer recognizes this exact cover disposition. Adding
    // DEFAULT produces an ordinary PNG video track, not a covr attachment.
    stream.disposition = AV_DISPOSITION_ATTACHED_PIC;
    tag(&stream.metadata, "title", "Synthetic cover art");
    packet->pts = 0;
    packet->dts = 0;
    return packet;
}

} // namespace

MultiStreamFixture writeMultiStreamFixture(const std::filesystem::path& path, VideoDefaults defaults) {
    auto firstPath = path;
    firstPath += ".video0.seed.mkv";
    auto secondPath = path;
    secondPath += ".video1.seed.mkv";
    FixtureSpec firstSpec;
    firstSpec.width = 64;
    firstSpec.height = 48;
    firstSpec.ptsMs = {1000, 1040, 1080};
    firstSpec.sampleAspectRatioNum = 2;
    static_cast<void>(writeFixture(firstPath, firstSpec));
    FixtureSpec secondSpec;
    secondSpec.width = 80;
    secondSpec.height = 60;
    secondSpec.ptsMs = {1100, 1140, 1180};
    static_cast<void>(writeFixture(secondPath, secondSpec));
    auto firstSeed = openSeed(firstPath);
    auto secondSeed = openSeed(secondPath);
    LocalOutput output{path, "matroska"};
    tag(&output.format->metadata, "title", "ACGV multistream metadata fixture");
    tag(&output.format->metadata, "ACGV_FIXTURE_ID", "multistream-v1");
    auto* first = output.copyVideo(*firstSeed->streams[0]);
    auto* second = output.copyVideo(*secondSeed->streams[0]);
    first->disposition = defaults == VideoDefaults::Both ? AV_DISPOSITION_DEFAULT : 0;
    second->disposition = defaults == VideoDefaults::Neither ? 0 : AV_DISPOSITION_DEFAULT;
    tag(&first->metadata, "title", "First camera");
    tag(&first->metadata, "language", "eng");
    tag(&second->metadata, "title", "Second camera");
    tag(&second->metadata, "language", "jpn");
    auto* mono = addPcm(output, 1, "eng", "Mono commentary");
    auto* stereo = addPcm(output, 2, "jpn", "Stereo game audio");
    mono->disposition = AV_DISPOSITION_COMMENT;
    stereo->disposition = AV_DISPOSITION_DEFAULT;
    auto* subtitle = output.addStream();
    subtitle->time_base = AVRational{1, 1000};
    subtitle->codecpar->codec_type = AVMEDIA_TYPE_SUBTITLE;
    subtitle->codecpar->codec_id = AV_CODEC_ID_SUBRIP;
    subtitle->disposition = AV_DISPOSITION_FORCED;
    tag(&subtitle->metadata, "language", "fra");
    tag(&subtitle->metadata, "title", "Synthetic captions");
    auto* attachment = output.addStream();
    attachment->time_base = AVRational{1, 1000};
    attachment->codecpar->codec_type = AVMEDIA_TYPE_ATTACHMENT;
    attachment->codecpar->codec_id = AV_CODEC_ID_NONE;
    constexpr char notes[] = "ACGV synthetic attachment\n";
    attachment->codecpar->extradata_size = static_cast<int>(sizeof(notes) - 1);
    attachment->codecpar->extradata = static_cast<std::uint8_t*>(
        av_mallocz(sizeof(notes) - 1 + AV_INPUT_BUFFER_PADDING_SIZE));
    require(attachment->codecpar->extradata != nullptr, "Cannot allocate attachment fixture payload.");
    std::memcpy(attachment->codecpar->extradata, notes, sizeof(notes) - 1);
    tag(&attachment->metadata, "filename", "synthetic-notes.txt");
    tag(&attachment->metadata, "mimetype", "text/plain");
    tag(&attachment->metadata, "title", "Fixture attachment");
    output.header(true);
    copyVideoPackets(firstSeed, output, *first);
    copyVideoPackets(secondSeed, output, *second);
    writePcm(output, *mono, 1500);
    writePcm(output, *stereo, 1750);
    writeSubtitle(output, *subtitle);
    output.finish();
    MultiStreamFixture result{path};
    result.expectedDefaultVideo = defaults == VideoDefaults::Second ? 1 : 0;
    return result;
}

CoverFixture writeCoverFixture(const std::filesystem::path& path, bool rotated) {
    auto seedPath = path;
    seedPath += ".main.seed.mp4";
    FixtureSpec spec;
    spec.codec = FixtureCodec::Mpeg4Yuv;
    spec.width = 64;
    spec.height = 48;
    spec.ptsMs = {0, 40, 80, 120};
    static_cast<void>(writeFixture(seedPath, spec));
    auto seed = openSeed(seedPath);
    LocalOutput output{path, "mp4"};
    tag(&output.format->metadata, "title", "ACGV cover metadata fixture");
    auto* video = output.copyVideo(*seed->streams[0]);
    video->disposition = AV_DISPOSITION_DEFAULT;
    tag(&video->metadata, "language", "eng");
    tag(&video->metadata, "handler_name", "Synthetic main video");
    CoverFixture result{path, rotated, {}};
    if (rotated) {
        av_display_rotation_set(result.authoredDisplayMatrix.data(), 90.0);
        auto* matrix = av_packet_side_data_new(&video->codecpar->coded_side_data,
            &video->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX,
            sizeof(result.authoredDisplayMatrix), 0);
        require(matrix != nullptr, "Cannot allocate fixture display matrix.");
        std::memcpy(matrix->data, result.authoredDisplayMatrix.data(), sizeof(result.authoredDisplayMatrix));
    }
    auto* cover = output.addStream();
    auto coverPacket = createCoverPacket(*cover);
    output.header(false);
    copyVideoPackets(seed, output, *video);
    coverPacket->stream_index = cover->index;
    checked(av_interleaved_write_frame(output.format.get(), coverPacket.get()), "mux PNG attached picture");
    output.finish();
    return result;
}

} // namespace acgv::testmedia
