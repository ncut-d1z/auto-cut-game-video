#include "acgv/profile/template_asset.hpp"

#include "../media/test_support.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

using namespace acgv;
using namespace acgv::profile;
using acgv::testmedia::TestDirectory;
using acgv::testmedia::TestRun;
using acgv::testmedia::check;
using acgv::testmedia::expectError;
using acgv::testmedia::fileBytes;
using acgv::testmedia::take;
using Bytes = std::vector<std::uint8_t>;

static_assert(std::is_same_v<decltype(std::declval<const TemplateAsset&>().bgrPixels()),
    std::span<const std::uint8_t>>);
static_assert(!std::is_constructible_v<TemplateAsset, std::int32_t, std::int32_t,
    std::uint64_t, std::string, std::string, Bytes>);

std::filesystem::path utf8Path(std::string_view text) {
    return std::filesystem::path{std::u8string{reinterpret_cast<const char8_t*>(text.data()), text.size()}};
}

void writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    check(output.is_open(), "Open asset fixture for writing.");
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(!output.fail(), "Complete asset fixture write.");
}

std::string hashOf(std::span<const std::uint8_t> bytes) {
    const auto release = [](AVSHA* pointer) { av_free(pointer); };
    const std::unique_ptr<AVSHA, decltype(release)> context{av_sha_alloc(), release};
    check(context != nullptr && av_sha_init(context.get(), 256) == 0, "Initialize fixture SHA-256.");
    av_sha_update(context.get(), bytes.data(), bytes.size());
    std::array<std::uint8_t, 32> digest{};
    av_sha_final(context.get(), digest.data());
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) {
        result.push_back(digits[byte >> 4U]);
        result.push_back(digits[byte & 15U]);
    }
    return result;
}

cv::Mat image(int width = 5, int height = 3, int channels = 3) {
    cv::Mat result(height, width, CV_MAKETYPE(CV_8U, channels));
    for (int row = 0; row < height; ++row) {
        auto* pixel = result.ptr<std::uint8_t>(row);
        for (int column = 0; column < width; ++column) {
            for (int channel = 0; channel < channels; ++channel) {
                const auto offset = static_cast<std::size_t>(column * channels + channel);
                pixel[offset] = static_cast<std::uint8_t>((row * 37 + column * 23 + channel * 67) % 256);
            }
        }
    }
    return result;
}

Bytes encode(const cv::Mat& pixels) {
    Bytes result;
    check(cv::imencode(".png", pixels, result, {cv::IMWRITE_PNG_COMPRESSION, 1}), "Encode actual PNG fixture.");
    return result;
}

struct Fixture {
    TestDirectory directory;
    cv::Mat pixels;
    Bytes encoded;
    TemplateAssetRequest request;
    explicit Fixture(int channels = 3, std::string path = "assets/template.png")
        : pixels(image(5, 3, channels)), encoded(encode(pixels)),
          request{directory.path(), std::move(path), hashOf(encoded), pixels.cols, pixels.rows} {
        writeBytes(file(), encoded);
    }
    [[nodiscard]] std::filesystem::path file() const { return directory.path() / utf8Path(request.relativePath); }
    void replace(Bytes bytes) {
        encoded = std::move(bytes);
        request.expectedSha256 = hashOf(encoded);
        writeBytes(file(), encoded);
    }
};

void samePixels(const TemplateAsset& asset, const cv::Mat& expected) {
    check(asset.width() == expected.cols && asset.height() == expected.rows, "Retain actual template dimensions.");
    check(asset.stride() == expected.cols * 3, "Retain packed BGR row stride.");
    const auto actual = asset.bgrPixels();
    check(actual.size() == static_cast<std::size_t>(expected.cols * expected.rows * 3), "BGR raster length matches shape.");
    for (int row = 0; row < expected.rows; ++row) {
        const auto* source = expected.ptr<std::uint8_t>(row);
        for (int column = 0; column < expected.cols; ++column) {
            for (int channel = 0; channel < 3; ++channel) {
                const auto actualOffset = static_cast<std::size_t>((row * expected.cols + column) * 3 + channel);
                const auto sourceOffset = static_cast<std::size_t>(column * expected.channels()
                    + (expected.channels() == 1 ? 0 : channel));
                check(actual[actualOffset] == source[sourceOffset], "Every decoded BGR byte matches the independent source raster.");
            }
        }
    }
}

