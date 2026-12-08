#include "container_bounds.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <memory>
#include <stop_token>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
using namespace acgv::media::detail;
using Bytes = std::vector<std::uint8_t>;

// These byte-level fixtures exercise declared structures and block headers.
// They intentionally contain no codec metadata and are never decoded as media.
void append(Bytes& target, const Bytes& source) { target.insert(target.end(), source.begin(), source.end()); }

Bytes unsignedBytes(std::uint64_t value) {
    Bytes result;
    do {
        result.insert(result.begin(), static_cast<std::uint8_t>(value & 0xffU));
        value >>= 8U;
    } while (value != 0);
    return result;
}

Bytes elementHeader(std::uint32_t id, std::uint64_t size) {
    auto result = unsignedBytes(id);
    std::size_t width = 1;
    while (width < 8 && size >= ((std::uint64_t{1} << (7U * width)) - 1U)) ++width;
    check(size < ((std::uint64_t{1} << (7U * width)) - 1U), "Test EBML size is out of range.");
    const auto encoded = size | (std::uint64_t{1} << (7U * width));
    for (std::size_t remaining = width; remaining > 0; --remaining) {
        result.push_back(static_cast<std::uint8_t>((encoded >> (8U * (remaining - 1U))) & 0xffU));
    }
    return result;
}

Bytes element(std::uint32_t id, const Bytes& payload) {
    auto result = elementHeader(id, payload.size());
    append(result, payload);
    return result;
}

Bytes unknownElement(std::uint32_t id, const Bytes& payload = {}) {
    auto result = unsignedBytes(id);
    result.push_back(0xff);
    append(result, payload);
    return result;
}

Bytes document(const Bytes& segment) {
    auto result = element(0x1a45dfa3U, {});
    append(result, element(0x18538067U, segment));
    return result;
}

Bytes tracks(const std::vector<std::uint64_t>& numbers = {1}) {
    Bytes children;
    for (const auto number : numbers) append(children, element(0xaeU, element(0xd7U, unsignedBytes(number))));
    return element(0x1654ae6bU, children);
}

Bytes block(const Bytes& number, std::uint8_t flags, const Bytes& payload, bool simple = true) {
    auto data = number;
    append(data, {0, 0, flags});
    append(data, payload);
    if (simple) return element(0xa3U, data);
    return element(0xa0U, element(0xa1U, data));
}

Bytes blockDocument(const Bytes& blockBytes, const std::vector<std::uint64_t>& numbers = {1}, bool tracksLast = false) {
    auto segment = tracksLast ? element(0x1f43b675U, blockBytes) : tracks(numbers);
    append(segment, tracksLast ? tracks(numbers) : element(0x1f43b675U, blockBytes));
    return document(segment);
}

void writeFile(const std::filesystem::path& path, const Bytes& bytes) {
    std::ofstream file{path, std::ios::binary};
    check(file.is_open(), "Cannot create a bounds test fixture.");
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file.close();
    check(static_cast<bool>(file), "Cannot finish a bounds test fixture.");
}

struct FileCloser {
    void operator()(std::FILE* file) const noexcept { static_cast<void>(std::fclose(file)); }
};

std::unique_ptr<std::FILE, FileCloser> openFile(const std::filesystem::path& path) {
#ifdef _WIN32
    std::FILE* raw = nullptr;
    check(_wfopen_s(&raw, path.c_str(), L"rb") == 0, "Cannot open a native read-only bounds test input.");
#else
    auto* raw = std::fopen(path.c_str(), "rb");
#endif
    check(raw != nullptr, "Cannot open a read-only bounds test input.");
    return std::unique_ptr<std::FILE, FileCloser>{raw};
}

Result<ContainerBoundsReport> scanFile(const std::filesystem::path& path, ContainerKind kind, std::stop_token stop = {}) {
    auto file = openFile(path);
    check(std::fseek(file.get(), 3, SEEK_SET) == 0, "Cannot set the borrowed input position.");
    auto result = validateDeclaredContainerBounds(file.get(), std::filesystem::file_size(path), kind, stop);
    check(std::ftell(file.get()) == 3, "Container validation did not restore the borrowed FILE position.");
    return result;
}

