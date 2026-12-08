#pragma once

#include "acgv/core/model.hpp"
#include "acgv/media/probe.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <variant>
#include <vector>

namespace acgv::media {

struct BgrFrame {
    FrameKey key;
    std::int32_t width;
    std::int32_t height;
    std::int32_t stride;
    std::shared_ptr<const std::vector<std::uint8_t>> pixels;
    // Decoder-reported duration hint, not a verified end-of-frame/media boundary.
    std::optional<Timestamp> duration;
    std::optional<Rational> sampleAspectRatio;
    std::uint64_t formatEpoch;
    std::string sourcePixelFormat;
    // Source matrix/range used for conversion. The output is full-range BGR8.
    std::string colorMatrix;
    std::string colorRange;
    // BGR values retain these source characteristics. No gamut or transfer
    // transformation is performed; unspecified metadata remains unspecified.
    std::string colorPrimaries;
    std::string colorTransfer;
    std::string chromaLocation;
    std::vector<std::string> diagnostics;
    // Decoder key-frame flag is only a seek candidate, never identity proof.
    bool randomAccessCandidate{false};
};

struct EndOfStream {
    FrameIndex decodedFrames;
    // EOF alone does not establish a trustworthy final frame boundary.
};

using ReadOutcome = std::variant<BgrFrame, EndOfStream>;

// One worker owns a reader. Callers may retain immutable frame buffers, but
// should bound their own retention. The public API remains sequential; indexed
// retrieval uses a separate session and a private unanchored seek entry point.
class SequentialVideoReader {
public:
    [[nodiscard]] static Result<std::unique_ptr<SequentialVideoReader>> open(
        const SourceSpec& source, ReaderOptions options = {}, std::stop_token stop = {});
    ~SequentialVideoReader();
    SequentialVideoReader(const SequentialVideoReader&) = delete;
    SequentialVideoReader& operator=(const SequentialVideoReader&) = delete;
    SequentialVideoReader(SequentialVideoReader&&) = delete;
    SequentialVideoReader& operator=(SequentialVideoReader&&) = delete;

    [[nodiscard]] const MediaInfo& info() const noexcept;
    [[nodiscard]] Result<ReadOutcome> readNext(std::stop_token stop = {});

private:
    friend class IndexedVideoReader;
    // Internal local-replay entry point. Subsequent keys have no global
    // displayIndex until the caller independently aligns them to its index.
    [[nodiscard]] Status seekForReplay(Timestamp rawTime, std::stop_token stop);
    struct Impl;
    explicit SequentialVideoReader(std::unique_ptr<Impl> implementation);
    std::unique_ptr<Impl> impl_;
};

} // namespace acgv::media
