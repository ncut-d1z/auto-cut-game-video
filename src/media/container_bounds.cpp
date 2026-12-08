#include "container_bounds.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/types.h>
#endif

namespace acgv::media::detail {
namespace {

int seekAbsolute(std::FILE* file, std::int64_t offset) noexcept {
#ifdef _WIN32
    return _fseeki64(file, offset, SEEK_SET);
#else
    static_assert(sizeof(off_t) >= sizeof(std::int64_t), "Large-file support is required.");
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET);
#endif
}

std::int64_t tellPosition(std::FILE* file) noexcept {
#ifdef _WIN32
    return _ftelli64(file);
#else
    return static_cast<std::int64_t>(ftello(file));
#endif
}

class PositionGuard {
public:
    PositionGuard(std::FILE* file, std::int64_t position) noexcept
        : file_(file), position_(position) {}
    ~PositionGuard() {
        if (active_) {
            static_cast<void>(seekAbsolute(file_, position_));
        }
    }
    PositionGuard(const PositionGuard&) = delete;
    PositionGuard& operator=(const PositionGuard&) = delete;

    int restore() noexcept {
        active_ = false;
        return seekAbsolute(file_, position_);
    }

private:
    std::FILE* file_;
    std::int64_t position_;
    bool active_{true};
};

Error malformed(const char* explanation, std::uint64_t offset) {
    return makeError(ErrorCode::DecodeError,
        std::string{explanation} + " (container offset " + std::to_string(offset) + ").");
}

std::uint64_t bigEndian(const std::uint8_t* bytes, std::size_t count) noexcept {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < count; ++index) {
        value = (value << 8U) | bytes[index];
    }
    return value;
}

struct EbmlElement {
    std::uint32_t id;
    std::uint64_t dataOffset;
    std::uint64_t dataSize;
    bool unknownSize;
};

struct TrackNumbers {
    std::vector<std::uint64_t> values;
    bool present{false};
    std::uint64_t storedOffset{0};
    std::uint64_t storedSize{0};
};

struct LaceNumber {
    std::uint64_t value;
    std::size_t width;
};

class Scanner {
public:
    Scanner(std::FILE* file, std::uint64_t size, ContainerKind kind, std::stop_token stop)
        : file_(file), size_(size), stop_(stop), report_{kind, 0, false, false} {}

    Result<ContainerBoundsReport> run() {
        switch (report_.kind) {
        case ContainerKind::IsoBmff: return scanIsoBmff();
        case ContainerKind::MatroskaWebM: return scanEbml();
        default: return makeError(ErrorCode::InvalidArgument, "Unknown container bounds validation kind.");
        }
    }

private:
    Status nextHeader() {
        if (stop_.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Container bounds validation cancelled.");
        }
        if (report_.inspectedHeaders >= kMaxContainerHeaderChecks) {
            return makeError(ErrorCode::ResourceExhausted, "Container bounds header budget of 1048576 was exhausted.");
        }
        ++report_.inspectedHeaders;
        return success();
    }

    Status readAt(std::uint64_t offset, std::uint8_t* bytes, std::size_t count) {
        if (stop_.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Container bounds validation cancelled.");
        }
        if (offset > size_ || count > size_ - offset) {
            return malformed("Container header exceeds the physical file size", offset);
        }
        if (seekAbsolute(file_, static_cast<std::int64_t>(offset)) != 0) {
            return makeError(ErrorCode::IoError, "Unable to seek while validating container bounds.");
        }
        if (std::fread(bytes, 1, count, file_) != count) {
            return makeError(ErrorCode::IoError, "Unable to read a declared container header from the source snapshot.");
        }
        return success();
    }