Result<ContainerBoundsReport> scanBytes(const Bytes& bytes, ContainerKind kind = ContainerKind::MatroskaWebM) {
    TestDirectory directory;
    const auto path = directory.path() / "bounds input.bin";
    writeFile(path, bytes);
    auto result = scanFile(path, kind);
    check(fileBytes(path) == bytes, "Container validation changed its read-only source.");
    return result;
}

void valid(const Result<ContainerBoundsReport>& result, bool unknown = false, bool reachedEnd = true) {
    const auto report = take(result, "validate declared container structures");
    check(report.inspectedHeaders > 0, "A bounded scan recorded no header work.");
    check(report.unknownSizeEncountered == unknown, "Unknown-size scope was reported incorrectly.");
    check(report.reachedPhysicalEof == reachedEnd, "Physical scan extent was reported incorrectly.");
}

void malformed(const Result<ContainerBoundsReport>& result) {
    expectError(result, ErrorCode::DecodeError, "reject an invalid container declaration or block header");
}

void isoBoxes() {
    const auto iso = [](const Bytes& bytes) { return scanBytes(bytes, ContainerKind::IsoBmff); };
    valid(iso({0,0,0,8,'f','r','e','e'}));
    valid(iso({0,0,0,0,'m','d','a','t',7,8,9}), true);
    valid(iso({0,0,0,1,'f','r','e','e',0,0,0,0,0,0,0,16}));
    Bytes uuid{0,0,0,24,'u','u','i','d'};
    uuid.resize(24, 0);
    valid(iso(uuid));
    Bytes extendedUuid{0,0,0,1,'u','u','i','d',0,0,0,0,0,0,0,32};
    extendedUuid.resize(32, 0);
    valid(iso(extendedUuid));
    malformed(iso({}));
    malformed(iso({0,0,0,8,'f','r','e'}));
    malformed(iso({0,0,0,7,'f','r','e','e'}));
    malformed(iso({0,0,0,9,'m','d','a','t'}));
    malformed(iso({0,0,0,1,'f','r','e','e'}));
    malformed(iso({0,0,0,1,'f','r','e','e',0,0,0,0,0,0,0,15}));
    malformed(iso({0,0,0,1,'m','d','a','t',255,255,255,255,255,255,255,255}));
    malformed(iso({0,0,0,8,'u','u','i','d'}));
    uuid.pop_back();
    malformed(iso(uuid));
    // Opaque mdat bytes are deliberately outside the checker's integrity scope.
    valid(iso({0,0,0,12,'m','d','a','t',0,0,0,0}));
}

void ebmlBoundariesAndScope() {
    valid(scanBytes(document({})));
    malformed(scanBytes({0x1a,0x45,0xdf,0xa3,0x81}));
    malformed(scanBytes({0x1a,0x45,0xdf,0xa3,0xff}));
    malformed(scanBytes({0x1a,0x45,0xdf,0xa3,0x80,0x18,0x53,0x80,0x67,0x81}));
    malformed(scanBytes(document({0xec,0x81})));
    malformed(scanBytes({0,0x80}));
    malformed(scanBytes({0x1a,0x45,0xdf,0xa3,0}));
    auto unknownSegment = element(0x1a45dfa3U, {});
    append(unknownSegment, unknownElement(0x18538067U, {0,0,0}));
    valid(scanBytes(unknownSegment), true, false);
    auto unknownCluster = tracks();
    append(unknownCluster, unknownElement(0x1f43b675U, block({0x81}, 0, {0x55})));
    valid(scanBytes(document(unknownCluster)), true, false);
    auto badPrefix = tracks();
    append(badPrefix, element(0x1f43b675U, block({0}, 0, {0x55})));
    append(badPrefix, unknownElement(0x1f43b675U));
    malformed(scanBytes(document(badPrefix)));
    // Finite unrecognized payloads are skipped; a reached-end report does not
    // imply that arbitrary nested bytes or CRCs have been validated.
    valid(scanBytes(document(element(0x114d9b74U, {0,0,0,0}))));
}

