#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace acgv::testmedia {

enum class FixtureCodec { Ffv1Bgr, Mpeg4Yuv, Ffv1Yuv };

struct FixtureSpec {
    FixtureCodec codec{FixtureCodec::Ffv1Bgr};
    std::int32_t width{65};
    std::int32_t height{49};
    // Independent authoring truth, in milliseconds. Values must increase.
    std::vector<std::int64_t> ptsMs{2'000, 2'040, 2'080, 2'120, 2'160, 2'200};
    std::int64_t lastDurationMs{40};
    std::int32_t sampleAspectRatioNum{1};
    std::int32_t sampleAspectRatioDen{1};
    // Test-only overrides using FFmpeg's AVColor* numeric enum values.
    // Missing overrides select the explicit BT.709 SDR authoring defaults.
    std::optional<std::int32_t> colorPrimaries;
    std::optional<std::int32_t> colorTransfer;
    std::optional<std::int32_t> chromaLocation;
    std::int32_t gopSize{30};
};

struct Fixture {
    std::filesystem::path path;
    FixtureSpec specification;
    // The muxer can select a different stream time base. These values are
    // calculated from authoring truth after write_header, not by the reader.
    std::int32_t timeBaseNum;
    std::int32_t timeBaseDen;
    std::vector<std::int64_t> expectedPts;
    std::size_t writtenPackets;
    bool observedPacketReordering;
};

struct FixtureAuthoringLimits {
    // The usual tiny integration-fixture limits remain the default. A caller
    // can explicitly opt into the benchmark envelope, bounded by the fixed
    // implementation ceilings of 4096 pixels per axis and 16 frames.
    std::int32_t maxDimension{512};
    std::size_t maxFrames{16};
};

// Test-only encoder/muxer. Uses FFmpeg C API and custom local Unicode IO;
// never invokes ffmpeg.exe or opens a network protocol.
[[nodiscard]] Fixture writeFixture(const std::filesystem::path& path,
                                   const FixtureSpec& specification = {},
                                   FixtureAuthoringLimits limits = {});

// RGB bytes are defined independently of the decoding/conversion code.
[[nodiscard]] std::uint8_t expectedBgrByte(std::size_t frameIndex,
    std::int32_t x, std::int32_t y, std::int32_t channel) noexcept;
[[nodiscard]] std::uint8_t expectedMpegLuma(std::size_t frameIndex) noexcept;

} // namespace acgv::testmedia
