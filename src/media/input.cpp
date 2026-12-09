#include "ffmpeg_internal.hpp"
#include "container_bounds.hpp"

#include "acgv/core/cancellation.hpp"
#include "acgv/core/resource.hpp"
#include "acgv/media/source_fingerprint.hpp"

extern "C" {
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <limits>
#include <new>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace acgv::media::detail {
namespace {

struct FileCloser {
    void operator()(std::FILE* file) const noexcept {
        if (file != nullptr) {
            std::fclose(file);
        }
    }
};
using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

struct AvioCloser {
    void operator()(AVIOContext* context) const noexcept {
        if (context != nullptr) {
            // FFmpeg may replace the original buffer during probing.
            av_freep(&context->buffer);
            avio_context_free(&context);
        }
    }
};
struct FormatCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
};

struct FileSnapshot {
    std::uint64_t size{};
    std::uint64_t device{};
    std::uint64_t identity{};
    std::uint64_t modifiedHigh{};
    std::uint64_t modifiedLow{};
    bool operator==(const FileSnapshot&) const = default;
};

#ifdef _WIN32
bool localDiskPath(std::wstring_view path) noexcept {
    if (path.starts_with(L"\\\\?\\")) {
        path.remove_prefix(4);
    }
    if (path.size() < 3 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')
        || !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))
        || path.find(L':', 2) != std::wstring_view::npos) {
        return false; // UNC, device namespaces, named pipes, and alternate data streams.
    }
    const wchar_t root[]{path[0], L':', L'\\', L'\0'};
    const auto type = GetDriveTypeW(root);
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK;
}

bool snapshotHandle(HANDLE handle, FileSnapshot& result) noexcept {
    BY_HANDLE_FILE_INFORMATION info{};
    if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK
        || !GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    result = FileSnapshot{
        (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow,
        info.dwVolumeSerialNumber,
        (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32U) | info.nFileIndexLow,
        info.ftLastWriteTime.dwHighDateTime,
        info.ftLastWriteTime.dwLowDateTime};
    return true;
}

bool snapshotFile(std::FILE* file, FileSnapshot& result) noexcept {
    return snapshotHandle(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file))), result);
}

bool snapshotPath(const std::filesystem::path& path, FileSnapshot& result) noexcept {
    const auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    const bool success = snapshotHandle(handle, result);
    CloseHandle(handle);
    return success;
}

FilePtr openReadOnly(const std::filesystem::path& path) noexcept {
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    // A junction can resolve a drive-qualified path to a network share. Inspect
    // the opened handle before exposing any bytes to FFmpeg.
    std::array<wchar_t, 32768> finalPath{};
    const auto length = GetFinalPathNameByHandleW(handle, finalPath.data(),
        static_cast<DWORD>(finalPath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length == 0 || length >= finalPath.size() || !localDiskPath(std::wstring_view{finalPath.data(), length})) {
        CloseHandle(handle);
        return {};
    }
    const int descriptor = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (descriptor < 0) {
        CloseHandle(handle);
        return {};
    }
    auto* file = _fdopen(descriptor, "rb");
    if (file == nullptr) {
        _close(descriptor);
    }
    return FilePtr{file};
}

int seekFile(std::FILE* file, std::int64_t offset, int origin) noexcept {
    return _fseeki64(file, offset, origin);
}
std::int64_t tellFile(std::FILE* file) noexcept { return _ftelli64(file); }
#else
bool snapshotStat(const struct stat& info, FileSnapshot& result) noexcept {
    if (!S_ISREG(info.st_mode) || info.st_size < 0) {
        return false;
    }
#if defined(__APPLE__)
    const auto modified = info.st_mtimespec;
#else
    const auto modified = info.st_mtim;
#endif
    result = FileSnapshot{static_cast<std::uint64_t>(info.st_size),
        static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino),
        static_cast<std::uint64_t>(modified.tv_sec), static_cast<std::uint64_t>(modified.tv_nsec)};
    return true;
}

bool snapshotFile(std::FILE* file, FileSnapshot& result) noexcept {
    struct stat info{};
    return fstat(fileno(file), &info) == 0 && snapshotStat(info, result);
}
bool snapshotPath(const std::filesystem::path& path, FileSnapshot& result) noexcept {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && snapshotStat(info, result);
}