std::uint32_t read32(std::span<const std::uint8_t> bytes) {
    std::uint32_t result{};
    for (const auto byte : bytes.first(4)) result = result * 256U + byte;
    return result;
}
void append32(Bytes& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value >> 24U));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16U));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
    bytes.push_back(static_cast<std::uint8_t>(value));
}
void set32(Bytes& bytes, std::size_t offset, std::uint32_t value) {
    Bytes encoded;
    append32(encoded, value);
    std::copy(encoded.begin(), encoded.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
}

// Test-side bit-at-a-time reference, independent of the loader's CRC table.
std::uint32_t referenceCrc(std::span<const std::uint8_t> bytes) {
    std::uint32_t crc = 0xffffffffU;
    for (const auto byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const bool low = (crc & 1U) != 0;
            crc >>= 1U;
            if (low) crc ^= 0xedb88320U;
        }
    }
    return ~crc;
}

Bytes chunk(std::string_view type, std::span<const std::uint8_t> payload) {
    check(type.size() == 4 && payload.size() <= std::numeric_limits<std::uint32_t>::max(), "Bound test PNG chunk.");
    Bytes result;
    append32(result, static_cast<std::uint32_t>(payload.size()));
    for (const auto value : type) result.push_back(static_cast<std::uint8_t>(value));
    result.insert(result.end(), payload.begin(), payload.end());
    const auto crc = referenceCrc(std::span{result}.subspan(4));
    append32(result, crc);
    return result;
}

std::size_t chunkOffset(const Bytes& bytes, std::string_view wanted) {
    for (std::size_t offset = 8; offset + 12 <= bytes.size();) {
        const auto count = read32(std::span{bytes}.subspan(offset, 4));
        check(count <= bytes.size() - offset - 12, "Fixture chunk stays in bounds.");
        const std::string_view type{reinterpret_cast<const char*>(bytes.data() + offset + 4), 4};
        if (type == wanted) return offset;
        offset += static_cast<std::size_t>(count) + 12;
    }
    throw std::runtime_error{"Cannot find fixture PNG chunk."};
}

Bytes insertChunk(Bytes bytes, std::string_view type, Bytes payload, std::string_view before = "IDAT") {
    const auto offset = chunkOffset(bytes, before);
    const auto added = chunk(type, payload);
    bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(offset), added.begin(), added.end());
    return bytes;
}
void rechecksum(Bytes& bytes, std::size_t offset) {
    const auto count = read32(std::span{bytes}.subspan(offset, 4));
    const auto crc = referenceCrc(std::span{bytes}.subspan(offset + 4, static_cast<std::size_t>(count) + 4));
    set32(bytes, offset + 8 + count, crc);
}

Bytes pngWithIdats(const Bytes& original, const std::vector<Bytes>& payloads) {
    const auto firstData = chunkOffset(original, "IDAT");
    const auto end = chunkOffset(original, "IEND");
    Bytes result(original.begin(), original.begin() + static_cast<std::ptrdiff_t>(firstData));
    for (const auto& payload : payloads) {
        const auto next = chunk("IDAT", payload);
        result.insert(result.end(), next.begin(), next.end());
    }
    result.insert(result.end(), original.begin() + static_cast<std::ptrdiff_t>(end), original.end());
    return result;
}

Bytes unfilteredScanlines(const cv::Mat& pixels) {
    Bytes result;
    for (int row = 0; row < pixels.rows; ++row) {
        result.push_back(0); // PNG filter NONE.
        const auto* source = pixels.ptr<std::uint8_t>(row);
        for (int column = 0; column < pixels.cols; ++column) {
            if (pixels.channels() == 1) result.push_back(source[column]);
            else {
                const auto offset = static_cast<std::size_t>(column) * 3U;
                result.push_back(source[offset + 2]);
                result.push_back(source[offset + 1]);
                result.push_back(source[offset]);
            }
        }
    }
    return result;
}

Bytes compressedScanlines(const Bytes& raw) {
    check(raw.size() <= std::numeric_limits<uLong>::max(), "Bound test compression input.");
    auto size = compressBound(static_cast<uLong>(raw.size()));
    Bytes compressed(static_cast<std::size_t>(size));
    check(compress2(compressed.data(), &size, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_COMPRESSION) == Z_OK,
        "Create independently compressed PNG scanlines.");
    compressed.resize(static_cast<std::size_t>(size));
    return compressed;
}