void blockHeadersAndTracks() {
    valid(scanBytes(blockDocument(block({0x81}, 0x89, {0x55}))));
    valid(scanBytes(blockDocument(block({0x81}, 0x09, {0x55}, false)))); // Block UNU bit is not reserved.
    valid(scanBytes(blockDocument(block({0xff}, 0, {0x55}), {127}))); // All-one VINT data is a track number.
    valid(scanBytes(blockDocument(block({0x01,0,0,0,0,0,0,1}, 0, {0x55}))));
    valid(scanBytes(blockDocument(block({0x81}, 0, {0x55}), {1}, true)));
    valid(scanBytes(blockDocument(element(0xa3U, {0x81,0xff,0xff,0x80,0x55})))); // Signed relative PTS.
    valid(scanBytes(blockDocument(block({0x81}, 0, {})))); // Payload semantics belong to the decoder.
    for (const auto& number : {Bytes{0}, Bytes{0x80}, Bytes{0x82}, Bytes{0xff}}) {
        malformed(scanBytes(blockDocument(block(number, 0, {0x55}))));
    }
    malformed(scanBytes(blockDocument(block({0x82}, 0, {0x55}), {1}, true)));
    malformed(scanBytes(blockDocument(block({0x81}, 0x10, {0x55}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x80, {0x55}, false))));
    malformed(scanBytes(blockDocument(element(0xa3U, {0x81,0,0}))));
    malformed(scanBytes(blockDocument(element(0xa3U, {0x01,0,0,0,0,0,0,1,0,0}))));
    malformed(scanBytes(blockDocument(unknownElement(0xa3U))));
    malformed(scanBytes(blockDocument(block({0x81}, 0, {0x55}), {1,1})));
    malformed(scanBytes(blockDocument(block({0x81}, 0, {0x55}), {0})));
    malformed(scanBytes(document(element(0x1654ae6bU, element(0xaeU, {})))));
}

void recurringTracks() {
    auto repeated = tracks();
    append(repeated, element(0x1f43b675U, block({0x81}, 0, {0x55})));
    append(repeated, tracks());
    // RFC 9559 marks Tracks recurring even though maxOccurs is one. RFC 8794
    // permits identical stored copies within the same parent Segment.
    valid(scanBytes(document(repeated)));
    auto changedNumber = tracks();
    append(changedNumber, tracks({2}));
    malformed(scanBytes(document(changedNumber)));
    auto changedLength = tracks();
    append(changedLength, tracks({1,2}));
    malformed(scanBytes(document(changedLength)));
    auto firstEntry = element(0xd7U, {1});
    append(firstEntry, element(0x86U, {'A'}));
    auto secondEntry = element(0xd7U, {1});
    append(secondEntry, element(0x86U, {'B'}));
    auto changedOpaqueMetadata = element(0x1654ae6bU, element(0xaeU, firstEntry));
    append(changedOpaqueMetadata, element(0x1654ae6bU, element(0xaeU, secondEntry)));
    malformed(scanBytes(document(changedOpaqueMetadata)));
}

void fixedAndXiphLacing() {
    valid(scanBytes(blockDocument(block({0x81}, 0x04, {2,1,2,3,4,5,6})))); // Three frames of two bytes.
    valid(scanBytes(blockDocument(block({0x81}, 0x02, {1,5,1,2,3,4,5,6,7,8})))); // 5 + 3 bytes.
    Bytes example{2,255,255,255,35,255,245}; // RFC 9559: 800, 500, and 1000 bytes.
    example.resize(example.size() + 2300, 0x55);
    valid(scanBytes(blockDocument(block({0x81}, 0x02, example))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x04, {2,1,2,3,4,5}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x04, {}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x04, {0,1,2}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x02, {1,10,1,2,3}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x02, {1,255,255}))));
}

