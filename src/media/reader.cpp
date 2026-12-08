#include "acgv/media/reader.hpp"

#include "ffmpeg_internal.hpp"

#include "acgv/core/checked.hpp"

extern "C" {
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <new>
#include <tuple>
#include <utility>

namespace acgv::media {
namespace {

bool identityMatrix(const std::uint8_t* bytes, std::size_t size) noexcept {
    constexpr std::array<std::int32_t, 9> identity{65536, 0, 0, 0, 65536, 0, 0, 0, 1073741824};
    if (size != sizeof(identity)) {
        return false;
    }
    std::array<std::int32_t, 9> actual{};
    std::memcpy(actual.data(), bytes, size);
    return actual == identity;
}


AVPixelFormat softwareFormat(AVCodecContext*, const AVPixelFormat* formats) noexcept {
    for (const auto* candidate = formats; *candidate != AV_PIX_FMT_NONE; ++candidate) {
        const auto* descriptor = av_pix_fmt_desc_get(*candidate);
        if (descriptor != nullptr && (descriptor->flags & AV_PIX_FMT_FLAG_HWACCEL) == 0) {
            return *candidate;
        }
    }
    return AV_PIX_FMT_NONE;
}

struct Conversion {
    int coefficients;
    int fullRange;
    AVColorSpace matrix;
    AVColorRange range;
    AVColorPrimaries primaries;
    AVColorTransferCharacteristic transfer;
    AVChromaLocation chromaLocation;
    bool subsampled;
};

Result<Conversion> conversionFor(const AVFrame& frame, const AVCodecParameters& parameters) {
    if (frame.crop_top != 0 || frame.crop_bottom != 0 || frame.crop_left != 0 || frame.crop_right != 0
        || (frame.flags & AV_FRAME_FLAG_INTERLACED) != 0) {
        return makeError(ErrorCode::Unsupported, "Cropping or interlaced display normalization is not implemented.");
    }
    if (const auto* transform = av_frame_get_side_data(&frame, AV_FRAME_DATA_DISPLAYMATRIX);
        transform != nullptr && !identityMatrix(transform->data, transform->size)) {
        return makeError(ErrorCode::Unsupported, "Rotated, reflected, or transformed display normalization is not implemented.");
    }
    const auto primaries = frame.color_primaries != AVCOL_PRI_UNSPECIFIED
        ? frame.color_primaries : parameters.color_primaries;
    const auto transfer = frame.color_trc != AVCOL_TRC_UNSPECIFIED ? frame.color_trc : parameters.color_trc;
    switch (primaries) {
    case AVCOL_PRI_UNSPECIFIED:
    case AVCOL_PRI_BT709:
    case AVCOL_PRI_BT470BG:
    case AVCOL_PRI_SMPTE170M:
        break;
    default:
        return makeError(ErrorCode::Unsupported, "Source color primaries require unsupported gamut normalization.");
    }
    switch (transfer) {
    case AVCOL_TRC_UNSPECIFIED:
    case AVCOL_TRC_BT709:
    case AVCOL_TRC_SMPTE170M:
    case AVCOL_TRC_GAMMA22:
    case AVCOL_TRC_GAMMA28:
    case AVCOL_TRC_IEC61966_2_1:
        break;
    default:
        return makeError(ErrorCode::Unsupported, "Source transfer characteristic is outside the current SDR sample path.");
    }
    if (av_frame_get_side_data(&frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA) != nullptr
        || av_frame_get_side_data(&frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL) != nullptr) {
        return makeError(ErrorCode::Unsupported, "HDR or wide-gamut normalization is not implemented.");
    }
    const auto* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
    if (descriptor == nullptr || descriptor->nb_components == 0
        || (descriptor->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BAYER
            | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_ALPHA)) != 0) {
        return makeError(ErrorCode::Unsupported, "Unsupported software pixel format for BGR8 normalization.");
    }
    for (int component = 0; component < descriptor->nb_components; ++component) {
        if (descriptor->comp[component].depth != 8) {
            return makeError(ErrorCode::Unsupported, "Only 8-bit source samples are normalized by this increment.");
        }
    }

    const bool rgb = (descriptor->flags & AV_PIX_FMT_FLAG_RGB) != 0;
    const auto chroma = frame.chroma_location != AVCHROMA_LOC_UNSPECIFIED
        ? frame.chroma_location : parameters.chroma_location;
    const bool subsampled = descriptor->log2_chroma_w != 0 || descriptor->log2_chroma_h != 0;
    const auto range = frame.color_range != AVCOL_RANGE_UNSPECIFIED ? frame.color_range : parameters.color_range;
    if (rgb) {
        if (range == AVCOL_RANGE_MPEG) {
            return makeError(ErrorCode::Unsupported, "Limited-range RGB normalization is not implemented.");
        }
        return Conversion{SWS_CS_DEFAULT, 1, AVCOL_SPC_RGB, AVCOL_RANGE_JPEG, primaries, transfer, chroma, false};
    }

    const auto matrix = frame.colorspace != AVCOL_SPC_UNSPECIFIED ? frame.colorspace : parameters.color_space;
    int coefficients = 0;
    switch (matrix) {
    case AVCOL_SPC_BT709: coefficients = SWS_CS_ITU709; break;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: coefficients = SWS_CS_ITU601; break;
    default:
        return makeError(ErrorCode::Unsupported, "YUV normalization requires an explicit supported BT.709 or BT.601 matrix.");
    }
    if (range != AVCOL_RANGE_MPEG && range != AVCOL_RANGE_JPEG) {
        return makeError(ErrorCode::Unsupported, "YUV normalization requires an explicit limited or full source range.");
    }
    return Conversion{coefficients, range == AVCOL_RANGE_JPEG ? 1 : 0, matrix, range, primaries, transfer, chroma, subsampled};
}

} // namespace

struct SequentialVideoReader::Impl {
    std::unique_ptr<detail::InputSession> input;
    MediaInfo information;
    ReaderOptions options;
    int streamIndex;
    Rational timeBase;
    detail::CodecPtr codec;
    detail::PacketPtr packet;
    detail::FramePtr frame;
    detail::ScalePtr converter;
    bool packetPending{false};
    bool demuxEnded{false};
    bool flushSent{false};
    bool eof{false};
    std::optional<Error> terminalError;
    FrameIndex decodedFrames{0};
    bool globalDisplayIndexKnown{true};
    std::optional<std::int64_t> previousPts;
    bool missingPtsSinceLastKnown{false};
    std::uint64_t formatEpoch{0};
    using FormatKey = std::tuple<int, int, int, int, int, int, int, int, int, int>;
    std::optional<FormatKey> previousFormat;

    Impl(std::unique_ptr<detail::InputSession> session, MediaInfo metadata, ReaderOptions settings,
        int selectedStream, Rational base)
        : input(std::move(session)), information(std::move(metadata)), options(settings),
          streamIndex(selectedStream), timeBase(base) {}

    Result<ReadOutcome> fail(Error error) {
        error.sourceId = information.sourceId.value();
        error.streamIndex = streamIndex;
        terminalError = std::move(error);
        converter.reset();
        frame.reset();
        packet.reset();
        codec.reset();
        input.reset();
        return *terminalError;
    }

    Result<BgrFrame> convertFrame() {
        if ((frame->flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame->decode_error_flags != 0) {
            return makeError(ErrorCode::DecodeError, "Decoder reported a corrupt or concealed frame.");
        }
        // Frame PTS/duration can advertise a frame time base, while best-effort
        // PTS uses the stream time base. Preserve both raw fields only when the
        // single FrameKey time-base contract can represent them consistently.
        if (const auto declaredBase = detail::optionalRational(frame->time_base)) {
            const auto equivalent = compareTimestamps(Timestamp{1, *declaredBase}, Timestamp{1, timeBase});
            if (const auto* error = errorIf(equivalent)) {
                return *error;
            }
            if (std::get<std::strong_ordering>(equivalent) != 0) {
                return makeError(ErrorCode::TimestampUnreliable, "Frame and stream time bases differ; raw PTS cannot be mixed.");
            }
        }
        if (frame->width <= 0 || frame->height <= 0 || frame->width > std::numeric_limits<std::int32_t>::max() / 3) {
            return makeError(ErrorCode::ResourceExhausted, "Decoded dimensions are invalid or exceed supported row sizes.");
        }
        const auto stride = frame->width * 3;
        const auto byteCount = static_cast<std::uint64_t>(stride) * static_cast<std::uint64_t>(frame->height);
        if (byteCount > options.maxFrameBytes || byteCount > std::numeric_limits<std::size_t>::max()) {
            return makeError(ErrorCode::ResourceExhausted, "Decoded BGR frame exceeds the configured output allocation limit.");
        }
        auto* stream = input->format()->streams[streamIndex];
        const auto* parameters = stream->codecpar;
        auto conversionResult = conversionFor(*frame, *parameters);
        if (const auto* error = errorIf(conversionResult)) {
            return *error;
        }
        const auto conversion = std::get<Conversion>(conversionResult);
        const auto aspect = detail::optionalRational(av_guess_sample_aspect_ratio(input->format(), stream, frame.get()));
        const FormatKey currentFormat{frame->width, frame->height, frame->format,
            conversion.matrix, conversion.range, aspect ? aspect->num : 0, aspect ? aspect->den : 0,
            conversion.primaries, conversion.transfer, conversion.chromaLocation};
        if (!previousFormat || *previousFormat != currentFormat) {
            if (formatEpoch == std::numeric_limits<std::uint64_t>::max()) {
                return makeError(ErrorCode::ResourceExhausted, "Format epoch counter exhausted.");
            }
            detail::ScalePtr newConverter{sws_alloc_context()};
            if (!newConverter) {
                return makeError(ErrorCode::ResourceExhausted, "Unable to allocate the BGR8 conversion context.");
            }
            const std::array<std::pair<const char*, std::int64_t>, 7> settings{{
                {"srcw", frame->width}, {"srch", frame->height}, {"src_format", frame->format},
                {"dstw", frame->width}, {"dsth", frame->height}, {"dst_format", AV_PIX_FMT_BGR24},
                // Accurate rounding also avoids the unscaled YUV-to-BGR
                // shortcut that can bypass explicit chroma positioning.
                {"sws_flags", SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT}}};
            for (const auto& [name, setting] : settings) {
                const int configured = av_opt_set_int(newConverter.get(), name, setting, 0);
                if (configured < 0) {
                    return detail::ffmpegError(ErrorCode::Unsupported, "Configure BGR8 conversion", configured);
                }
            }
            if (conversion.subsampled && conversion.chromaLocation != AVCHROMA_LOC_UNSPECIFIED) {
                int horizontal = 0;
                int vertical = 0;
                if (av_chroma_location_enum_to_pos(&horizontal, &vertical, conversion.chromaLocation) < 0) {
                    return makeError(ErrorCode::Unsupported, "Unsupported source chroma sample location.");
                }
                // FFmpeg uses 1/256-luma-sample units for both APIs.
                const int horizontalSet = av_opt_set_int(newConverter.get(), "src_h_chr_pos", horizontal, 0);
                const int verticalSet = av_opt_set_int(newConverter.get(), "src_v_chr_pos", vertical, 0);
                if (horizontalSet < 0 || verticalSet < 0) {
                    return detail::ffmpegError(ErrorCode::Unsupported, "Configure source chroma location",
                        horizontalSet < 0 ? horizontalSet : verticalSet);
                }
            }
            const int initialized = sws_init_context(newConverter.get(), nullptr, nullptr);
            if (initialized < 0) {
                return detail::ffmpegError(ErrorCode::Unsupported, "Initialize BGR8 conversion", initialized);
            }
            const auto* coefficients = sws_getCoefficients(conversion.coefficients);
            const int configured = sws_setColorspaceDetails(newConverter.get(), coefficients, conversion.fullRange,
                coefficients, 1, 0, 1 << 16, 1 << 16);
            if (configured < 0) {
                return detail::ffmpegError(ErrorCode::Unsupported, "Configure source color matrix/range", configured);
            }
            converter = std::move(newConverter);
            previousFormat = currentFormat;
            ++formatEpoch;
        }

        auto buffer = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(byteCount));
        std::uint8_t* destination[]{buffer->data(), nullptr, nullptr, nullptr};
        const int strides[]{stride, 0, 0, 0};
        const int convertedRows = sws_scale(converter.get(), frame->data, frame->linesize, 0, frame->height,
            destination, strides);
        if (convertedRows != frame->height) {
            return makeError(ErrorCode::DecodeError, "Pixel conversion did not produce the full source raster.");
        }

        const auto original = detail::optionalPts(frame->pts);
        const auto bestEffort = detail::optionalPts(frame->best_effort_timestamp);
        const auto selectedPts = original ? original : bestEffort;
        auto quality = original ? TimestampQuality::Original
                                : bestEffort ? TimestampQuality::BestEffort : TimestampQuality::Unavailable;
        std::vector<std::string> diagnostics;
        if (conversion.primaries == AVCOL_PRI_UNSPECIFIED || conversion.transfer == AVCOL_TRC_UNSPECIFIED) {
            diagnostics.emplace_back("Source primaries or transfer are unspecified; BGR samples are not a color-managed sRGB claim.");
        }
        if (conversion.matrix == AVCOL_SPC_RGB && frame->color_range == AVCOL_RANGE_UNSPECIFIED
            && parameters->color_range == AVCOL_RANGE_UNSPECIFIED) {
            diagnostics.emplace_back("RGB source range is unspecified; encoded RGB sample values were preserved.");
        }
        if (conversion.subsampled && conversion.chromaLocation == AVCHROMA_LOC_UNSPECIFIED) {
            diagnostics.emplace_back("Source chroma location is unspecified; FFmpeg default sampling positions were used.");
        }
        if (!selectedPts) {
            diagnostics.emplace_back("Missing presentation timestamp; no FPS-derived value was substituted.");
            missingPtsSinceLastKnown = true;
        }
        if (original && bestEffort && *original != *bestEffort) {
            quality = TimestampQuality::Unreliable;
            diagnostics.emplace_back("Original and best-effort PTS disagree.");
        }
        if (selectedPts && previousPts && *selectedPts <= *previousPts) {
            quality = TimestampQuality::Unreliable;
            diagnostics.emplace_back("Presentation timestamp is duplicate or nonmonotonic.");
        }
        if (selectedPts) {
            if (missingPtsSinceLastKnown) {
                diagnostics.emplace_back("PTS order was checked against the last known PTS across frames with missing timestamps.");
            }
            previousPts = selectedPts;
            missingPtsSinceLastKnown = false;
        }
        if (decodedFrames == std::numeric_limits<FrameIndex>::max()) {
            return makeError(ErrorCode::ResourceExhausted, "Display-frame index counter exhausted.");
        }
        const FrameKey key{information.sourceId, streamIndex, information.timelineRevision,
            globalDisplayIndexKnown ? std::optional<FrameIndex>{decodedFrames} : std::nullopt,
            original, bestEffort, timeBase, quality};
        std::optional<Timestamp> duration;
        if (frame->duration > 0) {
            duration = Timestamp{frame->duration, timeBase};
        }
        const char* pixelName = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame->format));
        const char* matrixName = av_color_space_name(conversion.matrix);
        const char* rangeName = av_color_range_name(conversion.range);
        const char* primariesName = av_color_primaries_name(conversion.primaries);
        const char* transferName = av_color_transfer_name(conversion.transfer);
        const char* chromaName = av_chroma_location_name(conversion.chromaLocation);
        BgrFrame result{key, frame->width, frame->height, stride, std::move(buffer), duration, aspect, formatEpoch,
            pixelName != nullptr ? pixelName : "unknown", matrixName != nullptr ? matrixName : "unknown",
            rangeName != nullptr ? rangeName : "unknown", primariesName != nullptr ? primariesName : "unknown",
            transferName != nullptr ? transferName : "unknown", chromaName != nullptr ? chromaName : "unknown",
            std::move(diagnostics), (frame->flags & AV_FRAME_FLAG_KEY) != 0};
        ++decodedFrames;
        return result;
    }

    Result<ReadOutcome> next(std::stop_token stop) {
        if (terminalError) {
            return *terminalError;
        }
        if (eof) {
            return ReadOutcome{EndOfStream{decodedFrames}};
        }
        input->setStopToken(stop);
        for (;;) {
            if (const auto status = input->checkState(); errorIf(status) != nullptr) {
                return fail(*errorIf(status));
            }
            const int received = avcodec_receive_frame(codec.get(), frame.get());
            if (received == 0) {
                auto converted = convertFrame();
                av_frame_unref(frame.get());
                if (const auto status = input->checkState(); errorIf(status) != nullptr) {
                    return fail(*errorIf(status));
                }
                if (const auto* error = errorIf(converted)) {
                    return fail(*error);
                }
                return ReadOutcome{std::get<BgrFrame>(std::move(converted))};
            }
            if (received == AVERROR_EOF) {
                if (!flushSent || !demuxEnded) {
                    return fail(makeError(ErrorCode::DecodeError, "Decoder reached EOF without a true drained demux EOF."));
                }
                if (const auto status = input->checkState(); errorIf(status) != nullptr) {
                    return fail(*errorIf(status));
                }
                eof = true;
                converter.reset();
                frame.reset();
                packet.reset();
                codec.reset();
                input.reset();
                return ReadOutcome{EndOfStream{decodedFrames}};
            }
            if (received != AVERROR(EAGAIN)) {
                return fail(detail::ffmpegError(ErrorCode::DecodeError, "Receive decoded video frame", received));
            }
            if (flushSent) {
                return fail(makeError(ErrorCode::DecodeError, "Decoder requested input after accepting the final drain packet."));
            }
            if (packetPending) {
                const int sent = avcodec_send_packet(codec.get(), packet.get());
                if (sent == AVERROR(EAGAIN)) {
                    // This loop always drains receive first. EAGAIN from both
                    // endpoints without progress violates the send/receive API.
                    // The pending packet remains owned until terminal cleanup.
                    return fail(makeError(ErrorCode::DecodeError, "Decoder made no progress while retaining a pending packet."));
                }
                if (sent < 0) {
                    return fail(detail::ffmpegError(ErrorCode::DecodeError, "Send video packet", sent));
                }
                av_packet_unref(packet.get());
                packetPending = false;
                continue;
            }
            if (demuxEnded) {
                const int sent = avcodec_send_packet(codec.get(), nullptr);
                if (sent < 0 && sent != AVERROR_EOF) {
                    return fail(detail::ffmpegError(ErrorCode::DecodeError, "Start decoder draining", sent));
                }
                flushSent = true;
                continue;
            }

            const int read = av_read_frame(input->format(), packet.get());
            if (const auto status = input->checkState(); errorIf(status) != nullptr) {
                return fail(*errorIf(status));
            }
            if (read == AVERROR_EOF) {
                demuxEnded = true;
                continue;
            }
            if (read < 0) {
                return fail(detail::ffmpegError(ErrorCode::IoError, "Read compressed input packet", read));
            }
            if (packet->stream_index != streamIndex) {
                av_packet_unref(packet.get());
                continue;
            }
            if ((packet->flags & AV_PKT_FLAG_CORRUPT) != 0 || packet->size <= 0 || packet->data == nullptr) {
                return fail(makeError(ErrorCode::DecodeError, "Selected video packet is corrupt or has no compressed payload."));
            }
            packetPending = true;
        }
    }
};

