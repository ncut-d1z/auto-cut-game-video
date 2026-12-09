#pragma once

#include "acgv/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace acgv::profile {

struct AssetLimits {
    std::uint64_t maxEncodedBytes{16ULL * 1024ULL * 1024ULL};
    std::uint64_t maxPixels{16ULL * 1024ULL * 1024ULL};
    // Sum of the decoded native raster and retained three-channel BGR raster.
    // This is a controlled raster budget, not a decoder/process RSS bound.
    std::uint64_t maxDecodedBytes{64ULL * 1024ULL * 1024ULL};
    std::uint32_t maxPathComponents{32};
};

struct TemplateAssetRequest {
    std::filesystem::path rootDirectory;
    // Portable UTF-8, slash-separated relative path, ending in .png.
    std::string relativePath;
    // Exact lowercase SHA-256 of the encoded PNG bytes, not of decoded pixels.
    std::string expectedSha256;
    std::int32_t expectedWidth{};
    std::int32_t expectedHeight{};
};

class TemplateAsset final {
public:
    [[nodiscard]] std::int32_t width() const noexcept { return width_; }
    [[nodiscard]] std::int32_t height() const noexcept { return height_; }
    [[nodiscard]] std::int32_t stride() const noexcept { return stride_; }
    [[nodiscard]] std::uint64_t encodedBytes() const noexcept { return encodedBytes_; }
    [[nodiscard]] const std::string& sha256() const noexcept { return sha256_; }
    [[nodiscard]] const std::string& relativePath() const noexcept { return relativePath_; }
    [[nodiscard]] std::span<const std::uint8_t> bgrPixels() const noexcept { return pixels_; }

private:
    TemplateAsset(std::int32_t width, std::int32_t height, std::uint64_t encodedBytes,
        std::string sha256, std::string relativePath, std::vector<std::uint8_t> pixels);
    friend Result<std::shared_ptr<const TemplateAsset>> loadTemplateAsset(
        const TemplateAssetRequest&, AssetLimits, std::stop_token);
    std::int32_t width_;
    std::int32_t height_;
    std::int32_t stride_;
    std::uint64_t encodedBytes_;
    std::string sha256_;
    std::string relativePath_;
    std::vector<std::uint8_t> pixels_;
};

// No filesystem access. Validates the portable path contract used by schema v1.
[[nodiscard]] Status validateTemplateAssetPath(std::string_view relativePath,
    std::uint32_t maxComponents = 32);

// Read-only, bounded loading under a native directory anchor. Symlink/reparse
// components, special files, unsupported PNG semantics, wrong hash/size and
// source mutation are explicit failures. PNG policy: noninterlaced 8-bit grey/RGB;
// tEXt, pHYs and tIME are the only allowed ancillary chunks. Alpha, palette,
// APNG, ICC/gamma/chromaticity, compressed text and orientation are unsupported.
// Output is an independent immutable BGR raster; no writable cv::Mat escapes.
[[nodiscard]] Result<std::shared_ptr<const TemplateAsset>> loadTemplateAsset(
    const TemplateAssetRequest& request, AssetLimits limits = {}, std::stop_token stop = {});

} // namespace acgv::profile