    Result<ContainerBoundsReport> scanIsoBmff() {
        if (size_ == 0) {
            return malformed("ISO BMFF input contains no box header", 0);
        }
        std::uint64_t offset = 0;
        while (offset < size_) {
            if (const auto status = nextHeader(); errorIf(status) != nullptr) return *errorIf(status);
            const auto remaining = size_ - offset;
            if (remaining < 8) {
                return malformed("Incomplete ISO BMFF top-level box header", offset);
            }
            std::array<std::uint8_t, 16> header{};
            if (const auto status = readAt(offset, header.data(), 8); errorIf(status) != nullptr) return *errorIf(status);
            std::uint64_t boxSize = bigEndian(header.data(), 4);
            std::uint64_t headerSize = 8;
            const bool uuid = header[4] == 'u' && header[5] == 'u' && header[6] == 'i' && header[7] == 'd';
            if (boxSize == 1) {
                if (remaining < 16) {
                    return malformed("Incomplete ISO BMFF extended-size box header", offset);
                }
                if (const auto status = readAt(offset + 8, header.data() + 8, 8); errorIf(status) != nullptr) return *errorIf(status);
                boxSize = bigEndian(header.data() + 8, 8);
                headerSize = 16;
            } else if (boxSize == 0) {
                report_.unknownSizeEncountered = true;
                boxSize = remaining;
            }
            if (uuid) headerSize += 16;
            if (boxSize < headerSize) {
                return malformed("ISO BMFF box size is smaller than its header", offset);
            }
            if (boxSize > remaining) {
                return malformed("Finite ISO BMFF box declaration exceeds the physical file size", offset);
            }
            // Subtraction above bounds the addition even for malicious 64-bit sizes.
            offset += boxSize;
        }
        report_.reachedPhysicalEof = true;
        return report_;
    }