void portablePaths() {
    for (const auto* path : {"template.png", "assets/start.2.png", "assets/space name.png", "\xe6\xa8\xa1\xe6\x9d\xbf/\xe5\xbc\x80\xe5\xa7\x8b.png"}) {
        check(!errorIf(validateTemplateAssetPath(path)), "Accept portable ordinary UTF-8 relative PNG path.");
    }
    for (const auto* path : {"", "/a.png", "//host/share/a.png", "C:/a.png", "C:a.png", "a\\b.png", "../a.png",
             "a/../b.png", "./a.png", "a//b.png", "a.png/", "a/b.PNG", "a.jpg", "a./b.png", "a /b.png",
             "NUL.png", "a/Con.PNG", "com1/a.png", "LPT9.png", "COM\xc2\xb9.png", "a:stream.png",
             "a?.png", "a*.png", "a|b.png", "a<.png", "a>.png", "a\".png", "a\n.png"}) {
        expectError(validateTemplateAssetPath(path), ErrorCode::InvalidConfig, "reject nonportable path");
    }
    expectError(validateTemplateAssetPath(std::string{"a\0b.png", 7}), ErrorCode::InvalidConfig, "embedded path null");
    for (const auto& invalid : {std::string{"\xc0\xaf.png"}, std::string{"\xed\xa0\x80.png"},
             std::string{"\xf4\x90\x80\x80.png"}, std::string{"\xe4\xb8.png"}}) {
        expectError(validateTemplateAssetPath(invalid), ErrorCode::InvalidConfig, "invalid UTF-8 path");
    }
    check(!errorIf(validateTemplateAssetPath("a/b.png", 2)), "Component budget includes the file component.");
    expectError(validateTemplateAssetPath("a/b.png", 1), ErrorCode::ResourceExhausted, "component budget");
    expectError(validateTemplateAssetPath("a.png", 0), ErrorCode::InvalidArgument, "zero component budget");
    expectError(validateTemplateAssetPath(std::string(32764, 'x') + ".png"), ErrorCode::ResourceExhausted, "path byte budget");
}

void realRasterLoading() {
    for (const int channels : {1, 3}) {
        Fixture fixture{channels, "\xe6\xa8\xa1\xe6\x9d\xbf/\xe5\xbc\x80\xe5\xa7\x8b.png"};
        const auto asset = take(loadTemplateAsset(fixture.request), "load actual PNG");
        check(asset != nullptr, "Loader returns an owned immutable asset.");
        samePixels(*asset, fixture.pixels);
        check(asset->sha256() == fixture.request.expectedSha256 && asset->encodedBytes() == fixture.encoded.size(),
            "Retain encoded file digest and size.");
        check(asset->relativePath() == fixture.request.relativePath, "Retain portable source-relative path.");
        check(fileBytes(fixture.file()) == fixture.encoded, "Loading never writes the PNG source.");
    }
}

void independentLifetime() {
    Fixture fixture;
    const auto first = take(loadTemplateAsset(fixture.request), "snapshot original PNG");
    const auto shared = first;
    const Bytes oldPixels{first->bgrPixels().begin(), first->bgrPixels().end()};
    auto replacement = image();
    replacement.setTo(cv::Scalar{9, 8, 7});
    const auto oldRequest = fixture.request;
    fixture.replace(encode(replacement));
    expectError(loadTemplateAsset(oldRequest), ErrorCode::InvalidConfig, "replacement must match its new encoded hash");
    const auto second = take(loadTemplateAsset(fixture.request), "load replacement PNG");
    check(shared.get() == first.get(), "Profiles may share the same immutable asset.");
    check(second.get() != first.get() && second->sha256() != first->sha256(), "New content produces a separate immutable asset.");
    samePixels(*second, replacement);
    std::filesystem::remove(fixture.file());
    check(std::equal(first->bgrPixels().begin(), first->bgrPixels().end(), oldPixels.begin(), oldPixels.end()),
        "Old asset bytes survive replacement and deletion without aliasing the file or decoder.");
    samePixels(*first, fixture.pixels);
    samePixels(*second, replacement);
}

