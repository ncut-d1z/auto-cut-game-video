#include "ffmpeg_internal.hpp"
#include "container_bounds.hpp"

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
}

#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <string_view>
#include <utility>

namespace acgv::media::detail {
namespace {

struct MetadataFailure { Error error; };

[[noreturn]] void malformed(const char* message) {
    throw MetadataFailure{makeError(ErrorCode::DecodeError, message)};
}

class MetadataBudget {
public:
    explicit MetadataBudget(const ReaderOptions& options)
        : bytes_(options.maxMetadataBytes), entries_(options.maxMetadataEntries) {}

    void bytes(std::uint64_t count) {
        if (count > bytes_) {
            exceeded();
        }
        bytes_ -= count;
    }

    void records(std::uint64_t count, std::uint64_t recordSize) {
        if (count > entries_ || (recordSize != 0 && count > bytes_ / recordSize)) {
            exceeded();
        }
        entries_ -= count;
        bytes_ -= count * recordSize;
    }

    std::string text(std::string_view value) {
        if (value.size() >= std::numeric_limits<std::uint64_t>::max()) {
            exceeded();
        }
        bytes(static_cast<std::uint64_t>(value.size()) + 1U);
        return std::string{value};
    }

    std::string text(const char* value) {
        if (value == nullptr) {
            malformed("Metadata contains a null text pointer.");
        }
        // Stop scanning at the remaining budget, before allocating a copy.
        std::size_t length = 0;
        while (static_cast<std::uint64_t>(length) < bytes_ && value[length] != '\0') {
            ++length;
        }
        if (static_cast<std::uint64_t>(length) >= bytes_) {
            exceeded();
        }
        return text(std::string_view{value, length});
    }

private:
    [[noreturn]] static void exceeded() {
        throw MetadataFailure{makeError(ErrorCode::ResourceExhausted,
            "Metadata exceeds the configured copy byte or record budget; no partial inventory was returned.")};
    }
    std::uint64_t bytes_;
    std::uint64_t entries_;
};

void diagnostic(std::vector<std::string>& destination, MetadataBudget& budget, const char* message) {
    budget.records(1, sizeof(std::string));
    destination.push_back(budget.text(message));
}

std::vector<MetadataEntry> dictionary(const AVDictionary* source, MetadataBudget& budget) {
    const int count = av_dict_count(source);
    if (count < 0) {
        malformed("Negative metadata dictionary size.");
    }
    budget.records(static_cast<std::uint64_t>(count), sizeof(MetadataEntry));
    std::vector<MetadataEntry> result;
    result.reserve(static_cast<std::size_t>(count));
    const AVDictionaryEntry* entry = nullptr;
    while ((entry = av_dict_get(source, "", entry, AV_DICT_IGNORE_SUFFIX)) != nullptr) {
        if (result.size() >= static_cast<std::size_t>(count)) {
            malformed("Metadata dictionary size changed during inventory.");
        }
        result.push_back(MetadataEntry{budget.text(entry->key), budget.text(entry->value)});
    }
    if (result.size() != static_cast<std::size_t>(count)) {
        malformed("Metadata dictionary entry count is inconsistent.");
    }
    return result;
}

MediaType mediaType(AVMediaType type) noexcept {
    switch (type) {
    case AVMEDIA_TYPE_VIDEO: return MediaType::Video;
    case AVMEDIA_TYPE_AUDIO: return MediaType::Audio;
    case AVMEDIA_TYPE_SUBTITLE: return MediaType::Subtitle;
    case AVMEDIA_TYPE_ATTACHMENT: return MediaType::Attachment;
    case AVMEDIA_TYPE_DATA: return MediaType::Data;
    default: return MediaType::Unknown;
    }
}

std::optional<NamedMetadataValue> namedValue(int value, int unspecified, const char* name, MetadataBudget& budget) {
    if (value == unspecified) {
        return std::nullopt;
    }
    NamedMetadataValue result{value, {}};
    if (name != nullptr) {
        result.name = budget.text(name);
    }
    return result;
}

template<class Writer>
std::string libraryDescription(Writer writer, MetadataBudget& budget) {
    std::array<char, 256> local{};
    const int required = writer(local.data(), local.size());
    if (required < 0) {
        malformed("FFmpeg could not describe the declared channel layout.");
    }
    if (static_cast<std::size_t>(required) < local.size()) {
        return budget.text(std::string_view{local.data(), static_cast<std::size_t>(required)});
    }
    budget.bytes(static_cast<std::uint64_t>(required) + 1U);
    std::string result(static_cast<std::size_t>(required) + 1U, '\0');
    if (writer(result.data(), result.size()) != required) {
        malformed("Channel layout description size is inconsistent.");
    }
    result.resize(static_cast<std::size_t>(required));
    return result;
}

ChannelLayoutInfo channelLayout(const AVChannelLayout& source, MetadataBudget& budget,
    std::vector<std::string>& diagnostics) {
    ChannelLayoutInfo result;
    result.rawOrder = static_cast<std::int32_t>(source.order);
    result.channelCount = source.nb_channels;
    if (source.nb_channels < 0) {
        malformed("Audio channel count is negative.");
    }
    switch (source.order) {
    case AV_CHANNEL_ORDER_UNSPEC: result.order = ChannelOrder::Unspecified; break;
    case AV_CHANNEL_ORDER_NATIVE: result.order = ChannelOrder::Native; break;
    case AV_CHANNEL_ORDER_CUSTOM: result.order = ChannelOrder::Custom; break;
    case AV_CHANNEL_ORDER_AMBISONIC: result.order = ChannelOrder::Ambisonic; break;
    default: result.order = ChannelOrder::Unknown; break;
    }
    // Precharge every declared channel before any library description or map
    // iteration, including unspecified order. Never infer speakers from count.
    budget.records(static_cast<std::uint64_t>(source.nb_channels), sizeof(ChannelInfo));
    if (source.nb_channels == 0 || result.order == ChannelOrder::Unknown) {
        diagnostic(diagnostics, budget, "Audio channel layout is unavailable or has an unknown order.");
        return result;
    }
    if (source.order == AV_CHANNEL_ORDER_CUSTOM && source.u.map == nullptr) {
        malformed("Custom audio channel layout has no channel map.");
    }
    if (av_channel_layout_check(&source) == 0) {
        malformed("Audio channel layout fields are inconsistent.");
    }
    if (source.order == AV_CHANNEL_ORDER_NATIVE) {
        result.nativeMask = source.u.mask;
    } else if (source.order == AV_CHANNEL_ORDER_AMBISONIC) {
        result.nonDiegeticMask = source.u.mask;
    }
    if (source.order != AV_CHANNEL_ORDER_UNSPEC) {
        result.channelMap.reserve(static_cast<std::size_t>(source.nb_channels));
        for (int i = 0; i < source.nb_channels; ++i) {
            const auto id = av_channel_layout_channel_from_index(&source, static_cast<unsigned int>(i));
            if (id == AV_CHAN_NONE) {
                malformed("Declared audio channel map contains an unavailable channel.");
            }
            ChannelInfo channel{static_cast<std::int32_t>(id), {}, {}};
            if (id != AV_CHAN_UNKNOWN && id != AV_CHAN_UNUSED) {
                channel.name = libraryDescription([id](char* buffer, std::size_t size) {
                    return av_channel_name(buffer, size, id);
                }, budget);
            }
            if (source.order == AV_CHANNEL_ORDER_CUSTOM) {
                const auto& custom = source.u.map[i];
                const auto* terminator = static_cast<const char*>(std::memchr(custom.name, '\0', sizeof(custom.name)));
                if (terminator == nullptr) {
                    malformed("Custom audio channel name is not terminated.");
                }
                if (terminator != custom.name) {
                    channel.customName = budget.text(std::string_view{custom.name,
                        static_cast<std::size_t>(terminator - custom.name)});
                }
            }
            result.channelMap.push_back(std::move(channel));
        }
    } else {
        diagnostic(diagnostics, budget, "Audio speaker order is unspecified; no channel mask or speaker map was inferred.");
    }
    result.description = libraryDescription([&source](char* buffer, std::size_t size) {
        return av_channel_layout_describe(&source, buffer, size);
    }, budget);
    return result;
}

double rotationTagValue(std::string_view value) {
    constexpr std::string_view whitespace{" \t\r\n"};
    const auto first = value.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        malformed("Display rotation metadata is empty.");
    }
    value = value.substr(first, value.find_last_not_of(whitespace) - first + 1U);
    if (value.front() == '+') {
        value.remove_prefix(1);
    }
    double angle = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), angle);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || !std::isfinite(angle)) {
        malformed("Display rotation metadata is not a finite numeric angle.");
    }
    return angle;
}