FilePtr openReadOnly(const std::filesystem::path& path) noexcept {
    // O_NONBLOCK prevents a path replaced by a FIFO from blocking before fstat.
    const int descriptor = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (descriptor < 0) {
        return {};
    }
    auto* file = fdopen(descriptor, "rb");
    if (file == nullptr) {
        close(descriptor);
    }
    return FilePtr{file};
}

int seekFile(std::FILE* file, std::int64_t offset, int origin) noexcept {
    static_assert(sizeof(off_t) >= sizeof(std::int64_t), "Large-file support is required.");
    return fseeko(file, static_cast<off_t>(offset), origin);
}
std::int64_t tellFile(std::FILE* file) noexcept { return static_cast<std::int64_t>(ftello(file)); }
#endif


Result<FileSnapshot> savedSnapshot(const MediaInfo& expected) {
    if (expected.sourcePath.empty() || !expected.sourcePath.is_absolute()
        || expected.sourcePath.native().find(std::filesystem::path::value_type{})
            != std::filesystem::path::string_type::npos
        || !expected.fileIdentity || !expected.lastModified) {
        return makeError(ErrorCode::InvalidArgument, "A complete native source snapshot is required.");
    }
    FileSnapshot saved{expected.fileSize, expected.fileIdentity->volumeOrDevice,
        expected.fileIdentity->fileIndexOrInode, 0, 0};
#ifdef _WIN32
    const auto* modified = std::get_if<WindowsFileModificationTime>(&*expected.lastModified);
    if (expected.fileIdentity->kind != FileIdentityKind::WindowsVolumeFileIndex || modified == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "The source snapshot does not match the native Windows identity format.");
    }
    saved.modifiedHigh = modified->ticks100nsSince1601 >> 32U;
    saved.modifiedLow = modified->ticks100nsSince1601 & 0xffffffffULL;
#else
    const auto* modified = std::get_if<UnixFileModificationTime>(&*expected.lastModified);
    if (expected.fileIdentity->kind != FileIdentityKind::PosixDeviceInode || modified == nullptr
        || modified->nanoseconds >= 1'000'000'000U) {
        return makeError(ErrorCode::InvalidArgument, "The source snapshot does not match the native POSIX identity format.");
    }
    saved.modifiedHigh = static_cast<std::uint64_t>(modified->secondsSince1970);
    saved.modifiedLow = modified->nanoseconds;
#endif
    return saved;
}

bool localSnapshotPath(const std::filesystem::path& path) noexcept {
#ifdef _WIN32
    return localDiskPath(path.native());
#else
    static_cast<void>(path);
    return true;
#endif
}

} // namespace

Status verifySourceSnapshot(const MediaInfo& expected) {
    auto restored = savedSnapshot(expected);
    if (const auto* error = errorIf(restored)) return *error;
    const auto saved = std::get<FileSnapshot>(restored);
    FileSnapshot current;
    if (!localSnapshotPath(expected.sourcePath) || !snapshotPath(expected.sourcePath, current) || current != saved) {
        auto error = makeError(ErrorCode::Conflict,
            "SourceChanged: the indexed source identity, size, or modification time changed or cannot be revalidated.");
        error.sourceId = expected.sourceId.value();
        error.fieldPath = "source.snapshot";
        return error;
    }
    return success();
}