void requestAndBudgetBounds() {
    Fixture fixture;
    auto request = fixture.request;
    request.expectedSha256[0] = request.expectedSha256[0] == '0' ? '1' : '0';
    expectError(loadTemplateAsset(request), ErrorCode::InvalidConfig, "wrong encoded SHA-256");
    for (const auto& hash : {std::string(64, 'A'), std::string(63, 'a'), std::string(65, 'a'), std::string(64, 'g')}) {
        request = fixture.request; request.expectedSha256 = hash;
        expectError(loadTemplateAsset(request), ErrorCode::InvalidConfig, "noncanonical hash");
    }
    request = fixture.request; ++request.expectedWidth;
    expectError(loadTemplateAsset(request), ErrorCode::InvalidConfig, "source ROI width mismatch");
    request = fixture.request; request.expectedHeight = 0;
    expectError(loadTemplateAsset(request), ErrorCode::InvalidConfig, "invalid source ROI height");
    request = fixture.request; request.rootDirectory.clear();
    expectError(loadTemplateAsset(request), ErrorCode::InvalidArgument, "empty asset root");
    request = fixture.request; request.rootDirectory = fixture.directory.path() / "missing";
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "missing asset root");
    request = fixture.request; request.relativePath = "missing.png";
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "missing asset file");

    AssetLimits limits;
    limits.maxEncodedBytes = fixture.encoded.size(); limits.maxPixels = 15; limits.maxDecodedBytes = 90;
    check(!errorIf(loadTemplateAsset(fixture.request, limits)), "Exact RGB encoded/pixel/combined-raster limits pass.");
    --limits.maxEncodedBytes;
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::ResourceExhausted, "encoded bytes one over budget");
    limits.maxEncodedBytes = fixture.encoded.size(); --limits.maxPixels;
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::ResourceExhausted, "pixels one over budget");
    limits.maxPixels = 15; --limits.maxDecodedBytes;
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::ResourceExhausted, "RGB native plus BGR bytes one over budget");
    limits.maxDecodedBytes = 0;
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::InvalidArgument, "zero raster budget");
    limits = AssetLimits{}; limits.maxPixels = 0;
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::InvalidArgument, "zero pixel budget");
    limits = AssetLimits{}; limits.maxEncodedBytes = 0;
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::InvalidArgument, "zero encoded budget");
    Fixture grey{1}; limits = AssetLimits{}; limits.maxDecodedBytes = 60;
    check(!errorIf(loadTemplateAsset(grey.request, limits)), "Grey native plus BGR raster exact byte budget passes.");
    --limits.maxDecodedBytes;
    expectError(loadTemplateAsset(grey.request, limits), ErrorCode::ResourceExhausted, "grey native plus BGR bytes one over budget");
}

void unqualifiedPngSemantics() {
    Fixture fixture;
    const auto original = fixture.encoded;
    // These are framing-policy cases; only the 8-bit RGB payload is decoded.
    for (const auto& [byte, value] : std::array<std::pair<std::size_t, std::uint8_t>, 6>{
             {{24, 16}, {25, 3}, {25, 4}, {25, 6}, {28, 1}, {24, 4}}}) {
        auto bytes = original; bytes[byte] = value; rechecksum(bytes, 8); fixture.replace(std::move(bytes));
        expectError(loadTemplateAsset(fixture.request), ErrorCode::Unsupported, "unqualified PNG bit depth/color/interlace");
    }
    cv::Mat sixteenBit; fixture.pixels.convertTo(sixteenBit, CV_16U, 257.0);
    fixture.replace(encode(sixteenBit));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::Unsupported, "actual 16-bit RGB PNG");
    fixture.replace(encode(image(5, 3, 4)));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::Unsupported, "actual RGBA PNG");
    for (const auto& [type, payload] : std::vector<std::pair<std::string, Bytes>>{
             {"gAMA", {0, 0, 177, 143}}, {"sRGB", {0}}, {"cHRM", Bytes(32)},
             {"iCCP", {'x', 0, 0, 1}}, {"tRNS", Bytes(6)}, {"PLTE", {0, 0, 0}},
             {"acTL", {0, 0, 0, 1, 0, 0, 0, 0}}, {"fcTL", Bytes(26)}, {"fdAT", Bytes(4)},
             {"eXIf", {'I', 'I', 42, 0}}, {"zTXt", {'x', 0, 0, 1}}, {"iTXt", {'x', 0, 0, 0, 0, 0}},
             {"vpAG", {0}}, {"ABCD", {0}}}) {
        fixture.replace(insertChunk(original, type, payload));
        expectError(loadTemplateAsset(fixture.request), ErrorCode::Unsupported, "unqualified PNG chunk");
    }
}