SequentialVideoReader::SequentialVideoReader(std::unique_ptr<Impl> implementation) : impl_(std::move(implementation)) {}
SequentialVideoReader::~SequentialVideoReader() = default;

Result<std::unique_ptr<SequentialVideoReader>> SequentialVideoReader::open(
    const SourceSpec& source, ReaderOptions options, std::stop_token stop) {
    try {
        auto opened = detail::InputSession::open(source, options, stop);
        if (const auto* error = errorIf(opened)) {
            return *error;
        }
        auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
        auto collected = input->metadata();
        if (const auto* error = errorIf(collected)) {
            return *error;
        }
        auto information = std::get<MediaInfo>(std::move(collected));
        if (!information.defaultVideoStream) {
            return makeError(ErrorCode::Unsupported, "Input has no ordinary video stream to decode.");
        }
        const int streamIndex = *information.defaultVideoStream;
        const auto* stream = input->format()->streams[streamIndex];
        const auto* parameters = stream->codecpar;
        const auto base = detail::optionalRational(stream->time_base);
        if (!base) {
            return makeError(ErrorCode::TimestampUnreliable, "Selected video stream has no valid time base.");
        }
        if (information.streams[static_cast<std::size_t>(streamIndex)].displayTransform.status
            == DisplayTransformStatus::RequiresNormalization) {
            return makeError(ErrorCode::Unsupported, "Selected stream requires unsupported display rotation/reflection.");
        }
        if (parameters->width <= 0 || parameters->height <= 0
            || static_cast<std::uint64_t>(parameters->width) * static_cast<std::uint64_t>(parameters->height)
                > options.maxFrameBytes / 3ULL) {
            return makeError(ErrorCode::ResourceExhausted, "Video dimensions exceed the configured BGR output allocation limit.");
        }
        const auto* decoder = avcodec_find_decoder(parameters->codec_id);
        if (decoder == nullptr) {
            return makeError(ErrorCode::Unsupported, "No CPU video decoder is available for this codec.");
        }
        auto implementation = std::make_unique<Impl>(std::move(input), std::move(information), options, streamIndex, *base);
        implementation->codec.reset(avcodec_alloc_context3(decoder));
        implementation->packet.reset(av_packet_alloc());
        implementation->frame.reset(av_frame_alloc());
        if (!implementation->codec || !implementation->packet || !implementation->frame) {
            return makeError(ErrorCode::ResourceExhausted, "Unable to allocate decoder resources.");
        }
        auto* context = implementation->codec.get();
        const int copied = avcodec_parameters_to_context(context, parameters);
        if (copied < 0) {
            return detail::ffmpegError(ErrorCode::DecodeError, "Copy video codec parameters", copied);
        }
        context->pkt_timebase = stream->time_base;
        context->thread_count = options.decoderThreads;
        // maxFrameBytes limits our tightly packed BGR output, not codec-private
        // padded surfaces. Retain FFmpeg's independent decoder safety defaults;
        // enforce the output budget on source dimensions and each actual frame.
        context->get_format = softwareFormat;
        context->apply_cropping = 0;
        context->error_concealment = 0;
        context->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
        const int decoderOpened = avcodec_open2(context, decoder, nullptr);
        if (const auto status = implementation->input->checkState(); errorIf(status) != nullptr) {
            return *errorIf(status);
        }
        if (decoderOpened < 0) {
            return detail::ffmpegError(ErrorCode::DecodeError, "Open CPU video decoder", decoderOpened);
        }
        return std::unique_ptr<SequentialVideoReader>{new SequentialVideoReader{std::move(implementation)}};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while opening the decoder.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while opening the decoder.");
    }
}

