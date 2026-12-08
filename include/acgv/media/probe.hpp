#pragma once

#include "acgv/core/ids.hpp"
#include "acgv/core/result.hpp"
#include "acgv/core/time.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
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
};

enum class MediaType { Video, Audio, Subtitle, Attachment, Data, Unknown };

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
};

[[nodiscard]] Result<MediaInfo> probeMedia(const SourceSpec& source,
    ReaderOptions options = {}, std::stop_token stop = {});

} // namespace acgv::media