Result<std::string> fingerprintSourceSnapshot(const MediaInfo& expected, std::stop_token stop) {
    try {
        const auto failure = [&expected](ErrorCode code, const char* message) {
            auto error = makeError(code, message);
            error.sourceId = expected.sourceId.value();
            error.fieldPath = "source.snapshot";
            return error;
        };
        const auto cancelled = [&] {
            return failure(ErrorCode::Cancelled, "Source fingerprinting cancelled.");
        };
        const auto changed = [&] {
            return failure(ErrorCode::Conflict,
                "SourceChanged: fingerprint input identity, size, or modification time changed or cannot be revalidated.");
        };
        if (stop.stop_requested()) return cancelled();
        auto restored = savedSnapshot(expected);
        if (const auto* error = errorIf(restored)) return *error;
        const auto saved = std::get<FileSnapshot>(restored);
        FileSnapshot before;
        if (!localSnapshotPath(expected.sourcePath) || !snapshotPath(expected.sourcePath, before)
            || before != saved) return changed();

        // In particular, the POSIX opener is nonblocking until fstat has
        // established that this is a regular file. The Windows opener checks
        // the final handle path and denies concurrent write/delete sharing.
        auto file = openReadOnly(expected.sourcePath);
        if (!file) return failure(ErrorCode::IoError, "Cannot reopen the source snapshot read-only for fingerprinting.");
        const auto unchanged = [&] {
            FileSnapshot handleState{}, pathState{};
            return snapshotFile(file.get(), handleState) && handleState == saved
                && snapshotPath(expected.sourcePath, pathState) && pathState == saved;
        };
        if (!unchanged()) return changed();
        if (stop.stop_requested()) return cancelled();

        const auto freeHash = [](AVSHA* hash) { av_free(hash); };
        std::unique_ptr<AVSHA, decltype(freeHash)> hash{av_sha_alloc(), freeHash};
        if (!hash) return failure(ErrorCode::ResourceExhausted, "Cannot allocate the source SHA-256 context.");
        if (av_sha_init(hash.get(), 256) != 0)
            return failure(ErrorCode::InternalError, "Source SHA-256 initialization failed.");
        std::array<std::uint8_t, 65536> buffer{};
        auto remaining = saved.size;
        while (remaining != 0) {
            if (stop.stop_requested()) return cancelled();
            const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, buffer.size()));
            const auto read = std::fread(buffer.data(), 1, wanted, file.get());
            if (stop.stop_requested()) return cancelled();
            if (!unchanged()) return changed();
            if (read != wanted || std::ferror(file.get()) != 0)
                return failure(ErrorCode::IoError, "Cannot read all bytes of the source snapshot for SHA-256.");
            av_sha_update(hash.get(), buffer.data(), read);
            remaining -= static_cast<std::uint64_t>(read);
        }
        if (stop.stop_requested()) return cancelled();
        if (!unchanged()) return changed();
        std::array<std::uint8_t, 32> digest{};
        av_sha_final(hash.get(), digest.data());
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        result.reserve(64);
        for (const auto byte : digest) {
            result.push_back(hex[byte >> 4U]);
            result.push_back(hex[byte & 15U]);
        }
        return result;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while fingerprinting the source snapshot.");
    }
}

Error ffmpegError(ErrorCode code, const char* operation, int result) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> message{};
    if (av_strerror(result, message.data(), message.size()) < 0) {
        message[0] = '\0';
    }
    auto error = makeError(code, std::string{operation} + ": " + message.data());
    error.library = "FFmpeg";
    error.libraryCode = result;
    return error;
}

std::optional<std::int64_t> optionalPts(std::int64_t value) noexcept {
    return value == AV_NOPTS_VALUE ? std::nullopt : std::optional{value};
}

std::optional<Rational> optionalRational(AVRational value) noexcept {
    if (value.num <= 0 || value.den <= 0) {
        return std::nullopt;
    }
    return Rational{value.num, value.den};
}

struct InputSession::State {
    SourceSpec source;
    ReaderOptions options;
    std::stop_token stop;
    FileSnapshot initial;
    bool sourceChanged{false};
    bool ioFailed{false};
    bool externalOpenAttempted{false};
    std::optional<ContainerBoundsReport> containerBounds;
    FilePtr file;
    std::unique_ptr<AVIOContext, AvioCloser> avio;
    std::unique_ptr<AVFormatContext, FormatCloser> format;

    State(SourceSpec input, ReaderOptions settings, std::stop_token token)
        : source(std::move(input)), options(settings), stop(token) {}

    bool unchanged() const noexcept {
        FileSnapshot handleState{};
        FileSnapshot pathState{};
        return snapshotFile(file.get(), handleState) && snapshotPath(source.path, pathState)
            && handleState == initial && pathState == initial;
    }

    static int interrupt(void* opaque) noexcept {
        const auto& state = *static_cast<State*>(opaque);
        return state.stop.stop_requested() ? 1 : 0;
    }

    static int denyExternalOpen(AVFormatContext* context, AVIOContext**, const char*, int, AVDictionary**) noexcept {
        if (context != nullptr && context->opaque != nullptr) {
            auto& state = *static_cast<State*>(context->opaque);
            state.externalOpenAttempted = true;
        }
        return AVERROR(EACCES);
    }