    Result<EbmlElement> readEbmlElement(std::uint64_t offset, std::uint64_t parentEnd) {
        if (const auto status = nextHeader(); errorIf(status) != nullptr) return *errorIf(status);
        if (offset >= parentEnd || parentEnd > size_) {
            return malformed("EBML element header exceeds its parent boundary", offset);
        }
        std::array<std::uint8_t, 12> bytes{};
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), parentEnd - offset));
        if (const auto status = readAt(offset, bytes.data(), count); errorIf(status) != nullptr) return *errorIf(status);
        std::size_t idLength = 1;
        std::uint8_t marker = 0x80;
        while (marker != 0 && (bytes[0] & marker) == 0) {
            marker >>= 1U;
            ++idLength;
        }
        if (marker == 0 || idLength > 4 || idLength >= count) {
            return malformed("Invalid or incomplete Matroska EBML element ID", offset);
        }
        const auto id = static_cast<std::uint32_t>(bigEndian(bytes.data(), idLength));
        const auto firstSize = bytes[idLength];
        std::size_t sizeLength = 1;
        marker = 0x80;
        while (marker != 0 && (firstSize & marker) == 0) {
            marker >>= 1U;
            ++sizeLength;
        }
        if (marker == 0 || sizeLength > 8 || idLength + sizeLength > count) {
            return malformed("Invalid or incomplete EBML element size", offset);
        }
        const auto firstData = static_cast<std::uint8_t>(firstSize & static_cast<std::uint8_t>(marker - 1U));
        std::uint64_t dataSize = firstData;
        bool unknown = firstData == static_cast<std::uint8_t>(marker - 1U);
        for (std::size_t index = 1; index < sizeLength; ++index) {
            const auto byte = bytes[idLength + index];
            dataSize = (dataSize << 8U) | byte;
            unknown = unknown && byte == 0xff;
        }
        return EbmlElement{id, offset + idLength + sizeLength, dataSize, unknown};
    }

    Result<std::uint64_t> finiteEnd(const EbmlElement& element, std::uint64_t parentEnd) {
        if (element.unknownSize) {
            return makeError(ErrorCode::InternalError, "An unknown EBML size was passed to finite boundary validation.");
        }
        if (element.dataOffset > parentEnd || element.dataSize > parentEnd - element.dataOffset) {
            return malformed("Finite EBML declaration exceeds its parent or physical file boundary", element.dataOffset);
        }
        return element.dataOffset + element.dataSize;
    }

    Status scanTrackEntry(std::uint64_t offset, std::uint64_t end, TrackNumbers& tracks) {
        bool foundNumber = false;
        while (offset < end) {
            auto decoded = readEbmlElement(offset, end);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto child = std::get<EbmlElement>(decoded);
            if (child.unknownSize) return malformed("Unknown-sized TrackEntry child is not supported by Matroska", offset);
            auto childEnd = finiteEnd(child, end);
            if (const auto* error = errorIf(childEnd)) return *error;
            if (child.id == 0xd7U) {
                if (foundNumber || child.dataSize == 0 || child.dataSize > 8) {
                    return malformed("TrackEntry requires one nonempty unsigned TrackNumber of at most 8 bytes", offset);
                }
                std::array<std::uint8_t, 8> bytes{};
                if (const auto status = readAt(child.dataOffset, bytes.data(), static_cast<std::size_t>(child.dataSize)); errorIf(status) != nullptr) return *errorIf(status);
                const auto number = bigEndian(bytes.data(), static_cast<std::size_t>(child.dataSize));
                if (number == 0) return malformed("Matroska TrackNumber must be nonzero", offset);
                if (tracks.values.size() >= kMaxContainerTrackNumbers) {
                    return makeError(ErrorCode::ResourceExhausted, "Container track-number budget of 4096 was exhausted.");
                }
                tracks.values.push_back(number);
                foundNumber = true;
            }
            offset = std::get<std::uint64_t>(childEnd);
        }
        if (!foundNumber) return malformed("Matroska TrackEntry has no TrackNumber", offset);
        return success();
    }

    Status compareRecurringTracks(std::uint64_t offset, std::uint64_t length, const TrackNumbers& tracks) {
        if (length != tracks.storedSize) {
            return malformed("Recurring Tracks differs in stored length from its first occurrence", offset);
        }
        if (length > kMaxContainerRecurringCompareBytes - recurringCompareBytes_) {
            return makeError(ErrorCode::ResourceExhausted, "Recurring Tracks comparison budget of 67108864 bytes was exhausted.");
        }
        std::array<std::uint8_t, 4096> first{};
        std::array<std::uint8_t, 4096> repeated{};
        for (std::uint64_t compared = 0; compared < length;) {
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(first.size(), length - compared));
            recurringCompareBytes_ += count;
            if (const auto status = readAt(tracks.storedOffset + compared, first.data(), count); errorIf(status) != nullptr) return *errorIf(status);
            if (const auto status = readAt(offset + compared, repeated.data(), count); errorIf(status) != nullptr) return *errorIf(status);
            if (!std::equal(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(count), repeated.begin())) {
                return malformed("Recurring Tracks is not byte-identical to its first occurrence", offset + compared);
            }
            compared += count;
        }
        return success();
    }

    Status scanTracks(std::uint64_t storedOffset, std::uint64_t offset, std::uint64_t end, TrackNumbers& tracks) {
        if (tracks.present) return compareRecurringTracks(storedOffset, end - storedOffset, tracks);
        while (offset < end) {
            auto decoded = readEbmlElement(offset, end);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto child = std::get<EbmlElement>(decoded);
            if (child.unknownSize) return malformed("Unknown-sized Tracks child is not supported by Matroska", offset);
            auto childEnd = finiteEnd(child, end);
            if (const auto* error = errorIf(childEnd)) return *error;
            if (child.id == 0xaeU) {
                if (const auto status = scanTrackEntry(child.dataOffset, std::get<std::uint64_t>(childEnd), tracks); errorIf(status) != nullptr) return *errorIf(status);
            }
            offset = std::get<std::uint64_t>(childEnd);
        }
        if (tracks.values.empty()) return malformed("Matroska Tracks contains no TrackNumber", offset);
        std::sort(tracks.values.begin(), tracks.values.end());
        if (std::adjacent_find(tracks.values.begin(), tracks.values.end()) != tracks.values.end()) {
            return malformed("Matroska Tracks contains duplicate TrackNumbers", offset);
        }
        tracks.present = true;
        tracks.storedOffset = storedOffset;
        tracks.storedSize = end - storedOffset;
        return success();
    }

    Result<std::uint8_t> readLaceByte(std::uint64_t& offset, std::uint64_t end) {
        if (offset >= end) return malformed("Matroska lacing header exceeds its Block boundary", offset);
        if (lacingHeaderBytes_ >= kMaxContainerLacingHeaderBytes) {
            return makeError(ErrorCode::ResourceExhausted, "Container lacing-header budget of 1048576 bytes was exhausted.");
        }
        ++lacingHeaderBytes_;
        std::uint8_t byte = 0;
        if (const auto status = readAt(offset, &byte, 1); errorIf(status) != nullptr) return *errorIf(status);
        ++offset;
        return byte;
    }

    Result<LaceNumber> readLaceNumber(std::uint64_t& offset, std::uint64_t end) {
        auto first = readLaceByte(offset, end);
        if (const auto* error = errorIf(first)) return *error;
        const auto byte = std::get<std::uint8_t>(first);
        std::size_t width = 1;
        std::uint8_t marker = 0x80;
        while (marker != 0 && (byte & marker) == 0) {
            marker >>= 1U;
            ++width;
        }
        if (marker == 0 || width > 8) return malformed("Invalid Matroska lacing VINT", offset - 1);
        std::uint64_t value = byte & static_cast<std::uint8_t>(marker - 1U);
        for (std::size_t index = 1; index < width; ++index) {
            auto next = readLaceByte(offset, end);
            if (const auto* error = errorIf(next)) return *error;
            value = (value << 8U) | std::get<std::uint8_t>(next);
        }
        return LaceNumber{value, width};
    }

    Status scanLacing(std::uint64_t offset, std::uint64_t end, unsigned mode) {
        if (mode == 0) return success();
        auto count = readLaceByte(offset, end);
        if (const auto* error = errorIf(count)) return *error;
        const auto frames = static_cast<unsigned>(std::get<std::uint8_t>(count)) + 1U;
        if (frames < 2) return malformed("A laced Matroska Block must contain at least two frames", offset - 1);
        if (mode == 2) {
            if ((end - offset) % frames != 0) return malformed("Fixed lacing does not divide the remaining Block payload", offset);
            return success();
        }
        std::uint64_t total = 0;
        std::uint64_t previous = 0;
        for (unsigned index = 0; index + 1U < frames; ++index) {
            std::uint64_t frameSize = 0;
            if (mode == 1) {
                for (;;) {
                    auto next = readLaceByte(offset, end);
                    if (const auto* error = errorIf(next)) return *error;
                    const auto byte = std::get<std::uint8_t>(next);
                    // This bounds addition by the physical file size, including
                    // the still-unparsed lacing bytes; the final sum is tighter.
                    if (frameSize > end - offset || byte > end - offset - frameSize) {
                        return malformed("Xiph lacing declares a frame beyond its Block payload", offset);
                    }
                    frameSize += byte;
                    if (byte != 0xff) break;
                }
            } else {
                auto decoded = readLaceNumber(offset, end);
                if (const auto* error = errorIf(decoded)) return *error;
                const auto number = std::get<LaceNumber>(decoded);
                if (index == 0) {
                    frameSize = number.value;
                } else {
                    const auto bias = (std::uint64_t{1} << (7U * number.width - 1U)) - 1U;
                    if (number.value < bias) {
                        const auto decrease = bias - number.value;
                        if (previous < decrease) return malformed("EBML lacing declares a negative frame size", offset);
                        frameSize = previous - decrease;
                    } else {
                        const auto increase = number.value - bias;
                        if (previous > end - offset || increase > end - offset - previous) {
                            return malformed("EBML lacing declares a frame beyond its Block payload", offset);
                        }
                        frameSize = previous + increase;
                    }
                }
                previous = frameSize;
            }
            if (total > end - offset || frameSize > end - offset - total) {
                return malformed("Matroska lacing sizes exceed the remaining Block payload", offset);
            }
            total += frameSize;
        }
        return success();
    }

    Status scanBlock(const EbmlElement& block, bool simple, const TrackNumbers& tracks) {
        if (const auto status = nextHeader(); errorIf(status) != nullptr) return *errorIf(status);
        if (block.dataSize < 4) return malformed("Matroska Block is too short for its track, timestamp, and flags", block.dataOffset);
        std::array<std::uint8_t, 11> bytes{};
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), block.dataSize));
        if (const auto status = readAt(block.dataOffset, bytes.data(), count); errorIf(status) != nullptr) return *errorIf(status);
        std::size_t width = 1;
        std::uint8_t marker = 0x80;
        while (marker != 0 && (bytes[0] & marker) == 0) {
            marker >>= 1U;
            ++width;
        }
        if (marker == 0 || width > 8 || width + 3 > count) {
            return malformed("Invalid or incomplete Matroska Block track VINT", block.dataOffset);
        }
        std::uint64_t track = bytes[0] & static_cast<std::uint8_t>(marker - 1U);
        for (std::size_t index = 1; index < width; ++index) track = (track << 8U) | bytes[index];
        if (track == 0) return malformed("Matroska Block references track zero", block.dataOffset);
        if (tracks.present && !std::binary_search(tracks.values.begin(), tracks.values.end(), track)) {
            return malformed("Matroska Block references an undeclared track", block.dataOffset);
        }
        const auto flags = bytes[width + 2];
        const unsigned reservedMask = simple ? 0x70U : 0xf0U;
        if ((flags & reservedMask) != 0) return malformed("Matroska Block has nonzero reserved flag bits", block.dataOffset);
        return scanLacing(block.dataOffset + width + 3, block.dataOffset + block.dataSize,
            static_cast<unsigned>((flags & 0x06U) >> 1U));
    }

    Status scanBlockGroup(std::uint64_t offset, std::uint64_t end, const TrackNumbers& tracks) {
        while (offset < end) {
            auto decoded = readEbmlElement(offset, end);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto child = std::get<EbmlElement>(decoded);
            if (child.unknownSize) return malformed("Unknown-sized BlockGroup child is not supported by Matroska", offset);
            auto childEnd = finiteEnd(child, end);
            if (const auto* error = errorIf(childEnd)) return *error;
            if (child.id == 0xa1U) {
                if (const auto status = scanBlock(child, false, tracks); errorIf(status) != nullptr) return *errorIf(status);
            }
            offset = std::get<std::uint64_t>(childEnd);
        }
        return success();
    }

    Status scanCluster(std::uint64_t offset, std::uint64_t end, const TrackNumbers& tracks) {
        while (offset < end) {
            auto decoded = readEbmlElement(offset, end);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto child = std::get<EbmlElement>(decoded);
            if (child.unknownSize) return malformed("Unknown-sized Cluster child is not supported by Matroska", offset);
            auto childEnd = finiteEnd(child, end);
            if (const auto* error = errorIf(childEnd)) return *error;
            if (child.id == 0xa3U) {
                if (const auto status = scanBlock(child, true, tracks); errorIf(status) != nullptr) return *errorIf(status);
            } else if (child.id == 0xa0U) {
                if (const auto status = scanBlockGroup(child.dataOffset, std::get<std::uint64_t>(childEnd), tracks); errorIf(status) != nullptr) return *errorIf(status);
            }
            offset = std::get<std::uint64_t>(childEnd);
        }
        return success();
    }

    // Unknown-size direct children terminate the scan. The finite prefix is
    // visited again with the Tracks inventory, without storing packet indexes.
    Result<bool> scanSegmentChildren(std::uint64_t offset, std::uint64_t segmentEnd) {
        const auto start = offset;
        TrackNumbers tracks;
        while (offset < segmentEnd) {
            auto decoded = readEbmlElement(offset, segmentEnd);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto child = std::get<EbmlElement>(decoded);
            if (child.unknownSize) {
                if (child.id == 0x1654ae6bU) return malformed("Unknown-sized Tracks is not supported by Matroska", offset);
                report_.unknownSizeEncountered = true;
                break;
            }
            auto end = finiteEnd(child, segmentEnd);
            if (const auto* error = errorIf(end)) return *error;
            if (child.id == 0x1654ae6bU) {
                if (const auto status = scanTracks(offset, child.dataOffset, std::get<std::uint64_t>(end), tracks); errorIf(status) != nullptr) return *errorIf(status);
            }
            offset = std::get<std::uint64_t>(end);
        }
        const auto checkedPrefixEnd = offset;
        offset = start;
        while (offset < checkedPrefixEnd) {
            auto decoded = readEbmlElement(offset, checkedPrefixEnd);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto child = std::get<EbmlElement>(decoded);
            auto end = finiteEnd(child, checkedPrefixEnd);
            if (const auto* error = errorIf(end)) return *error;
            if (child.id == 0x1f43b675U) {
                if (const auto status = scanCluster(child.dataOffset, std::get<std::uint64_t>(end), tracks); errorIf(status) != nullptr) return *errorIf(status);
            }
            offset = std::get<std::uint64_t>(end);
        }
        return checkedPrefixEnd == segmentEnd;
    }

    Result<ContainerBoundsReport> scanEbml() {
        constexpr std::uint32_t ebmlHeader = 0x1a45dfa3U;
        constexpr std::uint32_t segmentId = 0x18538067U;
        auto first = readEbmlElement(0, size_);
        if (const auto* error = errorIf(first)) return *error;
        const auto header = std::get<EbmlElement>(first);
        if (header.id != ebmlHeader || header.unknownSize) {
            return malformed("Matroska input requires a finite EBML header", 0);
        }
        auto headerEnd = finiteEnd(header, size_);
        if (const auto* error = errorIf(headerEnd)) return *error;
        auto offset = std::get<std::uint64_t>(headerEnd);
        bool sawSegment = false;
        while (offset < size_) {
            auto decoded = readEbmlElement(offset, size_);
            if (const auto* error = errorIf(decoded)) return *error;
            const auto element = std::get<EbmlElement>(decoded);
            if (element.id == segmentId) {
                sawSegment = true;
                if (element.unknownSize) {
                    report_.unknownSizeEncountered = true;
                    return report_;
                }
            } else if (element.unknownSize) {
                return malformed("Unknown-sized EBML root element is not a Segment", offset);
            }
            auto end = finiteEnd(element, size_);
            if (const auto* error = errorIf(end)) return *error;
            if (element.id == segmentId) {
                auto children = scanSegmentChildren(element.dataOffset, std::get<std::uint64_t>(end));
                if (const auto* error = errorIf(children)) return *error;
                if (!std::get<bool>(children)) return report_;
            }
            offset = std::get<std::uint64_t>(end);
        }
        if (!sawSegment) {
            return malformed("No Matroska Segment declaration was found", offset);
        }
        report_.reachedPhysicalEof = true;
        return report_;
    }

    std::FILE* file_;
    std::uint64_t size_;
    std::stop_token stop_;
    ContainerBoundsReport report_;
    std::uint64_t lacingHeaderBytes_{0};
    std::uint64_t recurringCompareBytes_{0};
};

} // namespace