DisplayTransformInfo displayTransform(const AVStream& stream, MetadataBudget& budget,
    std::vector<std::string>& diagnostics) {
    DisplayTransformInfo result;
    const auto& parameters = *stream.codecpar;
    if (parameters.nb_coded_side_data < 0
        || (parameters.nb_coded_side_data > 0 && parameters.coded_side_data == nullptr)) {
        malformed("Stream side-data list is malformed.");
    }
    // Bound the walk before inspecting a possibly excessive side-data list.
    budget.records(static_cast<std::uint64_t>(parameters.nb_coded_side_data), sizeof(AVPacketSideData));
    constexpr std::array<std::int32_t, 9> identity{65536, 0, 0, 0, 65536, 0, 0, 0, 1073741824};
    for (int i = 0; i < parameters.nb_coded_side_data; ++i) {
        const auto& sideData = parameters.coded_side_data[i];
        if (sideData.type != AV_PKT_DATA_DISPLAYMATRIX) {
            continue;
        }
        if (result.matrix || sideData.data == nullptr || sideData.size != sizeof(identity)) {
            malformed("Display matrix side data is duplicated or not exactly nine int32 values.");
        }
        budget.bytes(sizeof(identity));
        std::array<std::int32_t, 9> matrix{};
        std::memcpy(matrix.data(), sideData.data, sizeof(matrix));
        const double angle = av_display_rotation_get(matrix.data());
        if (!std::isfinite(angle)) {
            malformed("Display matrix is singular and has no finite rotation component.");
        }
        result.matrix = matrix;
        result.matrixSource = budget.text("codecpar.coded_side_data.DISPLAYMATRIX");
        result.rotationDegrees = angle;
        result.status = matrix == identity ? DisplayTransformStatus::Identity : DisplayTransformStatus::RequiresNormalization;
    }
    if (const auto* tag = av_dict_get(stream.metadata, "rotate", nullptr, 0)) {
        if (av_dict_get(stream.metadata, "rotate", tag, 0) != nullptr) {
            malformed("Display rotation metadata contains multiple ambiguous declarations.");
        }
        result.rotationTag = budget.text(tag->value);
        result.rotationTagSource = budget.text("stream.metadata.rotate");
        result.rotationTagDegrees = rotationTagValue(*result.rotationTag);
        if (*result.rotationTagDegrees != 0.0) {
            result.status = DisplayTransformStatus::RequiresNormalization;
        } else if (result.status == DisplayTransformStatus::Unspecified) {
            result.status = DisplayTransformStatus::Identity;
        }
    }
    if (result.status == DisplayTransformStatus::RequiresNormalization) {
        diagnostic(diagnostics, budget, "Declared display transform is preserved but normalization is not supported by the current reader.");
    }
    return result;
}