void safeMetadata() {
    Fixture fixture;
    auto bytes = insertChunk(fixture.encoded, "tEXt", {'A', 'u', 't', 'h', 'o', 'r', 0, 'K', 'K'});
    bytes = insertChunk(std::move(bytes), "pHYs", {0, 0, 11, 19, 0, 0, 11, 19, 1});
    bytes = insertChunk(std::move(bytes), "tIME", {7, 234, 12, 9, 12, 34, 56}, "IEND");
    fixture.replace(std::move(bytes));
    samePixels(*take(loadTemplateAsset(fixture.request), "safe nonpixel PNG metadata"), fixture.pixels);
    const auto allowed = fixture.encoded;
    fixture.replace(insertChunk(allowed, "tEXt", {0, 'x'}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "empty PNG text keyword");
    for (const auto& text : std::vector<Bytes>{{' ', 'K', 0}, {'K', ' ', 0}, {'K', ' ', ' ', 'V', 0},
             {'K', 127, 0}, {'K', 160, 0}, {'K', 10, 0}, {'K', 0, 'V', 0}}) {
        fixture.replace(insertChunk(allowed, "tEXt", text));
        expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "invalid PNG text keyword or embedded text null");
    }
    fixture.replace(insertChunk(allowed, "pHYs", Bytes(9)));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "duplicate physical density");
    fixture.replace(insertChunk(allowed, "tIME", {7, 234, 13, 9, 12, 34, 56}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "invalid or duplicate timestamp metadata");
}

void malformedPngBounds() {
    Fixture fixture;
    const auto original = fixture.encoded;
    const auto expectInvalid = [&](Bytes bytes, const char* message) {
        fixture.replace(std::move(bytes));
        expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, message);
    };
    auto bytes = original; bytes[0] = 0; expectInvalid(std::move(bytes), "invalid signature");
    expectInvalid(Bytes(original.begin(), original.begin() + 7), "short PNG signature");
    bytes = original; bytes.pop_back(); expectInvalid(std::move(bytes), "truncated IEND CRC");
    bytes = original; bytes.push_back(0); expectInvalid(std::move(bytes), "trailing PNG bytes");
    bytes = original; bytes[29] ^= 1U; expectInvalid(std::move(bytes), "IHDR CRC corruption");
    const auto idat = chunkOffset(original, "IDAT");
    bytes = original; bytes[idat + 8] ^= 1U; expectInvalid(std::move(bytes), "IDAT CRC corruption");
    bytes = original; bytes.back() ^= 1U; expectInvalid(std::move(bytes), "IEND CRC corruption");
    bytes = original; set32(bytes, idat, 0x7fffffffU); expectInvalid(std::move(bytes), "out-of-bounds chunk length");
    bytes = original; set32(bytes, idat, 0x80000000U); expectInvalid(std::move(bytes), "illegal signed chunk length");
    bytes = original; bytes[idat + 4] = '?'; expectInvalid(std::move(bytes), "nonletter chunk type");
    bytes = original; bytes[idat + 6] = 'a'; expectInvalid(std::move(bytes), "chunk reserved bit");
    bytes = original; bytes[26] = 1; rechecksum(bytes, 8); expectInvalid(std::move(bytes), "invalid PNG compression method");
    bytes = original; bytes[27] = 1; rechecksum(bytes, 8); expectInvalid(std::move(bytes), "invalid PNG filter method");
    bytes = original; set32(bytes, 16, 0); rechecksum(bytes, 8); expectInvalid(std::move(bytes), "zero PNG width");
    bytes = original; set32(bytes, 16, 0x80000000U); rechecksum(bytes, 8); expectInvalid(std::move(bytes), "out-of-range PNG width");
    const Bytes header(original.begin() + 16, original.begin() + 29);
    expectInvalid(insertChunk(original, "IHDR", header), "duplicate IHDR");
    bytes = original; bytes.resize(chunkOffset(original, "IEND")); expectInvalid(std::move(bytes), "missing IEND");
    bytes = original;
    const auto dataLength = read32(std::span{bytes}.subspan(idat, 4));
    bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(idat),
        bytes.begin() + static_cast<std::ptrdiff_t>(idat + dataLength + 12));
    expectInvalid(bytes, "missing IDAT");
    expectInvalid(insertChunk(bytes, "IDAT", {}, "IEND"), "only zero-size IDAT");
    bytes = insertChunk(original, "tEXt", {'K', 0, 'V'}, "IEND");
    expectInvalid(insertChunk(std::move(bytes), "IDAT", {}, "IEND"), "nonconsecutive IDAT sequence");
    bytes = original; bytes[idat + 8] ^= 0xffU; rechecksum(bytes, idat); fixture.replace(std::move(bytes));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::DecodeError, "CRC-valid but corrupt zlib payload");
}