    static int read(void* opaque, std::uint8_t* buffer, int requested) noexcept {
        auto& state = *static_cast<State*>(opaque);
        if (state.stop.stop_requested()) {
            return AVERROR_EXIT;
        }
        if (!state.unchanged()) {
            state.sourceChanged = true;
            return AVERROR(EIO);
        }
        if (requested <= 0) {
            return AVERROR(EINVAL);
        }
        const auto count = std::fread(buffer, 1, static_cast<std::size_t>(requested), state.file.get());
        if (std::ferror(state.file.get()) != 0) {
            state.ioFailed = true;
            return AVERROR(EIO);
        }
        if (count != 0) {
            return static_cast<int>(count);
        }
        return std::feof(state.file.get()) != 0 ? AVERROR_EOF : AVERROR(EIO);
    }

    static std::int64_t seek(void* opaque, std::int64_t offset, int whence) noexcept {
        auto& state = *static_cast<State*>(opaque);
        if (state.stop.stop_requested()) {
            return AVERROR_EXIT;
        }
        if (!state.unchanged()) {
            state.sourceChanged = true;
            return AVERROR(EIO);
        }
        const int origin = whence & ~AVSEEK_FORCE;
        if (origin == AVSEEK_SIZE) {
            return static_cast<std::int64_t>(state.initial.size);
        }
        if (origin != SEEK_SET && origin != SEEK_CUR && origin != SEEK_END) {
            return AVERROR(EINVAL);
        }
        if (seekFile(state.file.get(), offset, origin) != 0) {
            state.ioFailed = true;
            return AVERROR(EIO);
        }
        const auto position = tellFile(state.file.get());
        if (position < 0) {
            state.ioFailed = true;
            return AVERROR(EIO);
        }
        return position;
    }
};

InputSession::InputSession(std::unique_ptr<State> state) : state_(std::move(state)) {}
InputSession::~InputSession() = default;

