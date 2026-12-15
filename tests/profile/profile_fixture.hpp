#pragma once

// Shared real PNG and schema-v1 inputs for the profile and vision contracts.
#include "acgv/profile/profile.hpp"
#include "../media/test_support.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace acgv::testprofile {

using profile::GameProfile;
using profile::Json;
using profile::ProfileLimits;
using profile::parseGameProfile;
using testmedia::TestDirectory;
using testmedia::check;
using testmedia::take;

struct ShaDeleter {
    void operator()(AVSHA* pointer) const noexcept { av_free(pointer); }
};

inline std::string encodedSha256(std::span<const std::uint8_t> bytes) {
    const std::unique_ptr<AVSHA, ShaDeleter> context{av_sha_alloc()};
    check(context != nullptr, "Allocate fixture SHA-256 context.");
    check(av_sha_init(context.get(), 256) == 0, "Initialize fixture SHA-256.");
    av_sha_update(context.get(), bytes.data(), bytes.size());
    std::array<std::uint8_t, 32> digest{};
    av_sha_final(context.get(), digest.data());
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2U);
    for (const auto value : digest) {
        result.push_back(digits[value >> 4U]);
        result.push_back(digits[value & 15U]);
    }
    return result;
}

inline void writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    check(output.is_open(), "Open fixture PNG output.");
    output.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(!output.fail(), "Write fixture PNG completely.");
}

inline void verifyEncodedFixture(const std::vector<std::uint8_t>& bytes,
    std::int32_t width, std::int32_t height) {
    check(bytes.size() >= 24, "PNG fixture has a complete IHDR dimension prefix.");
    const auto dimension = [&](std::size_t offset) {
        return (static_cast<std::uint32_t>(bytes[offset]) << 24U)
            | (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U)
            | (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U)
            | static_cast<std::uint32_t>(bytes[offset + 3U]);
    };
    check(dimension(16) == static_cast<std::uint32_t>(width) &&
        dimension(20) == static_cast<std::uint32_t>(height),
        "Independent PNG IHDR dimensions match the fixture declaration.");
    const auto decoded = cv::imdecode(bytes, cv::IMREAD_UNCHANGED);
    check(decoded.cols == width && decoded.rows == height && decoded.type() == CV_8UC3,
        "Independent fixture decode confirms the intended RGB raster dimensions and type.");
}

struct AssetFixture {
    TestDirectory directory;
    std::string relativePath{"assets/template.png"};
    std::vector<std::uint8_t> encoded;
    std::vector<std::uint8_t> expectedBgr;
    std::string hash;
    std::int32_t width{4};
    std::int32_t height{3};

    AssetFixture() {
        cv::Mat pixels(height, width, CV_8UC3);
        check(pixels.rows == height && pixels.cols == width && pixels.type() == CV_8UC3,
            "Construct the intended fixture raster before writing any pixels.");
        for (std::int32_t y = 0; y < height; ++y) {
            for (std::int32_t x = 0; x < width; ++x) {
                auto& value = pixels.at<cv::Vec3b>(y, x);
                value[0] = static_cast<std::uint8_t>(17 + x * 41 + y * 7);
                value[1] = static_cast<std::uint8_t>(29 + x * 13 + y * 31);
                value[2] = static_cast<std::uint8_t>(211 - x * 19 - y * 23);
                expectedBgr.insert(expectedBgr.end(), {value[0], value[1], value[2]});
            }
        }
        check(cv::imencode(".png", pixels, encoded), "Encode real fixture PNG.");
        verifyEncodedFixture(encoded, width, height);
        hash = encodedSha256(encoded);
        check(std::filesystem::create_directory(directory.path() / "assets"),
            "Create fixture asset subdirectory.");
        writeBytes(path(), encoded);
    }

    [[nodiscard]] std::filesystem::path path() const {
        return directory.path() / relativePath;
    }
};

inline Json profileDocument(const AssetFixture& asset, const Json& referenceFrame) {
    const auto pattern = [&](const char* id, const char* eventType) {
        return Json{{"id", id}, {"name", std::string{id} + " 模板"},
            {"eventType", eventType}, {"enabled", true}, {"image", asset.relativePath},
            {"assetHash", asset.hash}, {"referenceFrame", referenceFrame},
            {"sourceRoiPx", Json::array({8, 10, asset.width, asset.height})},
            {"method", "TM_CCOEFF_NORMED"}, {"preprocess", "GRAYSCALE"},
            {"threshold", 0.8}, {"scaleMode", "FIXED"}};
    };
    return Json{{"schemaVersion", 1}, {"profileId", "profile-original"},
        {"revision", "revision-original"}, {"name", "合成游戏配置"},
        {"referenceSize", {{"width", 1920}, {"height", 1080}}},
        {"templates", Json::array({pattern("start-01", "START"), pattern("end-01", "END")})},
        {"analysis", {{"mode", "DENSE"}}},
        {"temporal", {{"minHits", 2}, {"minDurationMs", 0}, {"maxGapMs", 200},
            {"minMatchDurationMs", nullptr}, {"maxMatchDurationMs", nullptr}}},
        {"boundaries", {{"startAnchor", "FIRST_HIT"}, {"endAnchor", "LAST_HIT"},
            {"startOffsetMs", -15}, {"endOffsetMs", 20},
            {"preRollMs", 50}, {"postRollMs", 75}}}};
}

inline Json referenceDocument() {
    const Json key{{"sourceId", "synthetic-source"}, {"streamIndex", 3},
        {"timelineRevision", "18446744073709551615"},
        {"displayIndex", "9007199254740993"},
        {"originalPts", "-9007199254740993"},
        {"bestEffortPts", "-9007199254740992"},
        {"timeBase", {{"num", 1}, {"den", 1000}}}, {"timestampQuality", "ORIGINAL"}};
    return Json{{"sourceId", "synthetic-source"}, {"streamIndex", 3},
        {"timelineRevision", "18446744073709551615"},
        {"sourceIdentity", {{"kind", "POSIX_DEVICE_INODE"},
            {"volumeOrDevice", "18446744073709551615"},
            {"fileIndexOrInode", "9007199254740995"},
            {"fileSizeBytes", "18446744073709551615"},
            {"lastModified", {{"secondsSince1970", "-9223372036854775808"},
                {"nanoseconds", 999999999}}}}},
        {"frameKey", key}, {"displaySize", {{"width", 1920}, {"height", 1080}}},
        {"displayTransform", {{"status", "IDENTITY"},
            {"matrix", Json::array({65536, 0, 0, 0, 65536, 0, 0, 0, 1073741824})},
            {"matrixSource", "stream"}, {"rotationDegrees", 0.0}}},
        {"sampleAspectRatio", {{"num", 1}, {"den", 1}}}};
}

inline Json profileDocument(const AssetFixture& asset) {
    return profileDocument(asset, referenceDocument());
}

inline GameProfile parse(const Json& document, ProfileLimits limits = {}) {
    return take(parseGameProfile(document.dump(), limits), "Parse test profile");
}

} // namespace acgv::testprofile