void videoMetadata(const AVStream& source, StreamInfo& target, MetadataBudget& budget) {
    const auto& parameters = *source.codecpar;
    const auto* pixelDescription = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(parameters.format));
    if (parameters.format != AV_PIX_FMT_NONE) {
        target.pixelFormat = namedValue(parameters.format, AV_PIX_FMT_NONE,
            av_get_pix_fmt_name(static_cast<AVPixelFormat>(parameters.format)), budget);
        const auto* description = pixelDescription;
        if (description != nullptr) {
            if (description->nb_components > 4) {
                malformed("Pixel format declares too many components.");
            }
            budget.records(description->nb_components, sizeof(std::int32_t));
            target.componentBitDepths.reserve(description->nb_components);
            bool unsupported = (description->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_PAL
                | AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_ALPHA)) != 0;
            for (int component = 0; component < description->nb_components; ++component) {
                target.componentBitDepths.push_back(description->comp[component].depth);
                unsupported = unsupported || description->comp[component].depth != 8;
            }
            if (unsupported) {
                diagnostic(target.diagnostics, budget, "Declared pixel format is outside the current BGR8 decoder support.");
            }
        } else {
            diagnostic(target.diagnostics, budget, "Pixel format identifier is preserved but its component layout is unknown.");
        }
    } else {
        diagnostic(target.diagnostics, budget, "Pixel format is not yet known from the stream probe.");
    }
    target.color.matrix = namedValue(parameters.color_space, AVCOL_SPC_UNSPECIFIED,
        av_color_space_name(parameters.color_space), budget);
    target.color.range = namedValue(parameters.color_range, AVCOL_RANGE_UNSPECIFIED,
        av_color_range_name(parameters.color_range), budget);
    target.color.primaries = namedValue(parameters.color_primaries, AVCOL_PRI_UNSPECIFIED,
        av_color_primaries_name(parameters.color_primaries), budget);
    target.color.transfer = namedValue(parameters.color_trc, AVCOL_TRC_UNSPECIFIED,
        av_color_transfer_name(parameters.color_trc), budget);
    target.color.chromaLocation = namedValue(parameters.chroma_location, AVCHROMA_LOC_UNSPECIFIED,
        av_chroma_location_name(parameters.chroma_location), budget);
    if (!target.color.matrix || !target.color.range || !target.color.primaries || !target.color.transfer) {
        diagnostic(target.diagnostics, budget, "One or more stream color tags are unspecified; probe does not establish normalized color support.");
    }
    if (pixelDescription != nullptr && (pixelDescription->flags & AV_PIX_FMT_FLAG_RGB) == 0
        && (parameters.color_space != AVCOL_SPC_BT709 && parameters.color_space != AVCOL_SPC_BT470BG
            && parameters.color_space != AVCOL_SPC_SMPTE170M)) {
        diagnostic(target.diagnostics, budget, "Current YUV decoding requires a declared BT.709 or BT.601 color matrix.");
    }
    if (pixelDescription != nullptr && (pixelDescription->flags & AV_PIX_FMT_FLAG_RGB) == 0
        && parameters.color_range != AVCOL_RANGE_MPEG && parameters.color_range != AVCOL_RANGE_JPEG) {
        diagnostic(target.diagnostics, budget, "Current YUV decoding requires a declared limited or full color range.");
    }
    switch (parameters.color_primaries) {
    case AVCOL_PRI_UNSPECIFIED:
    case AVCOL_PRI_BT709:
    case AVCOL_PRI_BT470BG:
    case AVCOL_PRI_SMPTE170M:
        break;
    default:
        diagnostic(target.diagnostics, budget, "Declared color primaries require normalization outside the current reader support.");
    }
    switch (parameters.color_trc) {
    case AVCOL_TRC_UNSPECIFIED:
    case AVCOL_TRC_BT709:
    case AVCOL_TRC_SMPTE170M:
    case AVCOL_TRC_GAMMA22:
    case AVCOL_TRC_GAMMA28:
    case AVCOL_TRC_IEC61966_2_1:
        break;
    default:
        diagnostic(target.diagnostics, budget, "Declared transfer characteristic is outside the current SDR sample path.");
    }
    target.displayTransform = displayTransform(source, budget, target.diagnostics);
}

} // namespace

