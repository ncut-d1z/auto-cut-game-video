#include "fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
}

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <fstream>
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

struct OutputFile {
    explicit OutputFile(const std::filesystem::path& path)
        : stream{path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc} {
        require(stream.is_open(), "Cannot create the test fixture file.");
    }
    std::fstream stream;

    static int write(void* opaque, const std::uint8_t* bytes, int size) noexcept {
        try {
            auto& out = static_cast<OutputFile*>(opaque)->stream;
            out.write(reinterpret_cast<const char*>(bytes), size);
            return out ? size : AVERROR(EIO);
        } catch (...) {
            return AVERROR(EIO);
        }
    }

    static std::int64_t seek(void* opaque, std::int64_t offset, int whence) noexcept {
        try {
            auto& out = static_cast<OutputFile*>(opaque)->stream;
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
};

struct FormatDeleter {
    void operator()(AVFormatContext* context) const noexcept { avformat_free_context(context); }
};
struct IoDeleter {
    void operator()(AVIOContext* context) const noexcept {
        if (context != nullptr) {
            av_freep(&context->buffer);
            avio_context_free(&context);
        }
    }
};
struct CodecDeleter {
    void operator()(AVCodecContext* context) const noexcept { avcodec_free_context(&context); }
};
struct FrameDeleter {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};
struct PacketDeleter {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};

void fillFrame(AVFrame& frame, std::size_t index, FixtureCodec codec) {
    checked(av_frame_make_writable(&frame), "av_frame_make_writable");
    if (codec == FixtureCodec::Ffv1Bgr) {
        for (std::int32_t y = 0; y < frame.height; ++y) {
            auto* row = frame.data[0] + static_cast<std::ptrdiff_t>(y) * frame.linesize[0];
            for (std::int32_t x = 0; x < frame.width; ++x) {
                for (std::int32_t channel = 0; channel < 3; ++channel) {
                    row[x * 4 + channel] = expectedBgrByte(index, x, y, channel);
                }
                row[x * 4 + 3] = 0;
            }
        }
    } else {
        for (int plane = 0; plane < 3; ++plane) {
            const auto height = plane == 0 ? frame.height : frame.height / 2;
            const auto width = plane == 0 ? frame.width : frame.width / 2;
            for (std::int32_t y = 0; y < height; ++y) {
                auto* row = frame.data[plane] + static_cast<std::ptrdiff_t>(y) * frame.linesize[plane];
                for (std::int32_t x = 0; x < width; ++x) {
                    if (codec == FixtureCodec::Ffv1Yuv) {
                        // Same lossless Y/U/V data for either chroma-location
                        // label: a vertical U edge, constant Y and neutral V.
                        row[x] = plane == 1 ? static_cast<std::uint8_t>(x < width / 2 ? 96 : 160)
                                            : std::uint8_t{128};
                    } else {
                        row[x] = plane == 0 ? expectedMpegLuma(index) : std::uint8_t{128};
                    }
                }
            }
        }
    }
}

} // namespace

std::uint8_t expectedBgrByte(std::size_t index, std::int32_t x,
                           std::int32_t y, std::int32_t channel) noexcept {
    const auto value = index * 29U + static_cast<std::size_t>(x) * 3U +
        static_cast<std::size_t>(y) * 5U + static_cast<std::size_t>(channel) * 41U;
    return static_cast<std::uint8_t>(value % 256U);
}

std::uint8_t expectedMpegLuma(std::size_t index) noexcept {
    return static_cast<std::uint8_t>(24U + index * 12U);
}

Fixture writeFixture(const std::filesystem::path& path, const FixtureSpec& spec, FixtureAuthoringLimits limits) {
    require(!std::filesystem::exists(path), "Refusing to overwrite an existing fixture.");
    require(limits.maxDimension > 0 && limits.maxDimension <= 4096 && limits.maxFrames > 0 && limits.maxFrames <= 16,
            "Fixture authoring limits exceed the fixed 4096-pixel/16-frame envelope.");
    require(spec.width > 0 && spec.height > 0 && spec.width <= limits.maxDimension && spec.height <= limits.maxDimension,
            "Fixture dimensions are outside the explicitly selected synthetic authoring range.");
    require(!spec.ptsMs.empty() && spec.ptsMs.size() <= limits.maxFrames && spec.lastDurationMs > 0,
            "Fixture frame count or final duration exceeds the selected authoring limits.");
    // BGR0 uses four bytes per pixel. The fixed 4096 envelope keeps width*4,
    // every x*4 row access and the complete raster below signed-int limits;
    // perform the raster check in uint64 before FFmpeg receives these values.
    const auto rasterBytes = static_cast<std::uint64_t>(spec.width)
        * static_cast<std::uint64_t>(spec.height) * 4U;
    require(rasterBytes <= static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()),
            "Fixture raster exceeds the supported signed-int allocation envelope.");
    require(spec.sampleAspectRatioNum > 0 && spec.sampleAspectRatioDen > 0,
            "Fixture sample aspect ratio must be positive.");
    require(spec.gopSize > 0 && spec.gopSize <= 300, "Fixture GOP size must be in 1..300.");
    for (std::size_t i = 1; i < spec.ptsMs.size(); ++i) {
        require(spec.ptsMs[i] > spec.ptsMs[i - 1], "Fixture authoring PTS must increase.");
    }
    const bool rgb = spec.codec == FixtureCodec::Ffv1Bgr;
    const bool mpeg = spec.codec == FixtureCodec::Mpeg4Yuv;
    require(rgb || (spec.width % 2 == 0 && spec.height % 2 == 0),
            "The YUV420 fixture requires even dimensions.");
    const auto* encoder = avcodec_find_encoder(mpeg ? AV_CODEC_ID_MPEG4 : AV_CODEC_ID_FFV1);
    require(encoder != nullptr,
            "Required fixture encoder is unavailable (FFV1 or native MPEG4); coverage is not passed.");

