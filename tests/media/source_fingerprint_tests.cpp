#include "fixture.hpp"
#include "test_support.hpp"

#include "acgv/media/source_fingerprint.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <array>
#include <memory>
#include <stop_token>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace {

using namespace acgv;
using namespace acgv::testmedia;

void writeBytes(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream output{path, std::ios::binary | std::ios::out | std::ios::trunc};
    check(output.is_open(), "Cannot create the fingerprint known-answer input.");
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(static_cast<bool>(output), "Cannot finish the fingerprint input.");
}

// Known-answer byte strings are not media containers. Construct their expected
// native metadata independently of the production snapshot conversion helper.
media::MediaInfo snapshotOf(const std::filesystem::path& path) {
    const auto source = sourceFor(path);
    media::MediaInfo result{source.sourceId, source.timelineRevision, 0, {}, {}, {}, {}, {}};
    result.sourcePath = std::filesystem::absolute(path);
#ifdef _WIN32
    const auto handle = CreateFileW(result.sourcePath.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    check(handle != INVALID_HANDLE_VALUE, "Cannot capture the known-answer file identity.");
    BY_HANDLE_FILE_INFORMATION information{};
    const bool captured = GetFileInformationByHandle(handle, &information) != 0;
    CloseHandle(handle);
    check(captured && (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0,
        "Cannot capture ordinary-file metadata for the known-answer input.");
    result.fileSize = (static_cast<std::uint64_t>(information.nFileSizeHigh) << 32U) | information.nFileSizeLow;
    result.fileIdentity = media::FileIdentity{media::FileIdentityKind::WindowsVolumeFileIndex,
        information.dwVolumeSerialNumber,
        (static_cast<std::uint64_t>(information.nFileIndexHigh) << 32U) | information.nFileIndexLow};
    result.lastModified = media::WindowsFileModificationTime{
        (static_cast<std::uint64_t>(information.ftLastWriteTime.dwHighDateTime) << 32U)
            | information.ftLastWriteTime.dwLowDateTime};
#else
    struct stat information{};
    check(::stat(result.sourcePath.c_str(), &information) == 0 && S_ISREG(information.st_mode)
        && information.st_size >= 0, "Cannot capture ordinary-file metadata for the known-answer input.");
    result.fileSize = static_cast<std::uint64_t>(information.st_size);
    result.fileIdentity = media::FileIdentity{media::FileIdentityKind::PosixDeviceInode,
        static_cast<std::uint64_t>(information.st_dev), static_cast<std::uint64_t>(information.st_ino)};
#if defined(__APPLE__)
    const auto modified = information.st_mtimespec;
#else
    const auto modified = information.st_mtim;
#endif
    result.lastModified = media::UnixFileModificationTime{
        static_cast<std::int64_t>(modified.tv_sec), static_cast<std::uint32_t>(modified.tv_nsec)};
#endif
    return result;
}

std::string referenceHash(const std::vector<std::uint8_t>& bytes) {
    const auto freeHash = [](AVSHA* hash) { av_free(hash); };
    std::unique_ptr<AVSHA, decltype(freeHash)> hash{av_sha_alloc(), freeHash};
    check(hash != nullptr && av_sha_init(hash.get(), 256) == 0,
        "Cannot initialize the independent whole-buffer SHA-256 reference.");
    av_sha_update(hash.get(), bytes.data(), bytes.size());
    std::array<std::uint8_t, 32> digest{};
    av_sha_final(hash.get(), digest.data());
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) {
        result.push_back(hex[byte >> 4U]);
        result.push_back(hex[byte & 15U]);
    }
    return result;
}

void knownAnswerHashes() {
    TestDirectory directory;
    const std::array<std::pair<std::string, const char*>, 3> cases{{
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {std::string(1'000'000, 'a'), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"}
    }};
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = directory.path() / ("known-" + std::to_string(index) + ".bin");
        writeBytes(path, cases[index].first);
        const auto before = fileBytes(path);
        const auto snapshot = snapshotOf(path);
        const auto digest = take(media::sha256SourceSnapshot(snapshot), "hash known-answer bytes");
        check(digest == cases[index].second, "Source fingerprint differs from the SHA-256 known answer.");
        check(fileBytes(path) == before, "Source fingerprinting changed a known-answer input.");
    }
}

void actualMediaSnapshot() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / std::filesystem::path{u8"源 快照.mkv"});
    const auto before = fileBytes(fixture.path);
    const auto expected = referenceHash(before);
    const auto snapshot = take(media::probeMedia(sourceFor(fixture.path)), "probe the fingerprint fixture");
    check(take(media::sha256SourceSnapshot(snapshot), "hash the probe snapshot") == expected,
        "Fingerprint did not hash the entire actual media file.");
    check(take(media::sha256SourceSnapshot(snapshot), "rehash the same native snapshot") == expected,
        "The same unchanged native source produced a different fingerprint.");
    check(fileBytes(fixture.path) == before, "Fingerprinting modified the original recording.");
}

