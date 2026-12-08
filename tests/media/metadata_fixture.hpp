#pragma once

#include <array>
#include <cstdint>
#include <filesystem>

namespace acgv::testmedia {

enum class VideoDefaults { Second, Both, Neither };

struct MultiStreamFixture {
    std::filesystem::path path;
    std::int32_t firstVideo{0};
    std::int32_t secondVideo{1};
    std::int32_t monoAudio{2};
    std::int32_t stereoAudio{3};
    std::int32_t subtitle{4};
    std::int32_t attachment{5};
    std::int32_t expectedDefaultVideo{1};
};

struct CoverFixture {
    std::filesystem::path path;
    bool rotated;
    std::array<std::int32_t, 9> authoredDisplayMatrix{};
};

// Every input is locally generated through the existing C API fixture encoder;
// the additional streams below are muxed directly through FFmpeg C APIs.
[[nodiscard]] MultiStreamFixture writeMultiStreamFixture(const std::filesystem::path& path,
    VideoDefaults defaults = VideoDefaults::Second);
[[nodiscard]] CoverFixture writeCoverFixture(const std::filesystem::path& path, bool rotated = false);

} // namespace acgv::testmedia