void hugeHeaderBeforeDecode() {
    Fixture fixture;
    auto bytes = fixture.encoded;
    set32(bytes, 16, 1000000); set32(bytes, 20, 1000000); rechecksum(bytes, 8);
    fixture.request.expectedWidth = 1000000; fixture.request.expectedHeight = 1000000;
    fixture.replace(std::move(bytes));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::ResourceExhausted, "huge IHDR is rejected before OpenCV decode");
    bytes = fixture.encoded;
    set32(bytes, 16, 0x7fffffffU); set32(bytes, 20, 1); rechecksum(bytes, 8);
    fixture.request.expectedWidth = std::numeric_limits<std::int32_t>::max(); fixture.request.expectedHeight = 1;
    fixture.replace(std::move(bytes));
    AssetLimits limits;
    limits.maxPixels = std::numeric_limits<std::uint64_t>::max();
    limits.maxDecodedBytes = std::numeric_limits<std::uint64_t>::max();
    expectError(loadTemplateAsset(fixture.request, limits), ErrorCode::ResourceExhausted, "BGR stride overflow rejected before decode");
}

void boundedIdatInflation() {
    Fixture fixture;
    const auto original = fixture.encoded;
    const auto raw = unfilteredScanlines(fixture.pixels);
    const auto compressed = compressedScanlines(raw);
    fixture.replace(pngWithIdats(original, {compressed}));
    samePixels(*take(loadTemplateAsset(fixture.request), "exact scanline byte count"), fixture.pixels);

    check(compressed.size() > 8, "Split fixture contains a zlib header, deflate block and checksum.");
    const std::vector<Bytes> split{{}, Bytes(compressed.begin(), compressed.begin() + 1),
        Bytes(compressed.begin() + 1, compressed.begin() + 2), {},
        Bytes(compressed.begin() + 2, compressed.end() - 3),
        Bytes(compressed.end() - 3, compressed.end() - 1), Bytes(compressed.end() - 1, compressed.end()), {}};
    fixture.replace(pngWithIdats(original, split));
    samePixels(*take(loadTemplateAsset(fixture.request), "zlib header and checksum split across consecutive IDAT chunks"), fixture.pixels);

    auto tooLong = raw; tooLong.push_back(0);
    fixture.replace(pngWithIdats(original, {compressedScanlines(tooLong)}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "one excess inflated scanline byte");
    tooLong.resize(raw.size() + 1024U * 1024U, 0);
    fixture.replace(pngWithIdats(original, {compressedScanlines(tooLong)}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "small IHDR with highly compressed excess output");
    auto tooShort = raw; tooShort.pop_back();
    fixture.replace(pngWithIdats(original, {compressedScanlines(tooShort)}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "short declared scanline output");
    auto invalidFilter = raw; invalidFilter[0] = 5;
    fixture.replace(pngWithIdats(original, {compressedScanlines(invalidFilter)}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "invalid filter byte in a valid zlib stream");

    auto trailing = compressed; trailing.push_back(0);
    fixture.replace(pngWithIdats(original, {trailing}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "trailing compressed byte within one IDAT");
    fixture.replace(pngWithIdats(original, {compressed, {0}}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "trailing compressed byte in a later IDAT");
    trailing = compressed; trailing.insert(trailing.end(), compressed.begin(), compressed.end());
    fixture.replace(pngWithIdats(original, {trailing}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::InvalidConfig, "concatenated zlib streams are not one PNG image stream");
    auto truncated = compressed; truncated.pop_back();
    fixture.replace(pngWithIdats(original, {truncated}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::DecodeError, "missing zlib checksum byte");
    auto wrongChecksum = compressed; wrongChecksum.back() ^= 1U;
    fixture.replace(pngWithIdats(original, {wrongChecksum}));
    expectError(loadTemplateAsset(fixture.request), ErrorCode::DecodeError, "CRC-valid PNG with an invalid zlib checksum");

    // Cross the fixed 64 KiB inflater output block with one short compressed
    // input, so valid pending output is drained even when avail_in reaches zero.
    fixture.pixels = image(257, 257, 1);
    fixture.request.expectedWidth = 257; fixture.request.expectedHeight = 257;
    const auto largePng = encode(fixture.pixels);
    fixture.replace(pngWithIdats(largePng, {compressedScanlines(unfilteredScanlines(fixture.pixels))}));
    const auto large = take(loadTemplateAsset(fixture.request), "valid inflation across scratch buffer boundary");
    check(large->width() == 257 && large->height() == 257, "Retain dimensions across inflate output blocks.");
    const auto expectedLast = fixture.pixels.ptr<std::uint8_t>(256)[256];
    check(large->bgrPixels().back() == expectedLast, "Retain the final raster byte after multiple inflate output blocks.");
}

void nativeReadOnlyBoundary() {
    Fixture fixture;
    auto request = fixture.request;
    request.relativePath = "directory.png";
    std::filesystem::create_directory(fixture.directory.path() / request.relativePath);
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "directory is not an asset file");
    request = fixture.request; request.rootDirectory = fixture.file();
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "ordinary file is not an asset root");
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(loadTemplateAsset(fixture.request, {}, cancellation.get_token()), ErrorCode::Cancelled, "pre-cancel asset load");
    check(fileBytes(fixture.file()) == fixture.encoded, "Rejected and cancelled operations retain source bytes.");
#ifndef _WIN32
    TestDirectory external;
    writeBytes(external.path() / "outside.png", fixture.encoded);
    std::filesystem::create_symlink(external.path() / "outside.png", fixture.directory.path() / "escape.png");
    request = fixture.request; request.relativePath = "escape.png";
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "symlink file escape");
    std::filesystem::create_directory_symlink(external.path(), fixture.directory.path() / "linked");
    request.relativePath = "linked/outside.png";
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "symlink directory escape");
    request.rootDirectory = fixture.directory.path() / "linked"; request.relativePath = "outside.png";
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "symlink asset root");
    std::filesystem::create_directory(external.path() / "nested");
    writeBytes(external.path() / "nested" / "outside.png", fixture.encoded);
    request.rootDirectory /= "nested";
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "symlink root ancestor");
    request = fixture.request; request.relativePath = "pipe.png";
    check(::mkfifo((fixture.directory.path() / request.relativePath).c_str(), 0600) == 0, "Create FIFO fixture.");
    expectError(loadTemplateAsset(request), ErrorCode::IoError, "FIFO rejects without waiting for a writer");
    request = fixture.request;
    request.rootDirectory = std::filesystem::path{std::string{fixture.directory.path().native()} + std::string{"\0suffix", 7}};
    expectError(loadTemplateAsset(request), ErrorCode::InvalidArgument, "embedded root null");
#endif
}

} // namespace

int main() {
    TestRun tests;
    tests.group("portable UTF-8 PNG paths", portablePaths);
    tests.group("actual gray and RGB PNG raster fidelity", realRasterLoading);
    tests.group("immutable sharing and independent source lifetime", independentLifetime);
    tests.group("canonical request and exact resource budgets", requestAndBudgetBounds);
    tests.group("unqualified PNG pixel semantics", unqualifiedPngSemantics);
    tests.group("safe nonpixel metadata", safeMetadata);
    tests.group("PNG framing CRC ordering and decode errors", malformedPngBounds);
    tests.group("bounded huge IHDR preflight", hugeHeaderBeforeDecode);
    tests.group("bounded exact IDAT stream inflation", boundedIdatInflation);
    tests.group("native readonly path boundary and cancellation", nativeReadOnlyBoundary);
    return tests.finish();
}