void replacementAndContentChanges() {
    TestDirectory directory;
    const auto path = directory.path() / "replace.bin";
    writeBytes(path, "abc");
    auto expected = snapshotOf(path);
    const auto originalTime = std::filesystem::last_write_time(path);
    const auto original = directory.path() / "original.bin";
    std::filesystem::rename(path, original);
    std::filesystem::copy_file(original, path);
    std::filesystem::last_write_time(path, originalTime);
    check(snapshotOf(path).fileSize == expected.fileSize
        && snapshotOf(path).lastModified == expected.lastModified,
        "Replacement test did not preserve the old size and modification time.");
    check(snapshotOf(path).fileIdentity != expected.fileIdentity,
        "Replacement test did not create an independently identified source.");
    expectError(media::sha256SourceSnapshot(expected), ErrorCode::Conflict, "reject same-content source replacement");

    expected = snapshotOf(path);
    writeBytes(path, "abd");
    std::filesystem::last_write_time(path, originalTime + std::chrono::seconds{2});
    const auto edited = snapshotOf(path);
    check(edited.fileSize == expected.fileSize && edited.fileIdentity == expected.fileIdentity
        && edited.lastModified != expected.lastModified,
        "The in-place edit did not isolate a same-size modification-time change.");
    expectError(media::sha256SourceSnapshot(expected), ErrorCode::Conflict, "reject same-size edited source");

    expected = snapshotOf(path);
    writeBytes(path, "abde");
    expectError(media::sha256SourceSnapshot(expected), ErrorCode::Conflict, "reject source growth");
    expected = snapshotOf(path);
    writeBytes(path, "a");
    expectError(media::sha256SourceSnapshot(expected), ErrorCode::Conflict, "reject source truncation");
    expected = snapshotOf(path);
    std::filesystem::remove(path);
    expectError(media::sha256SourceSnapshot(expected), ErrorCode::Conflict, "reject removed source");
    std::filesystem::create_directory(path);
    expectError(media::sha256SourceSnapshot(expected), ErrorCode::Conflict, "reject directory replacement");
}

void malformedSnapshotsAndCancellation() {
    TestDirectory directory;
    const auto path = directory.path() / "snapshot.bin";
    writeBytes(path, "abc");
    const auto snapshot = snapshotOf(path);
    auto invalid = snapshot;
    invalid.fileIdentity.reset();
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject absent file identity");
    invalid = snapshot;
    invalid.lastModified.reset();
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject absent native modification time");
    invalid = snapshot;
    invalid.sourcePath = "relative.bin";
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject relative snapshot path");
    invalid = snapshot;
    auto embeddedNull = invalid.sourcePath.native();
    embeddedNull.push_back(std::filesystem::path::value_type{});
    invalid.sourcePath = std::filesystem::path{embeddedNull};
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject embedded-null path");
    invalid = snapshot;
#ifdef _WIN32
    invalid.fileIdentity->kind = media::FileIdentityKind::PosixDeviceInode;
#else
    invalid.fileIdentity->kind = media::FileIdentityKind::WindowsVolumeFileIndex;
#endif
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject foreign native identity format");
    invalid = snapshot;
#ifdef _WIN32
    invalid.lastModified = media::UnixFileModificationTime{};
#else
    invalid.lastModified = media::WindowsFileModificationTime{};
#endif
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject foreign modification-time format");
#ifndef _WIN32
    invalid = snapshot;
    std::get<media::UnixFileModificationTime>(*invalid.lastModified).nanoseconds = 1'000'000'000U;
    expectError(media::sha256SourceSnapshot(invalid), ErrorCode::InvalidArgument, "reject malformed native nanoseconds");
#endif
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(media::sha256SourceSnapshot(snapshot, cancellation.get_token()), ErrorCode::Cancelled,
        "cancel before source fingerprint IO");
    check(take(media::sha256SourceSnapshot(snapshot), "hash after a cancelled attempt")
        == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "Cancellation changed the source or produced hidden mutable fingerprint state.");
}

#ifndef _WIN32
void nonregularReplacementCannotBlock() {
    TestDirectory directory;
    const auto path = directory.path() / "becomes-fifo.bin";
    writeBytes(path, "abc");
    const auto snapshot = snapshotOf(path);
    std::filesystem::remove(path);
    check(::mkfifo(path.c_str(), 0600) == 0, "Cannot prepare a FIFO source replacement.");
    // There is intentionally no writer. A blocking reopen would hang; the
    // enclosing test timeout is only a deadlock guard, not a speed threshold.
    expectError(media::sha256SourceSnapshot(snapshot), ErrorCode::Conflict, "reject FIFO without opening it for a blocking read");
    std::filesystem::remove(path);
    std::filesystem::create_symlink("/dev/null", path);
    expectError(media::sha256SourceSnapshot(snapshot), ErrorCode::Conflict, "reject a device symlink replacement");
}
#endif

} // namespace

int main() {
    TestRun run;
    run.group("SHA-256 known answers across empty and multiple bounded reads", knownAnswerHashes);
    run.group("actual media probe snapshot and independent whole-file contents", actualMediaSnapshot);
    run.group("identity replacement, same-size edits, growth, truncation and removal", replacementAndContentChanges);
    run.group("malformed native snapshots and cancellation remain explicit errors", malformedSnapshotsAndCancellation);
#ifndef _WIN32
    run.group("FIFO and device replacements cannot become blocking hash sources", nonregularReplacementCannotBlock);
#endif
    return run.finish();
}