Result<std::unique_ptr<InputSession>> InputSession::open(
    const SourceSpec& source, ReaderOptions options, std::stop_token stop) {
    try {
        if (auto cancellation = checkCancellation(stop); errorIf(cancellation) != nullptr) {
            return *errorIf(cancellation);
        }
        const auto& native = source.path.native();
        if (native.empty() || native.find(std::filesystem::path::value_type{}) != native.npos
            || native.find(std::filesystem::path{"://"}.native()) != native.npos
            || source.sourceId.value().empty()) {
            return makeError(ErrorCode::InvalidArgument, "A nonempty local file path and stable source ID are required.");
        }
        if (options.decoderThreads <= 0 || options.maxFrameBytes == 0
            || options.maxMetadataBytes == 0 || options.maxMetadataEntries == 0
            || options.maxFrameBytes > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
            || (options.videoStreamIndex && *options.videoStreamIndex < 0)) {
            return makeError(ErrorCode::InvalidArgument, "Invalid reader thread, allocation/metadata budget, or stream settings.");
        }
        std::error_code filesystemError;
        const auto path = std::filesystem::absolute(source.path, filesystemError);
#ifdef _WIN32
        if (!filesystemError && !localDiskPath(path.native())) {
            return makeError(ErrorCode::Unsupported, "Input must resolve to a local ordinary disk file, without UNC/device paths.");
        }
#endif
        if (filesystemError || !std::filesystem::is_regular_file(path, filesystemError) || filesystemError) {
            return makeError(ErrorCode::IoError, "Input must be an accessible ordinary local file.");
        }
        auto state = std::make_unique<State>(SourceSpec{path, source.sourceId, source.timelineRevision}, options, stop);
        state->file = openReadOnly(path);
        if (!state->file || !snapshotFile(state->file.get(), state->initial)) {
            return makeError(ErrorCode::IoError, "Unable to open an ordinary input file read-only.");
        }
        if (state->initial.size > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return makeError(ErrorCode::Unsupported, "Input size exceeds supported signed 64-bit seek offsets.");
        }
        if (!state->unchanged()) {
            return makeError(ErrorCode::Conflict, "SourceChanged: input identity changed while opening.");
        }

        constexpr int ioBufferSize = 32768;
        auto* buffer = static_cast<std::uint8_t*>(av_malloc(ioBufferSize));
        if (buffer == nullptr) {
            return makeError(ErrorCode::ResourceExhausted, "Unable to allocate the input IO buffer.");
        }
        state->avio.reset(avio_alloc_context(buffer, ioBufferSize, 0, state.get(), State::read, nullptr, State::seek));
        if (!state->avio) {
            av_free(buffer);
            return makeError(ErrorCode::ResourceExhausted, "Unable to allocate the input IO context.");
        }
        state->avio->seekable = AVIO_SEEKABLE_NORMAL;
        state->format.reset(avformat_alloc_context());
        if (!state->format) {
            return makeError(ErrorCode::ResourceExhausted, "Unable to allocate a demuxer context.");
        }
        auto* format = state->format.get();
        format->pb = state->avio.get();
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        format->opaque = state.get();
        format->interrupt_callback = AVIOInterruptCB{State::interrupt, state.get()};
        format->io_open = State::denyExternalOpen;
        format->probesize = 8LL * 1024LL * 1024LL;
        format->max_analyze_duration = 5LL * AV_TIME_BASE;
        format->max_streams = 256;
        format->format_whitelist = av_strdup("mov,matroska,webm");
        format->protocol_whitelist = av_strdup("");
        if (format->format_whitelist == nullptr || format->protocol_whitelist == nullptr) {
            return makeError(ErrorCode::ResourceExhausted, "Unable to allocate input restrictions.");
        }

        // The raw pointer exists only across the FFmpeg in/out ownership API.
        format = state->format.release();
        const int opened = avformat_open_input(&format, nullptr, nullptr, nullptr);
        state->format.reset(format);
        auto session = std::unique_ptr<InputSession>{new InputSession{std::move(state)}};
        if (const auto status = session->checkState(); errorIf(status) != nullptr) {
            return *errorIf(status);
        }
        if (opened < 0) {
            return ffmpegError(ErrorCode::IoError, "Open/probe local MP4 or Matroska input", opened);
        }
        ContainerKind containerKind;
        if (session->format()->iformat == av_find_input_format("mov")) {
            containerKind = ContainerKind::IsoBmff;
        } else if (session->format()->iformat == av_find_input_format("matroska")
            || session->format()->iformat == av_find_input_format("webm")) {
            containerKind = ContainerKind::MatroskaWebM;
        } else {
            return makeError(ErrorCode::Unsupported, "Declared-boundary validation is unavailable for the identified container.");
        }
        // The helper restores the native FILE's logical position, including on
        // failure/cancellation. Leave AVIO's unread cache and its bookkeeping
        // untouched: its next read callback resumes at the same native offset.
        if (const auto status = session->checkState(); errorIf(status) != nullptr) {
            return *errorIf(status);
        }
        const auto bounds = validateDeclaredContainerBounds(session->state_->file.get(),
            session->state_->initial.size, containerKind, stop);
        if (const auto status = session->checkState(); errorIf(status) != nullptr) {
            return *errorIf(status);
        }
        if (const auto* failure = errorIf(bounds)) {
            auto contextual = *failure;
            contextual.message = "Validate declared container bounds: " + contextual.message;
            contextual.sourceId = source.sourceId.value();
            contextual.fieldPath = "container.declaredBounds";
            return contextual;
        }
        session->state_->containerBounds = std::get<ContainerBoundsReport>(bounds);
        const int identified = avformat_find_stream_info(session->format(), nullptr);
        if (const auto status = session->checkState(); errorIf(status) != nullptr) {
            return *errorIf(status);
        }
        if (identified < 0) {
            return ffmpegError(ErrorCode::IoError, "Read input stream information", identified);
        }
        if (options.videoStreamIndex) {
            bool selectedVideoFound = false;
            for (unsigned int i = 0; i < session->format()->nb_streams; ++i) {
                const auto* stream = session->format()->streams[i];
                selectedVideoFound = selectedVideoFound
                    || (stream->index == *options.videoStreamIndex
                        && stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO
                        && (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0);
            }
            if (!selectedVideoFound) {
                return makeError(ErrorCode::InvalidArgument, "Selected stream is not an available ordinary video stream.");
            }
        }
        return session;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while opening media.");
    } catch (const std::filesystem::filesystem_error&) {
        return makeError(ErrorCode::IoError, "Filesystem error while opening local media.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while opening local media.");
    }
}

AVFormatContext* InputSession::format() const noexcept { return state_->format.get(); }
std::uint64_t InputSession::fileSize() const noexcept { return state_->initial.size; }
void InputSession::setStopToken(std::stop_token stop) noexcept { state_->stop = stop; }

Status InputSession::checkState() const {
    if (state_->stop.stop_requested()) {
        return makeError(ErrorCode::Cancelled, "Media operation cancelled.");
    }
    if (state_->sourceChanged || !state_->unchanged()) {
        return makeError(ErrorCode::Conflict, "SourceChanged: input identity, size, or modification time changed.");
    }
    if (state_->externalOpenAttempted) {
        return makeError(ErrorCode::Unsupported, "Media references an external resource; additional IO is forbidden.");
    }
    if (state_->ioFailed) {
        return makeError(ErrorCode::IoError, "Reading or seeking the local input failed.");
    }
    return success();
}

Result<MediaInfo> InputSession::metadata() const {
    if (!state_->containerBounds) {
        return makeError(ErrorCode::InternalError, "Container declaration preflight has not completed.");
    }
#ifdef _WIN32
    const FileIdentity identity{FileIdentityKind::WindowsVolumeFileIndex,
        state_->initial.device, state_->initial.identity};
    const FileModificationTime modified = WindowsFileModificationTime{
        (state_->initial.modifiedHigh << 32U) | state_->initial.modifiedLow};
#else
    if (state_->initial.modifiedLow > 999999999ULL) {
        return makeError(ErrorCode::IoError, "Native file modification time has invalid nanoseconds.");
    }
    const FileIdentity identity{FileIdentityKind::PosixDeviceInode,
        state_->initial.device, state_->initial.identity};
    const FileModificationTime modified = UnixFileModificationTime{
        std::bit_cast<std::int64_t>(state_->initial.modifiedHigh),
        static_cast<std::uint32_t>(state_->initial.modifiedLow)};
#endif
    return extractMetadata(state_->format.get(), state_->source, state_->initial.size,
        identity, modified, state_->options, *state_->containerBounds);
}

Result<MatroskaTimingReport> InputSession::timingPolicy() const {
    if (const auto status = checkState(); errorIf(status)) return *errorIf(status);
    if (!state_->containerBounds || state_->containerBounds->kind != ContainerKind::MatroskaWebM) {
        return makeError(ErrorCode::Unsupported, "Raw timing qualification currently requires a Matroska source.");
    }
    auto inspected = inspectMatroskaTiming(state_->file.get(), state_->initial.size, state_->stop);
    if (const auto status = checkState(); errorIf(status)) return *errorIf(status);
    return inspected;
}

Result<MatroskaVideoTailReport> InputSession::videoTail(const MatroskaVideoBlockVisitor& visitor) const {
    if (const auto status = checkState(); errorIf(status)) return *errorIf(status);
    if (!state_->containerBounds || state_->containerBounds->kind != ContainerKind::MatroskaWebM) {
        return makeError(ErrorCode::Unsupported, "Explicit video-end evidence currently requires a Matroska source.");
    }
    auto inspected = inspectMatroskaVideoTail(state_->file.get(), state_->initial.size, visitor, state_->stop);
    if (const auto status = checkState(); errorIf(status)) return *errorIf(status);
    return inspected;
}

Result<MatroskaTimelineReport> InputSession::timelineBlocks(const MatroskaTimelineVisitor& visitor) const {
    if (const auto status = checkState(); errorIf(status)) return *errorIf(status);
    if (!state_->containerBounds || state_->containerBounds->kind != ContainerKind::MatroskaWebM) {
        return makeError(ErrorCode::Unsupported, "Complete native presentation evidence currently requires Matroska.");
    }
    auto inspected = inspectMatroskaTimeline(state_->file.get(), state_->initial.size, visitor, state_->stop);
    if (const auto status = checkState(); errorIf(status)) return *errorIf(status);
    return inspected;
}

} // namespace acgv::media::detail

namespace acgv::media {

Result<std::string> sha256SourceSnapshot(const MediaInfo& expected, std::stop_token stop) {
    return detail::fingerprintSourceSnapshot(expected, stop);
}

} // namespace acgv::media