void ebmlLacing() {
    Bytes example{2,0x43,0x20,0x5e,0xd3}; // RFC 9559: first 800, difference -300, final remainder 1000.
    example.resize(example.size() + 2300, 0x55);
    valid(scanBytes(blockDocument(block({0x81}, 0x06, example))));
    valid(scanBytes(blockDocument(block({0x81}, 0x06, {2,0x82,0xc1,1,2,3,4,5,6,7})))); // 2, 4, 1 bytes.
    valid(scanBytes(blockDocument(block({0x81}, 0x06, {2,0x82,0xbd,1,2,3})))); // 2, 0, 1: nonnegative arithmetic.
    malformed(scanBytes(blockDocument(block({0x81}, 0x06, {2,0x81,0xbd,1,2,3})))); // Negative second size.
    malformed(scanBytes(blockDocument(block({0x81}, 0x06, {1,0}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x06, {1,0x40}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x06, {1,0x8a,1,2,3}))));
    malformed(scanBytes(blockDocument(block({0x81}, 0x06, {1,0x01,255,255,255,255,255,255,255,0}))));
}

void argumentsAndCancellation() {
    expectError(validateDeclaredContainerBounds(nullptr, 0, ContainerKind::IsoBmff), ErrorCode::InvalidArgument, "reject a missing borrowed FILE");
    TestDirectory directory;
    const auto path = directory.path() / "cancel and limits.bin";
    writeFile(path, document({}));
    auto file = openFile(path);
    expectError(validateDeclaredContainerBounds(file.get(), std::numeric_limits<std::uint64_t>::max(), ContainerKind::MatroskaWebM),
        ErrorCode::Unsupported, "reject an unrepresentable signed file offset");
    expectError(validateDeclaredContainerBounds(file.get(), std::filesystem::file_size(path), static_cast<ContainerKind>(42)),
        ErrorCode::InvalidArgument, "reject an unknown scanner kind");
    std::stop_source cancelled;
    cancelled.request_stop();
    expectError(scanFile(path, ContainerKind::MatroskaWebM, cancelled.get_token()), ErrorCode::Cancelled, "cancel EBML validation");
    expectError(scanFile(path, ContainerKind::IsoBmff, cancelled.get_token()), ErrorCode::Cancelled, "cancel box validation");
}

void headerAndTrackBudgets() {
    TestDirectory directory;
    const auto path = directory.path() / "header budget.bin";
    {
        std::ofstream file{path, std::ios::binary};
        const std::array<char, 8> box{0,0,0,8,'f','r','e','e'};
        for (std::uint64_t index = 0; index <= kMaxContainerHeaderChecks; ++index) {
            file.write(box.data(), static_cast<std::streamsize>(box.size()));
        }
        file.close();
        check(static_cast<bool>(file), "Cannot finish the header-budget fixture.");
    }
    expectError(scanFile(path, ContainerKind::IsoBmff), ErrorCode::ResourceExhausted, "bound total header work");
    std::vector<std::uint64_t> numbers;
    for (std::uint64_t number = 1; number <= kMaxContainerTrackNumbers + 1; ++number) numbers.push_back(number);
    expectError(scanBytes(document(tracks(numbers))), ErrorCode::ResourceExhausted, "bound the track-number inventory");
}