Result<ContainerBoundsReport> validateDeclaredContainerBounds(std::FILE* borrowedFile,
    std::uint64_t physicalSize, ContainerKind kind, std::stop_token stop) {
    if (borrowedFile == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "A borrowed ordinary input file is required for bounds validation.");
    }
    if (physicalSize > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return makeError(ErrorCode::Unsupported, "Container size exceeds supported signed 64-bit file offsets.");
    }
    if (std::ferror(borrowedFile) != 0) {
        return makeError(ErrorCode::IoError, "Input file already has an IO error before container bounds validation.");
    }
    const auto position = tellPosition(borrowedFile);
    if (position < 0) {
        return makeError(ErrorCode::IoError, "Unable to save the input file position for container bounds validation.");
    }
    PositionGuard restore{borrowedFile, position};
    auto result = [&]() -> Result<ContainerBoundsReport> {
        try {
            return Scanner{borrowedFile, physicalSize, kind, stop}.run();
        } catch (const std::bad_alloc&) {
            return makeError(ErrorCode::ResourceExhausted, "Allocation failed while validating container bounds.");
        } catch (const std::exception&) {
            return makeError(ErrorCode::InternalError, "Unexpected exception while validating container bounds.");
        }
    }();
    if (restore.restore() != 0) {
        return makeError(ErrorCode::IoError, "Unable to restore the input file position after container bounds validation.");
    }
    return result;
}

} // namespace acgv::media::detail