    OutputFile file{path};
    auto* ioBuffer = static_cast<std::uint8_t*>(av_malloc(4'096));
    require(ioBuffer != nullptr, "Cannot allocate test output IO buffer.");
    std::unique_ptr<AVIOContext, IoDeleter> io{avio_alloc_context(
        ioBuffer, 4'096, 1, &file, nullptr, &OutputFile::write, &OutputFile::seek)};
    if (!io) {
        av_free(ioBuffer);
        throw std::runtime_error{"Cannot allocate test output IO context."};
    }
    AVFormatContext* rawFormat = nullptr;
    checked(avformat_alloc_output_context2(&rawFormat, nullptr, mpeg ? "mp4" : "matroska", nullptr),
            "avformat_alloc_output_context2");
    std::unique_ptr<AVFormatContext, FormatDeleter> format{rawFormat};
    format->pb = io.get();
    format->flags |= AVFMT_FLAG_CUSTOM_IO;
    format->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    std::unique_ptr<AVCodecContext, CodecDeleter> codec{avcodec_alloc_context3(encoder)};
    require(codec != nullptr, "Cannot allocate fixture encoder.");
    codec->width = spec.width;
    codec->height = spec.height;
    codec->time_base = AVRational{1, 1'000};
    codec->framerate = AVRational{25, 1};
    codec->pix_fmt = rgb ? AV_PIX_FMT_BGR0 : AV_PIX_FMT_YUV420P;
    codec->sample_aspect_ratio = AVRational{spec.sampleAspectRatioNum, spec.sampleAspectRatioDen};
    codec->thread_count = 1;
    codec->gop_size = spec.gopSize;
    codec->max_b_frames = mpeg ? 2 : 0;
    codec->bit_rate = 2'000'000;
    codec->color_range = rgb ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    codec->colorspace = rgb ? AVCOL_SPC_RGB : AVCOL_SPC_BT709;
    codec->color_primaries = static_cast<AVColorPrimaries>(spec.colorPrimaries.value_or(AVCOL_PRI_BT709));
    codec->color_trc = static_cast<AVColorTransferCharacteristic>(spec.colorTransfer.value_or(AVCOL_TRC_BT709));
    codec->chroma_sample_location = static_cast<AVChromaLocation>(
        spec.chromaLocation.value_or(AVCHROMA_LOC_UNSPECIFIED));
    if ((format->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    checked(avcodec_open2(codec.get(), encoder, nullptr), "avcodec_open2 encoder");
    auto* stream = avformat_new_stream(format.get(), nullptr);
    require(stream != nullptr, "Cannot allocate fixture video stream.");
    stream->time_base = codec->time_base;
    stream->avg_frame_rate = codec->framerate;
    stream->sample_aspect_ratio = codec->sample_aspect_ratio;
    checked(avcodec_parameters_from_context(stream->codecpar, codec.get()),
            "avcodec_parameters_from_context");
    checked(avformat_write_header(format.get(), nullptr), "avformat_write_header");
    Fixture result{path, spec, stream->time_base.num, stream->time_base.den, {}, 0, false};
    for (const auto pts : spec.ptsMs) {
        result.expectedPts.push_back(av_rescale_q(pts, codec->time_base, stream->time_base));
    }

    std::unique_ptr<AVFrame, FrameDeleter> frame{av_frame_alloc()};
    std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    require(frame && packet, "Cannot allocate fixture frame/packet.");
    frame->format = codec->pix_fmt;
    frame->width = codec->width;
    frame->height = codec->height;
    frame->sample_aspect_ratio = codec->sample_aspect_ratio;
    frame->color_range = codec->color_range;
    frame->colorspace = codec->colorspace;
    frame->color_primaries = codec->color_primaries;
    frame->color_trc = codec->color_trc;
    frame->chroma_location = codec->chroma_sample_location;
    checked(av_frame_get_buffer(frame.get(), 32), "av_frame_get_buffer");

    const auto drainPackets = [&]() {
        bool progress = false;
        for (;;) {
            const auto status = avcodec_receive_packet(codec.get(), packet.get());
            if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) {
                return std::pair{status, progress};
            }
            checked(status, "avcodec_receive_packet");
            progress = true;
            if (packet->pts != AV_NOPTS_VALUE && packet->dts != AV_NOPTS_VALUE &&
                packet->pts != packet->dts) {
                result.observedPacketReordering = true;
            }
            av_packet_rescale_ts(packet.get(), codec->time_base, stream->time_base);
            packet->stream_index = stream->index;
            checked(av_interleaved_write_frame(format.get(), packet.get()),
                    "av_interleaved_write_frame");
            av_packet_unref(packet.get());
            ++result.writtenPackets;
        }
    };

    for (std::size_t i = 0; i < spec.ptsMs.size(); ++i) {
        fillFrame(*frame, i, spec.codec);
        frame->pts = spec.ptsMs[i];
        frame->duration = i + 1 < spec.ptsMs.size()
            ? spec.ptsMs[i + 1] - spec.ptsMs[i] : spec.lastDurationMs;
        frame->pict_type = mpeg
            ? (i == 0 ? AV_PICTURE_TYPE_I : (i % 3 == 0 ? AV_PICTURE_TYPE_P : AV_PICTURE_TYPE_B))
            : AV_PICTURE_TYPE_NONE;
        for (;;) {
            const auto status = avcodec_send_frame(codec.get(), frame.get());
            if (status == AVERROR(EAGAIN)) {
                require(drainPackets().second, "Fixture encoder made no send/receive progress.");
                continue;
            }
            checked(status, "avcodec_send_frame");
            break;
        }
        static_cast<void>(drainPackets());
    }
    for (;;) {
        const auto status = avcodec_send_frame(codec.get(), nullptr);
        if (status == AVERROR(EAGAIN)) {
            require(drainPackets().second, "Fixture encoder flush made no progress.");
            continue;
        }
        checked(status, "avcodec_send_frame flush");
        break;
    }
    require(drainPackets().first == AVERROR_EOF, "Fixture encoder did not reach EOF after flushing.");
    require(result.writtenPackets == spec.ptsMs.size(), "Fixture encoder packet count differs from truth.");
    checked(av_write_trailer(format.get()), "av_write_trailer");
    avio_flush(io.get());
    checked(io->error, "fixture output IO");
    file.stream.flush();
    require(static_cast<bool>(file.stream), "Cannot flush fixture file.");
    return result;
}

} // namespace acgv::testmedia
