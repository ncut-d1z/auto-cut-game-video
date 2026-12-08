#pragma once

#include "acgv/core/ids.hpp"
#include "acgv/core/result.hpp"
#include "acgv/core/time.hpp"

#include <cstdint>
#include <array>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <variant>
#include <vector>

namespace acgv::media {

struct SourceSpec {
    std::filesystem::path path;
    SourceId sourceId;
    TimelineRevision timelineRevision;
};

struct ReaderOptions {
    // Both probe and reader validate an explicit ordinary video stream choice;
    // probe still inventories every stream and reports the selected default.
    std::optional<std::int32_t> videoStreamIndex;
    // Controlled BGR output allocation limit, not a process/library RAM promise.
    std::uint64_t maxFrameBytes{256ULL * 1024ULL * 1024ULL};
    std::int32_t decoderThreads{1};
    // Budgets for the metadata value records/text copied into our result,
    // including tags, channel maps, descriptions and transforms. They do not
    // bound FFmpeg's own demuxer allocations or allocator overhead.
    std::uint64_t maxMetadataBytes{4ULL * 1024ULL * 1024ULL};
    std::uint64_t maxMetadataEntries{4096};
};

enum class MediaType { Video, Audio, Subtitle, Attachment, Data, Unknown };

// Strings preserve the bytes FFmpeg exposes; they are not asserted to be UTF-8.
struct MetadataEntry {
    std::string key{};
    std::string value{};
};

struct NamedMetadataValue {
    std::int32_t value{};
    std::optional<std::string> name{};
};

struct ColorInfo {
    std::optional<NamedMetadataValue> matrix{};
    std::optional<NamedMetadataValue> range{};
    std::optional<NamedMetadataValue> primaries{};
    std::optional<NamedMetadataValue> transfer{};
    std::optional<NamedMetadataValue> chromaLocation{};
};

enum class ChannelOrder { Unspecified, Native, Custom, Ambisonic, Unknown };

struct ChannelInfo {
    std::int32_t id{};
    std::optional<std::string> name{};
    std::optional<std::string> customName{};
};

struct ChannelLayoutInfo {
    ChannelOrder order{ChannelOrder::Unspecified};
    std::int32_t rawOrder{};
    std::int32_t channelCount{};
    std::optional<std::uint64_t> nativeMask{};
    std::optional<std::uint64_t> nonDiegeticMask{};
    std::vector<ChannelInfo> channelMap{};
    std::optional<std::string> description{};
};

enum class DisplayTransformStatus { Unspecified, Identity, RequiresNormalization };

struct DisplayTransformInfo {
    // FFmpeg's original nine fixed-point values, not a normalized transform.
    std::optional<std::array<std::int32_t, 9>> matrix{};
    std::optional<std::string> matrixSource{};
    // Counterclockwise angle reported by FFmpeg; a hint that cannot represent
    // arbitrary reflection, translation, scale, or perspective by itself. A
    // finite angle does not establish that the full matrix is invertible.
    std::optional<double> rotationDegrees{};
    std::optional<std::string> rotationTag{};
    std::optional<std::string> rotationTagSource{};
    std::optional<double> rotationTagDegrees{};
    DisplayTransformStatus status{DisplayTransformStatus::Unspecified};
};

enum class FileIdentityKind { PosixDeviceInode, WindowsVolumeFileIndex };

struct FileIdentity {
    FileIdentityKind kind{FileIdentityKind::PosixDeviceInode};
    std::uint64_t volumeOrDevice{};
    std::uint64_t fileIndexOrInode{};
    bool operator==(const FileIdentity&) const = default;
};

struct UnixFileModificationTime {
    std::int64_t secondsSince1970{};
    std::uint32_t nanoseconds{};
    bool operator==(const UnixFileModificationTime&) const = default;
};

struct WindowsFileModificationTime {
    std::uint64_t ticks100nsSince1601{};
    bool operator==(const WindowsFileModificationTime&) const = default;
};

using FileModificationTime = std::variant<UnixFileModificationTime, WindowsFileModificationTime>;

struct StreamInfo {
    std::int32_t index;
    MediaType type;
    std::string codecName;
    std::optional<Rational> timeBase;
    std::optional<std::int64_t> startPts;
    std::optional<std::int64_t> durationPts;
    std::optional<Rational> averageFrameRate; // Descriptive, never a frame clock.
    std::optional<Rational> sampleAspectRatio;
    std::int32_t width;
    std::int32_t height;
    std::int32_t sampleRate;
    std::int32_t channels;
    bool attachedPicture;
    std::int32_t disposition;
    // Raw FFmpeg codec ID together with codecName. Persistent formats must not
    // treat a library enum integer as a project-defined stable enumeration.
    std::optional<std::int32_t> codecId{};
    std::vector<MetadataEntry> metadata{};
    std::optional<NamedMetadataValue> pixelFormat{};
    std::vector<std::int32_t> componentBitDepths{};
    std::optional<std::int32_t> bitsPerRawSample{};
    std::optional<std::int32_t> bitsPerCodedSample{};
    ColorInfo color{};
    std::optional<ChannelLayoutInfo> audioChannelLayout{};
    DisplayTransformInfo displayTransform{};
    // Container-declared count only; it is not an independently decoded count.
    std::optional<FrameIndex> declaredFrameCount{};
    std::vector<std::string> diagnostics{};
};

struct MediaInfo {
    SourceId sourceId;
    TimelineRevision timelineRevision;
    std::uint64_t fileSize;
    std::string containerName;
    std::vector<StreamInfo> streams;
    std::optional<std::int32_t> defaultVideoStream;
    // Raw container hints only. P1-T05 must establish a common trusted origin.
    std::optional<Timestamp> containerStart;
    std::optional<Timestamp> containerDuration;
    std::filesystem::path sourcePath{};
    std::optional<FileIdentity> fileIdentity{};
    std::optional<FileModificationTime> lastModified{};
    std::vector<MetadataEntry> metadata{};
    std::vector<std::string> diagnostics{};
};

[[nodiscard]] Result<MediaInfo> probeMedia(const SourceSpec& source,
    ReaderOptions options = {}, std::stop_token stop = {});

} // namespace acgv::media
