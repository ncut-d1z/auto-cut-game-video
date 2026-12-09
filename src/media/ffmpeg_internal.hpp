#pragma once

#include "acgv/media/probe.hpp"
#include "matroska_timing.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

#include <cstdio>
#include <memory>

namespace acgv::media::detail {

struct ContainerBoundsReport;

struct CodecDeleter {
    void operator()(AVCodecContext* value) const noexcept { avcodec_free_context(&value); }
};
struct FrameDeleter {
    void operator()(AVFrame* value) const noexcept { av_frame_free(&value); }
};
struct PacketDeleter {
    void operator()(AVPacket* value) const noexcept { av_packet_free(&value); }
};
struct ScaleDeleter {
    void operator()(SwsContext* value) const noexcept { sws_freeContext(value); }
};
using CodecPtr = std::unique_ptr<AVCodecContext, CodecDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using ScalePtr = std::unique_ptr<SwsContext, ScaleDeleter>;

[[nodiscard]] Error ffmpegError(ErrorCode code, const char* operation, int result);
[[nodiscard]] std::optional<std::int64_t> optionalPts(std::int64_t value) noexcept;
[[nodiscard]] std::optional<Rational> optionalRational(AVRational value) noexcept;
// Revalidate the native identity/size/mtime retained by a previous reader,
// including after that reader has released its input handle at EOF.
[[nodiscard]] Status verifySourceSnapshot(const MediaInfo& expected);
[[nodiscard]] Result<MediaInfo> extractMetadata(AVFormatContext* context, const SourceSpec& source,
    std::uint64_t fileSize, FileIdentity identity, FileModificationTime modified, const ReaderOptions& options,
    const ContainerBoundsReport& containerBounds);

// Owns a read-only ordinary file and custom AVIO. No URL is given to FFmpeg,
// and every demuxer request to open an additional resource is denied.
class InputSession {
public:
    [[nodiscard]] static Result<std::unique_ptr<InputSession>> open(
        const SourceSpec& source, ReaderOptions options, std::stop_token stop);
    ~InputSession();
    InputSession(const InputSession&) = delete;
    InputSession& operator=(const InputSession&) = delete;

    [[nodiscard]] AVFormatContext* format() const noexcept;
    [[nodiscard]] std::uint64_t fileSize() const noexcept;
    void setStopToken(std::stop_token stop) noexcept;
    [[nodiscard]] Status checkState() const;
    [[nodiscard]] Result<MediaInfo> metadata() const;
    // Independent raw timing qualification on the owned read-only file.
    // The scanner restores stdio position and does not change AVIO state.
    [[nodiscard]] Result<MatroskaTimingReport> timingPolicy() const;
    [[nodiscard]] Result<MatroskaTimelineReport> timelineBlocks(
        const MatroskaTimelineVisitor& visitor) const;
    [[nodiscard]] Result<MatroskaVideoTailReport> videoTail(
        const MatroskaVideoBlockVisitor& visitor) const;

private:
    struct State;
    explicit InputSession(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

} // namespace acgv::media::detail