Result<MediaInfo> extractMetadata(AVFormatContext* context, const SourceSpec& source,
    std::uint64_t fileSize, FileIdentity identity, FileModificationTime modified, const ReaderOptions& options,
    const ContainerBoundsReport& containerBounds) {
    try {
        MetadataBudget budget{options};
        budget.records(1, sizeof(MediaInfo));
        budget.bytes(static_cast<std::uint64_t>(source.sourceId.value().size()) + 1U);
        const auto& nativePath = source.path.native();
        if (nativePath.size() > (std::numeric_limits<std::uint64_t>::max() / sizeof(std::filesystem::path::value_type)) - 1U) {
            return makeError(ErrorCode::ResourceExhausted, "Source path is too large to inventory.");
        }
        budget.bytes((static_cast<std::uint64_t>(nativePath.size()) + 1U) * sizeof(std::filesystem::path::value_type));
        MediaInfo result{source.sourceId, source.timelineRevision, fileSize,
            context->iformat != nullptr ? budget.text(context->iformat->name) : std::string{}, {}, {}, {}, {}};
        result.sourcePath = source.path;
        result.fileIdentity = identity;
        result.lastModified = modified;
        const auto inspected = std::string{containerBounds.kind == ContainerKind::IsoBmff
            ? "Declared MP4 top-level bounds scan inspected " : "Scoped Matroska/WebM declaration/header scan inspected "}
            + std::to_string(containerBounds.inspectedHeaders)
            + " headers. This does not verify complete payload, codec, CRC, nested-structure, or timeline integrity.";
        diagnostic(result.diagnostics, budget, inspected.c_str());
        if (containerBounds.unknownSizeEncountered || !containerBounds.reachedPhysicalEof) {
            diagnostic(result.diagnostics, budget,
                "Open-ended or unknown-size declarations limit the scan coverage; decoder EOF is not proof of intact media.");
        }
        result.metadata = dictionary(context->metadata, budget);
        if (const auto start = optionalPts(context->start_time)) {
            result.containerStart = Timestamp{*start, {1, AV_TIME_BASE}};
        }
        if (const auto duration = optionalPts(context->duration); duration && *duration >= 0) {
            result.containerDuration = Timestamp{*duration, {1, AV_TIME_BASE}};
        }
        if (context->nb_streams > 0 && context->streams == nullptr) {
            malformed("Container declares streams without a stream list.");
        }
        budget.records(context->nb_streams, sizeof(StreamInfo));
        result.streams.reserve(context->nb_streams);
        std::optional<int> firstDefaultVideo;
        for (unsigned int i = 0; i < context->nb_streams; ++i) {
            auto* stream = context->streams[i];
            if (stream == nullptr || stream->codecpar == nullptr || stream->index < 0
                || static_cast<unsigned int>(stream->index) != i) {
                malformed("Container stream identity or codec parameters are invalid.");
            }
            const auto* codec = stream->codecpar;
            const bool attached = (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
            StreamInfo information{stream->index, mediaType(codec->codec_type),
                budget.text(avcodec_get_name(codec->codec_id)), optionalRational(stream->time_base), optionalPts(stream->start_time),
                optionalPts(stream->duration), optionalRational(stream->avg_frame_rate),
                optionalRational(av_guess_sample_aspect_ratio(context, stream, nullptr)),
                codec->width, codec->height, codec->sample_rate, codec->ch_layout.nb_channels, attached, stream->disposition};
            if (codec->codec_id != AV_CODEC_ID_NONE) {
                information.codecId = static_cast<std::int32_t>(codec->codec_id);
            }
            information.metadata = dictionary(stream->metadata, budget);
            if (codec->bits_per_raw_sample > 0) {
                information.bitsPerRawSample = codec->bits_per_raw_sample;
            }
            if (codec->bits_per_coded_sample > 0) {
                information.bitsPerCodedSample = codec->bits_per_coded_sample;
            }
            if (stream->nb_frames > 0) {
                information.declaredFrameCount = static_cast<FrameIndex>(stream->nb_frames);
            }
            if (codec->codec_type == AVMEDIA_TYPE_VIDEO) {
                videoMetadata(*stream, information, budget);
                if (!attached) {
                    if (!result.defaultVideoStream) {
                        result.defaultVideoStream = stream->index;
                    }
                    if (!firstDefaultVideo && (stream->disposition & AV_DISPOSITION_DEFAULT) != 0) {
                        firstDefaultVideo = stream->index;
                    }
                }
            } else if (codec->codec_type == AVMEDIA_TYPE_AUDIO) {
                information.audioChannelLayout = channelLayout(codec->ch_layout, budget, information.diagnostics);
            }
            result.streams.push_back(std::move(information));
        }
        if (firstDefaultVideo) {
            result.defaultVideoStream = firstDefaultVideo;
        }
        if (options.videoStreamIndex) {
            result.defaultVideoStream = options.videoStreamIndex; // Validated by InputSession::open.
        }
        return result;
    } catch (const MetadataFailure& failure) {
        return failure.error;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while copying media metadata.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while copying media metadata.");
    }
}

} // namespace acgv::media::detail