void lacingBudget() {
    // A sparse fixture gives one valid but excessively long Xiph size field.
    // It avoids allocating or scanning its hundreds of megabytes of opaque data.
    TestDirectory directory;
    const auto path = directory.path() / "lacing budget.bin";
    const auto laceBytes = kMaxContainerLacingHeaderBytes;
    const auto opaqueBytes = laceBytes * 255U + 1U;
    const auto blockSize = 4U + 1U + laceBytes + 1U + opaqueBytes;
    const auto blockHeader = elementHeader(0xa3U, blockSize);
    const auto clusterHeader = elementHeader(0x1f43b675U, blockHeader.size() + blockSize);
    const auto trackBytes = tracks();
    const auto segmentHeader = elementHeader(0x18538067U, trackBytes.size() + clusterHeader.size() + blockHeader.size() + blockSize);
    auto prefix = element(0x1a45dfa3U, {});
    append(prefix, segmentHeader);
    append(prefix, trackBytes);
    append(prefix, clusterHeader);
    append(prefix, blockHeader);
    append(prefix, {0x81,0,0,0x02,1});
    const auto finalSize = prefix.size() + laceBytes + 1U + opaqueBytes;
    {
        std::ofstream file{path, std::ios::binary};
        file.write(reinterpret_cast<const char*>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
        const std::array<char, 4096> ff = [] {
            std::array<char, 4096> bytes{};
            bytes.fill(static_cast<char>(0xff));
            return bytes;
        }();
        for (std::uint64_t written = 0; written < laceBytes;) {
            const auto count = std::min<std::uint64_t>(ff.size(), laceBytes - written);
            file.write(ff.data(), static_cast<std::streamsize>(count));
            written += count;
        }
        file.put(0);
        file.seekp(static_cast<std::streamoff>(finalSize - 1));
        file.put(0);
        file.close();
        check(static_cast<bool>(file), "Cannot finish the sparse lacing-budget fixture.");
    }
    check(std::filesystem::file_size(path) == finalSize, "Sparse lacing fixture has an incorrect declared extent.");
    expectError(scanFile(path, ContainerKind::MatroskaWebM), ErrorCode::ResourceExhausted, "bound lacing-header work");
}

void recurringComparisonBudget() {
    // The first Tracks inventory can skip this opaque CodecPrivate payload.
    // A repeat must be compared, so the declared comparison budget is required.
    TestDirectory directory;
    const auto path = directory.path() / "recurring comparison budget.bin";
    const auto opaqueSize = kMaxContainerRecurringCompareBytes;
    const auto number = element(0xd7U, {1});
    const auto opaqueHeader = elementHeader(0x63a2U, opaqueSize);
    const auto entrySize = number.size() + opaqueHeader.size() + opaqueSize;
    const auto entryHeader = elementHeader(0xaeU, entrySize);
    const auto tracksSize = entryHeader.size() + entrySize;
    const auto tracksHeader = elementHeader(0x1654ae6bU, tracksSize);
    const auto storedSize = tracksHeader.size() + tracksSize;
    auto outer = element(0x1a45dfa3U, {});
    append(outer, elementHeader(0x18538067U, storedSize * 2U));
    auto storedPrefix = tracksHeader;
    append(storedPrefix, entryHeader);
    append(storedPrefix, number);
    append(storedPrefix, opaqueHeader);
    const auto finalSize = outer.size() + storedSize * 2U;
    {
        std::ofstream file{path, std::ios::binary};
        file.write(reinterpret_cast<const char*>(outer.data()), static_cast<std::streamsize>(outer.size()));
        file.write(reinterpret_cast<const char*>(storedPrefix.data()), static_cast<std::streamsize>(storedPrefix.size()));
        file.seekp(static_cast<std::streamoff>(outer.size() + storedSize));
        file.write(reinterpret_cast<const char*>(storedPrefix.data()), static_cast<std::streamsize>(storedPrefix.size()));
        file.seekp(static_cast<std::streamoff>(finalSize - 1));
        file.put(0);
        file.close();
        check(static_cast<bool>(file), "Cannot finish the sparse recurring-Tracks fixture.");
    }
    check(std::filesystem::file_size(path) == finalSize, "Recurring Tracks fixture has an incorrect extent.");
    expectError(scanFile(path, ContainerKind::MatroskaWebM), ErrorCode::ResourceExhausted, "bound recurring Tracks comparisons");
}

} // namespace

int main() {
    TestRun run;
    run.group("ISO BMFF box sizes and opaque payload scope", isoBoxes);
    run.group("EBML finite extents and unknown-size scope", ebmlBoundariesAndScope);
    run.group("Block headers, legal flags, and declared tracks", blockHeadersAndTracks);
    run.group("Identically recurring Tracks", recurringTracks);
    run.group("Fixed and Xiph lacing boundaries", fixedAndXiphLacing);
    run.group("EBML signed lacing boundaries", ebmlLacing);
    run.group("Borrowed input arguments and cancellation", argumentsAndCancellation);
    run.group("Header-work and track-inventory budgets", headerAndTrackBudgets);
    run.group("Lacing-header byte budget", lacingBudget);
    run.group("Recurring Tracks comparison budget", recurringComparisonBudget);
    return run.finish();
}