const MediaInfo& SequentialVideoReader::info() const noexcept { return impl_->information; }

Status SequentialVideoReader::seekForReplay(Timestamp rawTime, std::stop_token stop) {
    try {
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Local frame replay cancelled before seeking.");
        if (!impl_->input || !impl_->codec || impl_->terminalError || impl_->eof) {
            return makeError(ErrorCode::Conflict, "Local replay needs a live independent decoder session.");
        }
        const auto timestamp = rescaleTimestamp(rawTime, impl_->timeBase, Rounding::Exact);
        if (const auto* error = errorIf(timestamp)) return *error;
        impl_->input->setStopToken(stop);
        if (const auto status = impl_->input->checkState(); errorIf(status) != nullptr) return *errorIf(status);
        auto* format = impl_->input->format();
        // This is an independent video-only replay; audio presentation/priming
        // is not inferred from the seek position and no audio packets are used.
        for (unsigned int i = 0; i < format->nb_streams; ++i) {
            format->streams[i]->discard = format->streams[i]->index == impl_->streamIndex
                ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        }
        const auto ticks = std::get<Timestamp>(timestamp).ticks;
        const int sought = avformat_seek_file(format, impl_->streamIndex,
            std::numeric_limits<std::int64_t>::min(), ticks, ticks, 0);
        if (const auto status = impl_->input->checkState(); errorIf(status) != nullptr) return *errorIf(status);
        if (sought < 0) return detail::ffmpegError(ErrorCode::Unsupported, "Seek to indexed random-access candidate", sought);
        avcodec_flush_buffers(impl_->codec.get());
        av_packet_unref(impl_->packet.get());
        av_frame_unref(impl_->frame.get());
        impl_->converter.reset();
        impl_->packetPending = false;
        impl_->demuxEnded = false;
        impl_->flushSent = false;
        impl_->decodedFrames = 0;
        impl_->globalDisplayIndexKnown = false;
        impl_->previousPts.reset();
        impl_->missingPtsSinceLastKnown = false;
        impl_->formatEpoch = 0;
        impl_->previousFormat.reset();
        return success();
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while seeking for local frame replay.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while seeking for local frame replay.");
    }
}

Result<ReadOutcome> SequentialVideoReader::readNext(std::stop_token stop) {
    try {
        return impl_->next(stop);
    } catch (const std::bad_alloc&) {
        return impl_->fail(makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while decoding a frame."));
    } catch (const std::exception&) {
        return impl_->fail(makeError(ErrorCode::InternalError, "Unexpected exception while decoding a frame."));
    }
}

} // namespace acgv::media
