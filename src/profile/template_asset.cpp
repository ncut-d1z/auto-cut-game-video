#include "acgv/profile/template_asset.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace acgv::profile {
namespace {

Error failure(ErrorCode code, std::string message, const char* field = "image") {
    auto error = makeError(code, std::move(message));
    error.fieldPath = field;
    return error;
}
Error cancelled() { return failure(ErrorCode::Cancelled, "Template asset loading cancelled."); }

bool validUtf8(std::string_view text) {
    for (std::size_t index = 0; index < text.size();) {
        const auto first = static_cast<unsigned char>(text[index]);
        if (first < 0x80U) { ++index; continue; }
        const std::size_t count = first >= 0xc2U && first <= 0xdfU ? 2U
            : first >= 0xe0U && first <= 0xefU ? 3U
            : first >= 0xf0U && first <= 0xf4U ? 4U : 0U;
        if (count == 0 || count > text.size() - index) return false;
        for (std::size_t part = 1; part < count; ++part) {
            const auto next = static_cast<unsigned char>(text[index + part]);
            if (next < 0x80U || next > 0xbfU) return false;
        }
        const auto second = static_cast<unsigned char>(text[index + 1]);
        if ((first == 0xe0U && second < 0xa0U) || (first == 0xedU && second >= 0xa0U)
            || (first == 0xf0U && second < 0x90U) || (first == 0xf4U && second >= 0x90U)) return false;
        index += count;
    }
    return true;
}
std::vector<std::string> components(std::string_view path) {
    std::vector<std::string> result;
    std::size_t begin = 0;
    for (;;) {
        const auto next = path.find('/', begin);
        result.emplace_back(path.substr(begin, next == path.npos ? path.npos : next - begin));
        if (next == path.npos) return result;
        begin = next + 1;
    }
}
bool reservedWindowsComponent(std::string_view text) {
    const auto period = text.find('.');
    std::string stem{text.substr(0, period)};
    for (auto& character : stem) {
        if (character >= 'a' && character <= 'z') character = static_cast<char>(character - 'a' + 'A');
    }
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" || stem == "CONOUT$") return true;
    if ((stem.starts_with("COM") || stem.starts_with("LPT")) && stem.size() > 3) {
        const auto suffix = std::string_view{stem}.substr(3);
        if (suffix.size() == 1 && suffix[0] >= '0' && suffix[0] <= '9') return true;
        if (suffix == "\xc2\xb9" || suffix == "\xc2\xb2" || suffix == "\xc2\xb3") return true;
    }
    return false;
}

struct Snapshot {
    std::uint64_t size{}, device{}, identity{}, modifiedHigh{}, modifiedLow{}, changedHigh{}, changedLow{};
    bool operator==(const Snapshot&) const = default;
};

#ifdef _WIN32
class NativeHandle {
public:
    explicit NativeHandle(HANDLE value = INVALID_HANDLE_VALUE) : value_(value) {}
    ~NativeHandle() { if (value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    NativeHandle(const NativeHandle&) = delete;
    NativeHandle& operator=(const NativeHandle&) = delete;
    NativeHandle(NativeHandle&& other) noexcept : value_(std::exchange(other.value_, INVALID_HANDLE_VALUE)) {}
    NativeHandle& operator=(NativeHandle&& other) noexcept {
        if (this != &other) {
            if (value_ != INVALID_HANDLE_VALUE) CloseHandle(value_);
            value_ = std::exchange(other.value_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }
    [[nodiscard]] HANDLE get() const { return value_; }
    [[nodiscard]] bool valid() const { return value_ != INVALID_HANDLE_VALUE; }
private:
    HANDLE value_;
};
bool snapshot(HANDLE handle, bool directory, Snapshot& result) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info)
        || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0
        || ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory) return false;
    result = Snapshot{(static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow,
        info.dwVolumeSerialNumber,
        (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32U) | info.nFileIndexLow,
        info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime, 0, 0};
    return true;
}
std::optional<std::wstring> finalPath(HANDLE handle) {
    std::array<wchar_t, 32768> buffer{};
    const auto count = GetFinalPathNameByHandleW(handle, buffer.data(), static_cast<DWORD>(buffer.size()),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (count == 0 || count >= buffer.size()) return {};
    return std::wstring{buffer.data(), count};
}
NativeHandle openWindowsPath(const std::filesystem::path& path, bool directory) {
    return NativeHandle{CreateFileW(path.c_str(), directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_SEQUENTIAL_SCAN), nullptr)};
}
struct OpenedAsset {
    // Retaining directory handles without write/delete sharing also protects
    // Windows ancestor replacement/reparse changes while the asset is read.
    std::vector<NativeHandle> parents;
    NativeHandle file;
    Snapshot initial{};
};
Result<OpenedAsset> openAsset(const std::filesystem::path& root, const std::vector<std::string>& parts) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(root, error).lexically_normal();
    if (error) return failure(ErrorCode::IoError, "Cannot resolve the asset root directory.");
    absolute.make_preferred();
    auto native = absolute.native();
    if (native.starts_with(L"\\\\?\\")) native.erase(0, 4);
    if (native.size() < 3 || native[1] != L':' || native[2] != L'\\'
        || !((native[0] >= L'A' && native[0] <= L'Z') || (native[0] >= L'a' && native[0] <= L'z'))
        || native.find(L':', 2) != native.npos || native.size() >= 32764)
        return failure(ErrorCode::Unsupported, "Asset root must be an ordinary local drive path.");
    const wchar_t drive[]{native[0], L':', L'\\', L'\0'};
    const auto driveType = GetDriveTypeW(drive);
    if (driveType != DRIVE_FIXED && driveType != DRIVE_REMOVABLE && driveType != DRIVE_CDROM && driveType != DRIVE_RAMDISK)
        return failure(ErrorCode::Unsupported, "Asset root must be on a local disk.");
    absolute = std::filesystem::path{native};
    // Build the extended prefix explicitly: joining a drive-qualified path
    // would otherwise replace a prefix supplied as a filesystem component.
    auto current = std::filesystem::path{std::wstring{L"\\\\?\\"} + absolute.root_path().native()};
    OpenedAsset result;
    auto retainDirectory = [&](const std::filesystem::path& path) -> bool {
        auto opened = openWindowsPath(path, true);
        Snapshot ignored{};
        if (!opened.valid() || !snapshot(opened.get(), true, ignored)) return false;
        result.parents.push_back(std::move(opened));
        return true;
    };
    if (!retainDirectory(current)) return failure(ErrorCode::IoError, "Cannot open a non-reparse asset root ancestor.");
    for (const auto& component : absolute.relative_path()) {
        current /= component;
        if (!retainDirectory(current)) return failure(ErrorCode::IoError, "Asset root has an unavailable or reparse component.");
    }
    const auto rootFinal = finalPath(result.parents.back().get());
    if (!rootFinal) return failure(ErrorCode::IoError, "Cannot verify the native asset root path.");
    for (std::size_t index = 0; index < parts.size(); ++index) {
        const auto& text = parts[index];
        current /= std::filesystem::path{std::u8string{reinterpret_cast<const char8_t*>(text.data()), text.size()}};
        if (current.native().size() >= 32768) return failure(ErrorCode::Unsupported, "Asset path exceeds the native path limit.");
        if (index + 1 < parts.size()) {
            if (!retainDirectory(current)) return failure(ErrorCode::IoError, "Asset path has an unavailable or reparse directory.");
        } else result.file = openWindowsPath(current, false);
    }
    if (!result.file.valid() || !snapshot(result.file.get(), false, result.initial))
        return failure(ErrorCode::IoError, "Template asset must be an accessible ordinary file without reparse points.");
    const auto actual = finalPath(result.file.get());
    auto prefix = *rootFinal;
    if (!prefix.ends_with(L'\\')) prefix.push_back(L'\\');
    if (!actual || actual->size() <= prefix.size()
        || CompareStringOrdinal(actual->data(), static_cast<int>(prefix.size()), prefix.data(),
                                static_cast<int>(prefix.size()), TRUE) != CSTR_EQUAL)
        return failure(ErrorCode::Conflict, "Template asset resolved outside the native root directory.");
    return result;
}
bool unchanged(const OpenedAsset& asset) {
    Snapshot current{};
    return snapshot(asset.file.get(), false, current) && current == asset.initial;
}
Result<std::size_t> readSome(const OpenedAsset& asset, std::span<std::uint8_t> bytes) {
    DWORD count{};
    if (!ReadFile(asset.file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr))
        return failure(ErrorCode::IoError, "Cannot read template asset bytes.");
    return static_cast<std::size_t>(count);
}
#else
class NativeHandle {
public:
    explicit NativeHandle(int value = -1) : value_(value) {}
    ~NativeHandle() { if (value_ >= 0) ::close(value_); }
    NativeHandle(const NativeHandle&) = delete;
    NativeHandle& operator=(const NativeHandle&) = delete;
    NativeHandle(NativeHandle&& other) noexcept : value_(std::exchange(other.value_, -1)) {}
    NativeHandle& operator=(NativeHandle&& other) noexcept {
        if (this != &other) {
            if (value_ >= 0) ::close(value_);
            value_ = std::exchange(other.value_, -1);
        }
        return *this;
    }
    [[nodiscard]] int get() const { return value_; }
    [[nodiscard]] bool valid() const { return value_ >= 0; }
private:
    int value_;
};
bool snapshotStat(const struct stat& info, bool directory, Snapshot& result) {
    if ((directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode)) || info.st_size < 0) return false;
#if defined(__APPLE__)
    const auto modified = info.st_mtimespec;
    const auto changed = info.st_ctimespec;
#else
    const auto modified = info.st_mtim;
    const auto changed = info.st_ctim;
#endif
    result = Snapshot{static_cast<std::uint64_t>(info.st_size), static_cast<std::uint64_t>(info.st_dev),
        static_cast<std::uint64_t>(info.st_ino), static_cast<std::uint64_t>(modified.tv_sec),
        static_cast<std::uint64_t>(modified.tv_nsec), static_cast<std::uint64_t>(changed.tv_sec),
        static_cast<std::uint64_t>(changed.tv_nsec)};
    return true;
}
bool snapshot(int descriptor, bool directory, Snapshot& result) {
    struct stat info{};
    return fstat(descriptor, &info) == 0 && snapshotStat(info, directory, result);
}
Result<NativeHandle> openDirectoryRoot(const std::filesystem::path& root) {
    std::error_code error;
    const auto absolute = std::filesystem::absolute(root, error).lexically_normal();
    if (error || absolute.empty() || !absolute.is_absolute())
        return failure(ErrorCode::IoError, "Cannot resolve the asset root directory.");
    NativeHandle current{::open("/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (!current.valid()) return failure(ErrorCode::IoError, "Cannot open the native root directory.");
    for (const auto& component : absolute.relative_path()) {
        if (component.empty()) continue;
        NativeHandle next{openat(current.get(), component.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        if (!next.valid()) return failure(ErrorCode::IoError, "Asset root has an unavailable or symlink component.");
        current = std::move(next);
    }
    return current;
}
struct OpenedAsset {
    NativeHandle root;
    NativeHandle file;
    std::filesystem::path rootPath;
    std::vector<std::string> parts;
    Snapshot rootIdentity{}, initial{};
};
Result<NativeHandle> openRelative(int root, const std::vector<std::string>& parts) {
    NativeHandle parent;
    int parentDescriptor = root;
    for (std::size_t index = 0; index + 1 < parts.size(); ++index) {
        NativeHandle next{openat(parentDescriptor, parts[index].c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        if (!next.valid()) return failure(ErrorCode::IoError, "Asset path has an unavailable or symlink directory.");
        parent = std::move(next);
        parentDescriptor = parent.get();
    }
    NativeHandle file{openat(parentDescriptor, parts.back().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    Snapshot ignored{};
    if (!file.valid() || !snapshot(file.get(), false, ignored))
        return failure(ErrorCode::IoError, "Template asset must be an accessible ordinary non-symlink file.");
    return file;
}
Result<OpenedAsset> openAsset(const std::filesystem::path& root, const std::vector<std::string>& parts) {
    auto openedRoot = openDirectoryRoot(root);
    if (const auto* error = errorIf(openedRoot)) return *error;
    OpenedAsset result;
    result.root = std::get<NativeHandle>(std::move(openedRoot));
    result.rootPath = root; result.parts = parts;
    if (!snapshot(result.root.get(), true, result.rootIdentity)) return failure(ErrorCode::IoError, "Cannot inspect the native asset root.");
    auto openedFile = openRelative(result.root.get(), parts);
    if (const auto* error = errorIf(openedFile)) return *error;
    result.file = std::get<NativeHandle>(std::move(openedFile));
    if (!snapshot(result.file.get(), false, result.initial)) return failure(ErrorCode::IoError, "Cannot inspect the native asset file.");
    return result;
}
bool unchanged(const OpenedAsset& asset) {
    Snapshot handle{};
    if (!snapshot(asset.file.get(), false, handle) || handle != asset.initial) return false;
    auto root = openDirectoryRoot(asset.rootPath);
    if (errorIf(root)) return false;
    Snapshot rootNow{};
    if (!snapshot(std::get<NativeHandle>(root).get(), true, rootNow)
        || rootNow.device != asset.rootIdentity.device || rootNow.identity != asset.rootIdentity.identity) return false;
    auto path = openRelative(asset.root.get(), asset.parts);
    if (errorIf(path)) return false;
    Snapshot pathNow{};
    return snapshot(std::get<NativeHandle>(path).get(), false, pathNow) && pathNow == asset.initial;
}
Result<std::size_t> readSome(const OpenedAsset& asset, std::span<std::uint8_t> bytes) {
    for (;;) {
        const auto count = ::read(asset.file.get(), bytes.data(), bytes.size());
        if (count >= 0) return static_cast<std::size_t>(count);
        if (errno != EINTR) return failure(ErrorCode::IoError, "Cannot read template asset bytes.");
    }
}
#endif

struct EncodedAsset {
    std::vector<std::uint8_t> bytes;
    std::string sha256;
};
Result<EncodedAsset> readEncoded(const TemplateAssetRequest& request, const AssetLimits& limits, std::stop_token stop) {
    auto opened = openAsset(request.rootDirectory, components(request.relativePath));
    if (const auto* error = errorIf(opened)) return *error;
    auto asset = std::get<OpenedAsset>(std::move(opened));
    if (asset.initial.size > limits.maxEncodedBytes)
        return failure(ErrorCode::ResourceExhausted, "Encoded asset exceeds the configured byte budget.", "limits.maxEncodedBytes");
    if (asset.initial.size > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())
        || asset.initial.size > std::numeric_limits<std::size_t>::max())
        return failure(ErrorCode::Unsupported, "Encoded asset exceeds the supported OpenCV input-buffer range.");
    if (stop.stop_requested()) return cancelled();
    EncodedAsset result;
    result.bytes.resize(static_cast<std::size_t>(asset.initial.size));
    const auto releaseHash = [](AVSHA* pointer) { av_free(pointer); };
    std::unique_ptr<AVSHA, decltype(releaseHash)> hash{av_sha_alloc(), releaseHash};
    if (!hash) return failure(ErrorCode::ResourceExhausted, "Cannot allocate the asset hash context.");
    if (av_sha_init(hash.get(), 256) != 0) return failure(ErrorCode::InternalError, "Cannot initialize the asset hash context.");
    std::size_t offset{};
    while (offset < result.bytes.size()) {
        if (stop.stop_requested()) return cancelled();
        if (!unchanged(asset)) return failure(ErrorCode::Conflict, "Asset identity, size, path or native timestamps changed while reading.");
        const auto wanted = std::min<std::size_t>(65536, result.bytes.size() - offset);
        auto read = readSome(asset, std::span{result.bytes}.subspan(offset, wanted));
        if (const auto* error = errorIf(read)) return *error;
        const auto count = std::get<std::size_t>(read);
        if (count == 0) return failure(ErrorCode::IoError, "Template asset ended before its snapshotted size.");
        av_sha_update(hash.get(), result.bytes.data() + offset, count);
        offset += count;
    }
    if (stop.stop_requested()) return cancelled();
    if (!unchanged(asset)) return failure(ErrorCode::Conflict, "Asset changed before its immutable snapshot was completed.");
    std::array<std::uint8_t, 32> digest{};
    av_sha_final(hash.get(), digest.data());
    constexpr char digits[] = "0123456789abcdef";
    result.sha256.reserve(64);
    for (const auto byte : digest) {
        result.sha256.push_back(digits[byte >> 4U]);
        result.sha256.push_back(digits[byte & 15U]);
    }
    return result;
}

std::uint32_t bigEndian(std::span<const std::uint8_t> bytes) {
    return (static_cast<std::uint32_t>(bytes[0]) << 24U) | (static_cast<std::uint32_t>(bytes[1]) << 16U)
        | (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
}
constexpr auto crcTable() {
    std::array<std::uint32_t, 256> table{};
    for (std::size_t index = 0; index < table.size(); ++index) {
        auto value = static_cast<std::uint32_t>(index);
        for (int bit = 0; bit < 8; ++bit) value = (value & 1U) != 0 ? (value >> 1U) ^ 0xedb88320U : value >> 1U;
        table[index] = value;
    }
    return table;
}
std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
    static constexpr auto table = crcTable();
    std::uint32_t value = 0xffffffffU;
    for (const auto byte : bytes) value = table[(value ^ byte) & 255U] ^ (value >> 8U);
    return value ^ 0xffffffffU;
}
struct PngRaster {
    std::int32_t width{}, height{}, nativeChannels{};
    std::uint64_t pixels{};
};
Result<PngRaster> inspectPng(std::span<const std::uint8_t> bytes, const TemplateAssetRequest& request,
                            const AssetLimits& limits, std::stop_token stop) {
    constexpr std::array<std::uint8_t, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
    if (bytes.size() < signature.size() || !std::equal(signature.begin(), signature.end(), bytes.begin()))
        return failure(ErrorCode::InvalidConfig, "Template asset is not a PNG stream.");
    PngRaster raster;
    bool header = false, data = false, dataEnded = false, end = false, physical = false, time = false;
    std::uint64_t dataBytes{};
    std::size_t offset = 8;
    while (offset < bytes.size()) {
        if (stop.stop_requested()) return cancelled();
        if (bytes.size() - offset < 12) return failure(ErrorCode::InvalidConfig, "Truncated PNG chunk framing.");
        const auto length = bigEndian(bytes.subspan(offset, 4));
        if (length > 0x7fffffffU || static_cast<std::size_t>(length) > bytes.size() - offset - 12)
            return failure(ErrorCode::InvalidConfig, "PNG chunk length exceeds its encoded bounds.");
        const auto typeBytes = bytes.subspan(offset + 4, 4);
        for (const auto character : typeBytes) {
            if (!((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')))
                return failure(ErrorCode::InvalidConfig, "PNG chunk type contains invalid bytes.");
        }
        if ((typeBytes[2] & 0x20U) != 0) return failure(ErrorCode::InvalidConfig, "PNG chunk reserved bit is invalid.");
        const auto payload = bytes.subspan(offset + 8, length);
        if (crc32(bytes.subspan(offset + 4, static_cast<std::size_t>(length) + 4))
            != bigEndian(bytes.subspan(offset + 8 + length, 4)))
            return failure(ErrorCode::InvalidConfig, "PNG chunk CRC does not match the encoded bytes.");
        const std::string_view type{reinterpret_cast<const char*>(typeBytes.data()), 4};
        if (type == "IHDR") {
            if (header || offset != 8 || length != 13) return failure(ErrorCode::InvalidConfig, "PNG requires exactly one leading IHDR.");
            header = true;
            const auto width = bigEndian(payload.first(4));
            const auto height = bigEndian(payload.subspan(4, 4));
            if (width == 0 || height == 0 || width > 0x7fffffffU || height > 0x7fffffffU)
                return failure(ErrorCode::InvalidConfig, "PNG dimensions must be positive signed 32-bit values.");
            raster.width = static_cast<std::int32_t>(width); raster.height = static_cast<std::int32_t>(height);
            if (raster.width != request.expectedWidth || raster.height != request.expectedHeight)
                return failure(ErrorCode::InvalidConfig, "PNG dimensions do not equal the template source ROI.", "sourceRoiPx");
            if (payload[8] != 8 || (payload[9] != 0 && payload[9] != 2))
                return failure(ErrorCode::Unsupported, "Only 8-bit grayscale and truecolor PNG assets are currently supported.");
            if (payload[10] != 0 || payload[11] != 0)
                return failure(ErrorCode::InvalidConfig, "PNG compression or filter method is invalid.");
            if (payload[12] != 0)
                return failure(ErrorCode::Unsupported, "Interlaced PNG assets are not qualified by this loader.");
            raster.nativeChannels = payload[9] == 0 ? 1 : 3;
            raster.pixels = static_cast<std::uint64_t>(width) * height;
            if (raster.pixels > limits.maxPixels)
                return failure(ErrorCode::ResourceExhausted, "PNG raster exceeds the configured pixel budget.", "limits.maxPixels");
            const auto bytesPerPixel = static_cast<std::uint64_t>(raster.nativeChannels + 3);
            if (raster.pixels > limits.maxDecodedBytes / bytesPerPixel
                || raster.pixels > std::numeric_limits<std::size_t>::max() / 3U
                || width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max() / 3))
                return failure(ErrorCode::ResourceExhausted, "Decoded PNG plus retained BGR raster exceeds its byte/stride budget.", "limits.maxDecodedBytes");
        } else {
            if (!header) return failure(ErrorCode::InvalidConfig, "PNG IHDR must precede all other chunks.");
            if (type == "IDAT") {
                if (dataEnded) return failure(ErrorCode::InvalidConfig, "PNG IDAT chunks must be consecutive.");
                data = true; dataBytes += length;
            } else if (type == "IEND") {
                if (!data || dataBytes == 0 || length != 0 || offset + 12 != bytes.size())
                    return failure(ErrorCode::InvalidConfig, "PNG IEND is missing, invalid or followed by trailing data.");
                end = true;
            } else {
                if (data) dataEnded = true;
                if (type == "tEXt") {
                    const auto separator = std::find(payload.begin(), payload.end(), std::uint8_t{0});
                    const auto keywordLength = static_cast<std::size_t>(separator - payload.begin());
                    if (keywordLength == 0 || keywordLength > 79 || separator == payload.end()
                        || std::find(separator + 1, payload.end(), std::uint8_t{0}) != payload.end())
                        return failure(ErrorCode::InvalidConfig, "PNG text metadata framing is invalid.");
                    bool space = true;
                    for (auto next = payload.begin(); next != separator; ++next) {
                        if (*next < 32 || (*next > 126 && *next < 161) || (*next == 32 && space))
                            return failure(ErrorCode::InvalidConfig, "PNG text keyword is not valid printable Latin-1.");
                        space = *next == 32;
                    }
                    if (space) return failure(ErrorCode::InvalidConfig, "PNG text keyword has trailing whitespace.");
                } else if (type == "pHYs") {
                    if (data || physical || length != 9 || payload[8] > 1)
                        return failure(ErrorCode::InvalidConfig, "PNG physical-density metadata framing is invalid.");
                    physical = true;
                } else if (type == "tIME") {
                    if (time || length != 7 || payload[2] < 1 || payload[2] > 12 || payload[3] < 1
                        || payload[3] > 31 || payload[4] > 23 || payload[5] > 59 || payload[6] > 60)
                        return failure(ErrorCode::InvalidConfig, "PNG time metadata framing is invalid.");
                    time = true;
                } else return failure(ErrorCode::Unsupported,
                    "PNG chunk is not qualified for immutable template loading: " + std::string{type});
            }
        }
        offset += static_cast<std::size_t>(length) + 12;
    }
    if (!header || !data || !end) return failure(ErrorCode::InvalidConfig, "PNG stream is incomplete.");
    return raster;
}

Status validateInflatedPng(std::span<const std::uint8_t> bytes, const PngRaster& raster, std::stop_token stop) {
    // The chunk walk above proves bounds, ordering and CRC. Independently bound
    // the single concatenated IDAT zlib stream before libpng can consume any
    // excess decompressed output after the declared final image row.
    z_stream stream{};
    const auto initialized = inflateInit(&stream);
    if (initialized == Z_MEM_ERROR) return failure(ErrorCode::ResourceExhausted, "Cannot allocate bounded PNG inflate state.");
    if (initialized != Z_OK) return failure(ErrorCode::InternalError, "Cannot initialize PNG inflate validation.");
    struct EndInflate {
        z_stream& stream;
        ~EndInflate() { inflateEnd(&stream); }
    } cleanup{stream};
    std::array<std::uint8_t, 65536> output{};
    const auto rowBytes = static_cast<std::uint64_t>(raster.width)
        * static_cast<std::uint64_t>(raster.nativeChannels) + 1U;
    const auto expected = rowBytes * static_cast<std::uint64_t>(raster.height);
    std::uint64_t producedTotal{}, nextFilterOffset{};
    bool ended = false;
    for (std::size_t offset = 8; offset < bytes.size();) {
        if (stop.stop_requested()) return cancelled();
        const auto length = bigEndian(bytes.subspan(offset, 4));
        const std::string_view type{reinterpret_cast<const char*>(bytes.data() + offset + 4), 4};
        if (type == "IDAT") {
            const auto payload = bytes.subspan(offset + 8, length);
            for (std::size_t position = 0; position < payload.size();) {
                if (ended) return failure(ErrorCode::InvalidConfig, "PNG contains trailing compressed bytes after its zlib stream.");
                const auto inputSize = std::min<std::size_t>(65536, payload.size() - position);
                stream.next_in = const_cast<Bytef*>(payload.data() + position);
                stream.avail_in = static_cast<uInt>(inputSize);
                do {
                    if (stop.stop_requested()) return cancelled();
                    const auto remaining = expected - producedTotal;
                    // Permit one sentinel byte beyond the admitted scanlines,
                    // so over-expansion fails without consuming the full bomb.
                    const auto wanted = remaining < output.size()
                        ? static_cast<std::size_t>(remaining) + 1U : output.size();
                    stream.next_out = output.data();
                    stream.avail_out = static_cast<uInt>(wanted);
                    const auto inputBefore = stream.avail_in;
                    const auto result = inflate(&stream, Z_NO_FLUSH);
                    const auto produced = wanted - stream.avail_out;
                    if (produced > remaining)
                        return failure(ErrorCode::InvalidConfig, "PNG zlib output exceeds its declared scanline length.");
                    const auto newTotal = producedTotal + produced;
                    while (nextFilterOffset < newTotal) {
                        if (output[static_cast<std::size_t>(nextFilterOffset - producedTotal)] > 4)
                            return failure(ErrorCode::InvalidConfig, "PNG scanline uses an invalid filter byte.");
                        nextFilterOffset += rowBytes;
                    }
                    producedTotal = newTotal;
                    if (result == Z_STREAM_END) {
                        ended = true;
                        if (stream.avail_in != 0 || position + inputSize != payload.size())
                            return failure(ErrorCode::InvalidConfig, "PNG contains trailing compressed bytes after its zlib stream.");
                        if (producedTotal != expected)
                            return failure(ErrorCode::InvalidConfig, "PNG zlib output is shorter than its declared scanline length.");
                        break;
                    }
                    if (result == Z_MEM_ERROR)
                        return failure(ErrorCode::ResourceExhausted, "Cannot allocate PNG inflate workspace.");
                    if (result != Z_OK && result != Z_BUF_ERROR)
                        return failure(ErrorCode::DecodeError, "PNG zlib stream failed bounded decompression validation.");
                    if (produced == 0 && stream.avail_in == inputBefore) {
                        if (stream.avail_in == 0) break; // Await the next bounded input block.
                        return failure(ErrorCode::DecodeError, "PNG zlib stream made no decoding progress.");
                    }
                } while (stream.avail_in != 0 || stream.avail_out == 0);
                position += inputSize;
            }
        }
        offset += static_cast<std::size_t>(length) + 12;
    }
    if (!ended) return failure(ErrorCode::DecodeError, "PNG zlib stream is truncated or missing its checksum.");
    return success();
}

} // namespace

TemplateAsset::TemplateAsset(std::int32_t width, std::int32_t height, std::uint64_t encodedBytes,
    std::string sha256, std::string relativePath, std::vector<std::uint8_t> pixels)
    : width_(width), height_(height), stride_(width * 3), encodedBytes_(encodedBytes),
      sha256_(std::move(sha256)), relativePath_(std::move(relativePath)), pixels_(std::move(pixels)) {}

Status validateTemplateAssetPath(std::string_view path, std::uint32_t maxComponents) {
    if (maxComponents == 0) return failure(ErrorCode::InvalidArgument, "Asset path component limit must be positive.", "limits.maxPathComponents");
    if (path.empty() || !validUtf8(path)) return failure(ErrorCode::InvalidConfig, "Asset path must be nonempty valid UTF-8.");
    if (path.size() > 32767) return failure(ErrorCode::ResourceExhausted, "Asset path exceeds the portable UTF-8 byte limit.");
    for (const auto character : path) {
        const auto value = static_cast<unsigned char>(character);
        if (value < 0x20U || value == 0x7fU || character == '\\' || character == ':'
            || character == '"' || character == '<' || character == '>' || character == '|' || character == '?' || character == '*')
            return failure(ErrorCode::InvalidConfig, "Asset path contains a nonportable, control, device or stream character.");
    }
    const auto parts = components(path);
    if (parts.size() > maxComponents) return failure(ErrorCode::ResourceExhausted, "Asset path exceeds its component budget.", "limits.maxPathComponents");
    for (const auto& part : parts) {
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' '
            || reservedWindowsComponent(part))
            return failure(ErrorCode::InvalidConfig, "Asset path must use ordinary relative non-device components.");
    }
    if (!path.ends_with(".png")) return failure(ErrorCode::InvalidConfig, "Template asset path must end in lowercase .png.");
    return success();
}

Result<std::shared_ptr<const TemplateAsset>> loadTemplateAsset(
    const TemplateAssetRequest& request, AssetLimits limits, std::stop_token stop) {
    try {
        if (stop.stop_requested()) return cancelled();
        const auto pathValid = validateTemplateAssetPath(request.relativePath, limits.maxPathComponents);
        if (const auto* error = errorIf(pathValid)) return *error;
        if (request.rootDirectory.empty() || request.rootDirectory.native().find(std::filesystem::path::value_type{})
            != std::filesystem::path::string_type::npos)
            return failure(ErrorCode::InvalidArgument, "Asset root directory is empty or contains an embedded null.", "rootDirectory");
        if (request.expectedSha256.size() != 64 || !std::all_of(request.expectedSha256.begin(), request.expectedSha256.end(),
            [](char value) { return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f'); }))
            return failure(ErrorCode::InvalidConfig, "Asset hash must be exactly 64 lowercase hexadecimal SHA-256 characters.", "assetHash");
        if (request.expectedWidth <= 0 || request.expectedHeight <= 0)
            return failure(ErrorCode::InvalidConfig, "Template source ROI dimensions must be positive.", "sourceRoiPx");
        if (limits.maxEncodedBytes == 0 || limits.maxPixels == 0 || limits.maxDecodedBytes == 0)
            return failure(ErrorCode::InvalidArgument, "Asset encoded, pixel and raster budgets must be positive.", "limits");
        auto read = readEncoded(request, limits, stop);
        if (const auto* error = errorIf(read)) return *error;
        auto encoded = std::get<EncodedAsset>(std::move(read));
        if (encoded.sha256 != request.expectedSha256)
            return failure(ErrorCode::InvalidConfig, "Encoded template asset SHA-256 does not match the profile.", "assetHash");
        auto inspected = inspectPng(encoded.bytes, request, limits, stop);
        if (const auto* error = errorIf(inspected)) return *error;
        const auto raster = std::get<PngRaster>(inspected);
        const auto inflated = validateInflatedPng(encoded.bytes, raster, stop);
        if (const auto* error = errorIf(inflated)) return *error;
        if (stop.stop_requested()) return cancelled();
        const cv::Mat decoded = cv::imdecode(encoded.bytes, cv::IMREAD_UNCHANGED);
        if (decoded.empty()) return failure(ErrorCode::DecodeError, "OpenCV could not decode the preflighted PNG pixels.");
        if (decoded.cols != raster.width || decoded.rows != raster.height
            || decoded.depth() != CV_8U || decoded.channels() != raster.nativeChannels)
            return failure(ErrorCode::InvalidConfig, "Decoded PNG dimensions/type disagree with its validated header.");
        if (decoded.step[0] < static_cast<std::size_t>(raster.width) * static_cast<std::size_t>(raster.nativeChannels))
            return failure(ErrorCode::InternalError, "OpenCV returned a PNG row stride smaller than its raster.");
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(raster.pixels * 3U));
        const auto rowBytes = static_cast<std::size_t>(raster.width) * 3U;
        for (std::int32_t row = 0; row < raster.height; ++row) {
            if (stop.stop_requested()) return cancelled();
            const auto* source = decoded.ptr<std::uint8_t>(row);
            auto* target = pixels.data() + static_cast<std::size_t>(row) * rowBytes;
            if (raster.nativeChannels == 3) std::copy_n(source, rowBytes, target);
            else {
                for (std::int32_t column = 0; column < raster.width; ++column) {
                    const auto value = source[column];
                    const auto offset = static_cast<std::size_t>(column) * 3U;
                    target[offset] = value; target[offset + 1] = value; target[offset + 2] = value;
                }
            }
        }
        return std::shared_ptr<const TemplateAsset>{new const TemplateAsset{raster.width, raster.height,
            static_cast<std::uint64_t>(encoded.bytes.size()), std::move(encoded.sha256), request.relativePath, std::move(pixels)}};
    } catch (const cv::Exception& error) {
        return failure(ErrorCode::DecodeError, std::string{"OpenCV PNG decoding failed: "} + error.what());
    } catch (const std::bad_alloc&) {
        return failure(ErrorCode::ResourceExhausted, "Template asset allocation failed.");
    } catch (const std::filesystem::filesystem_error& error) {
        return failure(ErrorCode::IoError, std::string{"Template asset filesystem operation failed: "} + error.what());
    }
}

} // namespace acgv::profile
