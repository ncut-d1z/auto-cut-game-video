#include "matroska_timing.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <new>
#include <numeric>
#include <optional>
#include <string_view>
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
    PositionGuard(std::FILE* file, std::int64_t position) noexcept : file_(file), position_(position) {}
    ~PositionGuard() {
        if (active_) static_cast<void>(seekAbsolute(file_, position_));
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

// Internal control transfer distinguishes an unsupported qualification scope
// from an actual allocation, IO, cancellation, or finite-boundary error.
struct Unqualified {
    const char* reason;
    bool budget{false};
};

[[noreturn]] void malformed(const char* explanation, std::uint64_t offset) {
    throw makeError(ErrorCode::DecodeError,
        std::string{explanation} + " (container offset " + std::to_string(offset) + ").");
}

std::uint64_t bigEndian(const std::uint8_t* bytes, std::size_t count) noexcept {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < count; ++index) value = (value << 8U) | bytes[index];
    return value;
}

struct Element {
    std::uint32_t id{};
    std::uint64_t offset{};
    std::uint64_t data{};
    std::uint64_t end{};
    [[nodiscard]] std::uint64_t size() const noexcept { return end - data; }
};

struct SignedMagnitude {
    bool negative{};
    std::uint64_t magnitude{};
    bool operator==(const SignedMagnitude&) const = default;
};

struct Track {
    std::uint64_t number{};
    std::uint64_t type{};
    bool clockExact{true};
    bool pcmS16{false};
    std::uint32_t rate{};
    std::int32_t channels{};
    const char* reason{nullptr};
};

struct AudioFields {
    std::optional<double> inputRate{};
    std::optional<double> outputRate{};
    std::optional<std::uint64_t> bitDepth{};
    std::optional<std::uint64_t> channels{};
};

struct ClusterOffsets {
    std::int32_t minimumAudio{0};
    std::int32_t minimumVideo{0};
};

struct BlockHeader {
    std::int32_t relativeTimestamp{};
    std::uint8_t flags{};
    std::uint8_t headerBytes{};
};

class Scanner {
public:
    Scanner(std::FILE* file, std::uint64_t size, std::stop_token stop)
        : file_(file), size_(size), stop_(stop) {}

    Scanner(std::FILE* file, std::uint64_t size, std::stop_token stop,
        const MatroskaVideoBlockVisitor& visitor)
        : file_(file), size_(size), stop_(stop), videoVisitor_(&visitor) {}

    Scanner(std::FILE* file, std::uint64_t size, std::stop_token stop,
        const MatroskaTimelineVisitor& visitor)
        : file_(file), size_(size), stop_(stop), timelineVisitor_(&visitor) {}

    MatroskaTimingReport run() {
        try {
            scanRoot();
            report_.complete = true;
        } catch (const Unqualified& limitation) {
            rejectAll(limitation.reason);
            report_.budgetExhausted = limitation.budget;
        }
        report_.audioClockExact = audioExact_ && report_.ordinaryAudioTracks != 0;
        report_.videoClockExact = videoExact_ && report_.ordinaryVideoTracks != 0;
        return std::move(report_);
    }

    MatroskaVideoTailReport runVideoTail() {
        tail_.timing = run();
        if (!tail_.timing.complete || !tail_.timing.videoClockExact) {
            rejectTail(tail_.timing.reason.empty()
                ? "The complete raw video timing declarations are not qualified."
                : tail_.timing.reason.c_str());
        }
        if (tail_.timing.ordinaryVideoTracks != 1) {
            rejectTail("Video tail qualification requires exactly one ordinary raw video track.");
        }
        if (tail_.videoBlockCount == 0) rejectTail("No raw video Block provides a tail candidate.");
        if (!tail_.lastExplicitDuration || tail_.lastExplicitDuration->ticks <= 0) {
            rejectTail("The last video Block lacks an explicit positive BlockDuration.");
        }
        tail_.qualified = tailExact_ && tail_.lastStart.has_value()
            && tail_.lastExplicitDuration.has_value() && tail_.endExclusive.has_value();
        if (!tail_.qualified) tail_.endExclusive.reset();
        return std::move(tail_);
    }

    MatroskaTimelineReport runTimeline() {
        timeline_.timing = run();
        const auto& timing = timeline_.timing;
        if (!timing.complete || timing.budgetExhausted
            || (timing.ordinaryVideoTracks != 0 && !timing.videoClockExact)
            || (timing.ordinaryAudioTracks != 0 && !timing.audioClockExact)) {
            rejectTimeline(timing.reason.empty()
                ? "The complete ordinary audio/video timing declarations are not qualified."
                : timing.reason.c_str());
        }
        timeline_.qualified = timelineExact_;
        return std::move(timeline_);
    }

private:
    void rejectTimeline(const char* reason) {
        timelineExact_ = false;
        if (timeline_.reason.empty()) timeline_.reason = reason;
    }

    void rejectTail(const char* reason) {
        tailExact_ = false;
        if (tail_.reason.empty()) tail_.reason = reason;
    }

    void remember(const char* reason) {
        if (report_.reason.empty()) report_.reason = reason;
    }

    void rejectAll(const char* reason) {
        audioExact_ = false;
        videoExact_ = false;
        remember(reason);
    }

    void rejectTrack(Track& track, const char* reason) {
        track.clockExact = false;
        if (track.reason == nullptr) track.reason = reason;
        if (track.type == 1) {
            videoExact_ = false;
            remember(track.reason);
        }
        if (track.type == 2) {
            audioExact_ = false;
            remember(track.reason);
        }
    }

    void checkStop() const {
        if (stop_.stop_requested()) throw makeError(ErrorCode::Cancelled, "Matroska raw timing inspection cancelled.");
    }

    void readAt(std::uint64_t offset, std::uint8_t* bytes, std::size_t count) {
        checkStop();
        if (offset > size_ || count > size_ - offset) malformed("Raw timing read exceeds the source snapshot", offset);
        if (count > kMaxMatroskaTimingReadBytes - report_.inspectedBytes) {
            throw Unqualified{"Matroska raw timing read budget of 67108864 bytes was exhausted.", true};
        }
        report_.inspectedBytes += count;
        if (seekAbsolute(file_, static_cast<std::int64_t>(offset)) != 0) {
            throw makeError(ErrorCode::IoError, "Unable to seek during Matroska raw timing inspection.");
        }
        if (std::fread(bytes, 1, count, file_) != count) {
            throw makeError(ErrorCode::IoError, "Unable to read a declared Matroska timing field from the source snapshot.");
        }
    }

    Element element(std::uint64_t offset, std::uint64_t parentEnd) {
        checkStop();
        if (report_.inspectedHeaders >= kMaxMatroskaTimingHeaders) {
            throw Unqualified{"Matroska raw timing header budget of 1048576 was exhausted.", true};
        }
        ++report_.inspectedHeaders;
        if (offset >= parentEnd || parentEnd > size_) malformed("EBML timing header exceeds its parent", offset);
        std::array<std::uint8_t, 12> bytes{};
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), parentEnd - offset));
        readAt(offset, bytes.data(), count);
        std::size_t idWidth = 1;
        std::uint8_t marker = 0x80;
        while (marker != 0 && (bytes[0] & marker) == 0) {
            marker >>= 1U;
            ++idWidth;
        }
        if (marker == 0 || idWidth > 4 || idWidth >= count) malformed("Invalid EBML timing element ID", offset);
        const auto id = static_cast<std::uint32_t>(bigEndian(bytes.data(), idWidth));
        std::size_t sizeWidth = 1;
        marker = 0x80;
        while (marker != 0 && (bytes[idWidth] & marker) == 0) {
            marker >>= 1U;
            ++sizeWidth;
        }
        if (marker == 0 || sizeWidth > 8 || idWidth + sizeWidth > count) {
            malformed("Invalid EBML timing element length", offset);
        }
        std::uint64_t length = bytes[idWidth] & static_cast<std::uint8_t>(marker - 1U);
        bool unknown = length == static_cast<std::uint8_t>(marker - 1U);
        for (std::size_t i = 1; i < sizeWidth; ++i) {
            length = (length << 8U) | bytes[idWidth + i];
            unknown = unknown && bytes[idWidth + i] == 0xff;
        }
        if (unknown) throw Unqualified{"Unknown-sized Matroska declarations are outside raw timing qualification."};
        const auto data = offset + idWidth + sizeWidth;
        if (data > parentEnd || length > parentEnd - data) {
            malformed("Finite Matroska timing declaration exceeds its parent or source snapshot", offset);
        }
        return {id, offset, data, data + length};
    }

    std::uint64_t unsignedValue(const Element& value) {
        if (value.size() > 8) throw Unqualified{"A Matroska timing integer has an unsupported stored width."};
        std::array<std::uint8_t, 8> bytes{};
        if (value.size() != 0) readAt(value.data, bytes.data(), static_cast<std::size_t>(value.size()));
        return bigEndian(bytes.data(), static_cast<std::size_t>(value.size()));
    }

    SignedMagnitude signedValue(const Element& value) {
        const auto bits = unsignedValue(value);
        if (value.size() == 0) return {};
        const auto width = static_cast<unsigned>(value.size() * 8U);
        const bool negative = (bits & (std::uint64_t{1} << (width - 1U))) != 0;
        if (!negative) return {false, bits};
        const auto mask = width == 64 ? std::numeric_limits<std::uint64_t>::max()
                                     : (std::uint64_t{1} << width) - 1U;
        return {true, (bits ^ mask) + 1U};
    }

    double floatValue(const Element& value) {
        static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4);
        static_assert(std::numeric_limits<double>::is_iec559 && sizeof(double) == 8);
        if (value.size() != 4 && value.size() != 8) {
            throw Unqualified{"A Matroska timing float has an unsupported stored width."};
        }
        const auto bits = unsignedValue(value);
        if (value.size() == 4) return static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(bits)));
        return std::bit_cast<double>(bits);
    }

    bool storedEqual(const Element& first, const Element& next) {
        const auto length = first.end - first.offset;
        if (length != next.end - next.offset) return false;
        std::array<std::uint8_t, 4096> left{};
        std::array<std::uint8_t, 4096> right{};
        for (std::uint64_t compared = 0; compared < length;) {
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left.size(), length - compared));
            readAt(first.offset + compared, left.data(), count);
            readAt(next.offset + compared, right.data(), count);
            if (!std::equal(left.begin(), left.begin() + static_cast<std::ptrdiff_t>(count), right.begin())) return false;
            compared += count;
        }
        return true;
    }

    bool textEquals(const Element& value, std::string_view expected) {
        if (value.size() != expected.size()) return false;
        std::array<std::uint8_t, 32> bytes{};
        if (expected.size() > bytes.size()) throw makeError(ErrorCode::InternalError, "Raw timing text comparison exceeds its fixed buffer.");
        readAt(value.data, bytes.data(), expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            if (bytes[i] != static_cast<std::uint8_t>(expected[i])) return false;
        }
        return true;
    }

    template <class Value>
    void setField(std::optional<Value>& slot, Value value, Track& track) {
        if (slot && *slot != value) rejectTrack(track, "Conflicting repeated Matroska track timing fields are unqualified.");
        if (!slot) slot = value;
    }

    void scanAudio(const Element& audio, AudioFields& fields, Track& track) {
        for (auto offset = audio.data; offset < audio.end;) {
            const auto child = element(offset, audio.end);
            if (child.id == 0xb5U) setField(fields.inputRate, floatValue(child), track);
            if (child.id == 0x78b5U) setField(fields.outputRate, floatValue(child), track);
            if (child.id == 0x6264U) setField(fields.bitDepth, unsignedValue(child), track);
            if (timelineVisitor_ != nullptr && child.id == 0x9fU) {
                setField(fields.channels, unsignedValue(child), track);
            }
            offset = child.end;
        }
    }

    void scanTrack(const Element& entry) {
        if (tracks_.size() >= kMaxMatroskaTimingTracks) {
            throw Unqualified{"Matroska raw timing track budget of 4096 was exhausted.", true};
        }
        Track track;
        std::optional<std::uint64_t> number;
        std::optional<std::uint64_t> type;
        std::optional<Element> codec;
        std::optional<Element> audio;
        AudioFields fields;
        bool pcm = false;
        for (auto offset = entry.data; offset < entry.end;) {
            const auto child = element(offset, entry.end);
            switch (child.id) {
            case 0xd7U: setField(number, unsignedValue(child), track); break;
            case 0x83U: setField(type, unsignedValue(child), track); break;
            case 0x86U:
                if (codec && !storedEqual(*codec, child)) rejectTrack(track, "Conflicting repeated CodecID declarations are unqualified.");
                if (!codec) {
                    codec = child;
                    pcm = textEquals(child, "A_PCM/INT/LIT");
                }
                break;
            case 0xe1U:
                if (audio && !storedEqual(*audio, child)) rejectTrack(track, "Conflicting repeated Audio declarations are unqualified.");
                if (!audio) {
                    audio = child;
                    scanAudio(child, fields, track);
                }
                break;
            case 0x23314fU: {
                const auto scale = floatValue(child);
                if (!std::isfinite(scale) || scale != 1.0) {
                    rejectTrack(track, "Nondefault raw TrackTimestampScale is outside exact timing qualification.");
                }
                break;
            }
            case 0x56aaU:
                if (unsignedValue(child) != 0) rejectTrack(track, "Nonzero raw CodecDelay is outside exact timing qualification.");
                break;
            case 0x537fU:
                if (signedValue(child).magnitude != 0) rejectTrack(track, "Nonzero raw TrackOffset is outside exact timing qualification.");
                break;
            case 0x56bbU:
                if (unsignedValue(child) != 0) rejectTrack(track, "Nonzero raw SeekPreRoll is outside exact timing qualification.");
                break;
            case 0xb9U:
                if (unsignedValue(child) != 1) rejectTrack(track, "Disabled or invalid raw track presentation flags are unqualified.");
                break;
            case 0x6d80U:
            case 0xe2U:
            case 0x6624U:
                rejectTrack(track, "Encoded, combined, or translated track semantics are outside raw timing qualification.");
                break;
            default: break;
            }
            offset = child.end;
        }
        if (!number || *number == 0 || !type || *type == 0) {
            throw Unqualified{"A raw Matroska track lacks an unambiguous nonzero number and type."};
        }
        track.number = *number;
        track.type = *type;
        if (std::any_of(tracks_.begin(), tracks_.end(), [&](const Track& known) { return known.number == track.number; })) {
            throw Unqualified{"Duplicate Matroska TrackNumbers prevent exact raw track binding."};
        }
        if (track.type == 2) {
            ++report_.ordinaryAudioTracks;
            const auto inputRate = fields.inputRate.value_or(8000.0);
            const auto outputRate = fields.outputRate.value_or(inputRate);
            const auto maxRate = static_cast<double>(std::numeric_limits<std::int32_t>::max());
            if (!pcm || !audio || fields.bitDepth != std::optional<std::uint64_t>{16}) {
                rejectTrack(track, "An ordinary audio track is outside the raw PCM S16LE timing qualification scope.");
            } else if (!std::isfinite(inputRate) || inputRate <= 0.0 || inputRate > maxRate
                       || std::floor(inputRate) != inputRate || outputRate != inputRate) {
                rejectTrack(track, "Raw PCM sampling and output frequencies are not the same exact positive supported integer.");
            } else {
                track.pcmS16 = true;
                track.rate = static_cast<std::uint32_t>(inputRate);
            }
            if (timelineVisitor_ != nullptr) {
                const auto channels = fields.channels.value_or(1);
                if (channels == 0 || channels > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
                    rejectTrack(track, "Raw PCM Channels is outside the positive supported integer range.");
                } else {
                    track.channels = static_cast<std::int32_t>(channels);
                }
            }
            if (!track.clockExact) {
                audioExact_ = false;
                remember(track.reason);
            }
        } else if (track.type == 1) {
            ++report_.ordinaryVideoTracks;
            if (!track.clockExact) {
                videoExact_ = false;
                remember(track.reason);
            }
        }
        tracks_.push_back(track);
    }

    void scanTracks(const Element& elementTracks) {
        for (auto offset = elementTracks.data; offset < elementTracks.end;) {
            const auto child = element(offset, elementTracks.end);
            if (child.id == 0xaeU) scanTrack(child);
            offset = child.end;
        }
    }

    void scanInfo(const Element& info) {
        std::optional<std::uint64_t> scale;
        for (auto offset = info.data; offset < info.end;) {
            const auto child = element(offset, info.end);
            if (child.id == 0x2ad7b1U) {
                const auto value = unsignedValue(child);
                if (scale && *scale != value) rejectAll("Conflicting raw TimestampScale declarations are unqualified.");
                if (!scale) scale = value;
                if ((videoVisitor_ != nullptr || timelineVisitor_ != nullptr) && scale == value) timestampScale_ = *scale;
                if (value == 0 || value > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
                    rejectAll("Raw TimestampScale is outside the supported exact [1, INT32_MAX]-nanosecond range.");
                }
            } else if (child.id == 0x3cb923U || child.id == 0x3eb923U || child.id == 0x4444U || child.id == 0x6924U) {
                rejectAll("Linked or translated segment timing is outside raw timing qualification.");
            }
            offset = child.end;
        }
    }

    Track& blockTrack(const Element& block, bool simple, ClusterOffsets& offsets,
        BlockHeader* header = nullptr) {
        if (block.size() < 4) malformed("Matroska timing Block is too short", block.offset);
        std::array<std::uint8_t, 11> bytes{};
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), block.size()));
        readAt(block.data, bytes.data(), count);
        std::size_t width = 1;
        std::uint8_t marker = 0x80;
        while (marker != 0 && (bytes[0] & marker) == 0) {
            marker >>= 1U;
            ++width;
        }
        if (marker == 0 || width > 8 || width + 3 > count) malformed("Invalid Matroska timing Block track VINT", block.data);
        std::uint64_t number = bytes[0] & static_cast<std::uint8_t>(marker - 1U);
        for (std::size_t i = 1; i < width; ++i) number = (number << 8U) | bytes[i];
        const auto found = std::lower_bound(tracks_.begin(), tracks_.end(), number,
            [](const Track& track, std::uint64_t desired) { return track.number < desired; });
        if (number == 0 || found == tracks_.end() || found->number != number) {
            malformed("Matroska timing Block references an undeclared track", block.data);
        }
        const auto timestampBits = (static_cast<std::uint32_t>(bytes[width]) << 8U) | bytes[width + 1U];
        const auto timestamp = timestampBits >= 0x8000U
            ? static_cast<std::int32_t>(timestampBits) - 0x10000
            : static_cast<std::int32_t>(timestampBits);
        if (found->type == 1) offsets.minimumVideo = std::min(offsets.minimumVideo, timestamp);
        if (found->type == 2) offsets.minimumAudio = std::min(offsets.minimumAudio, timestamp);
        const auto flags = bytes[width + 2];
        if (header != nullptr) *header = {timestamp, flags, static_cast<std::uint8_t>(width + 3)};
        if ((flags & (simple ? 0x70U : 0xf0U)) != 0) malformed("Matroska timing Block has reserved flag bits", block.data);
        if ((flags & 0x08U) != 0 || (simple && (flags & 0x01U) != 0)) {
            rejectTrack(*found, "Invisible or optionally discarded block presentation is outside raw timing qualification.");
        }
        return *found;
    }

    void visitVideoBlock(const Element& block, Track& track, const BlockHeader& header,
        std::optional<std::uint64_t> clusterTimestamp, std::optional<std::uint64_t> duration) {
        if (videoVisitor_ == nullptr || track.type != 1) return;
        const auto ordinal = tail_.videoBlockCount++;
        tail_.lastStart.reset();
        tail_.lastExplicitDuration.reset();
        tail_.lastBlockOffset = block.offset;
        tail_.endExclusive.reset();
        if ((header.flags & 0x06U) != 0) {
            rejectTail("Laced video Blocks have no supported one-Block/one-frame tail correspondence.");
        }
        if (!tailExact_ || !videoExact_ || !track.clockExact || !clusterTimestamp) return;
        if (*clusterTimestamp > (std::uint64_t{1} << 53U)) {
            rejectTail("Raw Cluster timestamp exceeds the supported exact demuxer integer range.");
            return;
        }
        const auto relative = static_cast<std::int64_t>(header.relativeTimestamp);
        if (relative < 0 && *clusterTimestamp < static_cast<std::uint64_t>(-relative)) {
            rejectTail("Negative absolute raw video Block timestamps have unverified presentation semantics.");
            return;
        }
        // The <=2^53 cluster bound plus a signed 16-bit offset fits int64.
        const auto start = static_cast<std::int64_t>(*clusterTimestamp) + relative;
        if (previousVideoStart_ && start <= *previousVideoStart_) {
            rejectTail("Raw video Block starts are not strictly increasing in physical order.");
            return;
        }
        previousVideoStart_ = start;
        constexpr std::uint64_t nanoseconds = 1'000'000'000;
        const auto divisor = std::gcd(timestampScale_, nanoseconds);
        const Rational timeBase{static_cast<std::int32_t>(timestampScale_ / divisor),
            static_cast<std::int32_t>(nanoseconds / divisor)};
        tail_.lastStart = Timestamp{start, timeBase};
        if (duration) {
            const auto maximum = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
            if (*duration == 0 || *duration > maximum || *duration > maximum - static_cast<std::uint64_t>(start)) {
                rejectTail("An explicit video BlockDuration is zero or its timestamp sum exceeds signed 64-bit ticks.");
                return;
            }
            const auto ticks = static_cast<std::int64_t>(*duration);
            tail_.lastExplicitDuration = Timestamp{ticks, timeBase};
            tail_.endExclusive = Timestamp{start + ticks, timeBase};
        }
        checkStop();
        const MatroskaVideoBlockTiming observation{ordinal, track.number, block.offset,
            *tail_.lastStart, tail_.lastExplicitDuration, true};
        const auto result = (*videoVisitor_)(observation);
        if (const auto* error = errorIf(result)) throw *error;
        checkStop();
    }

    void visitTimelineBlock(const Element& block, const Track& track, const BlockHeader& header,
        std::optional<std::uint64_t> clusterTimestamp, std::optional<std::uint64_t> duration,
        std::optional<SignedMagnitude> padding = {}) {
        if (timelineVisitor_ == nullptr || (track.type != 1 && track.type != 2)) return;
        const auto ordinal = timeline_.blockCount++;
        if ((header.flags & 0x06U) != 0) {
            rejectTimeline("Laced Blocks are outside the one-Block/one-packet whole-timeline correspondence.");
        }
        const bool classExact = track.type == 1 ? videoExact_ : audioExact_;
        if (!timelineExact_ || !classExact || !track.clockExact || !clusterTimestamp) return;
        if (*clusterTimestamp > (std::uint64_t{1} << 53U)) {
            rejectTimeline("Raw Cluster timestamp exceeds the supported exact demuxer integer range.");
            return;
        }
        const auto relative = static_cast<std::int64_t>(header.relativeTimestamp);
        if (relative < 0 && *clusterTimestamp < static_cast<std::uint64_t>(-relative)) {
            rejectTimeline("Negative absolute raw Block timestamps have unverified presentation semantics.");
            return;
        }
        const auto start = static_cast<std::int64_t>(*clusterTimestamp) + relative;
        constexpr std::uint64_t nanoseconds = 1'000'000'000;
        const auto divisor = std::gcd(timestampScale_, nanoseconds);
        const Rational timeBase{static_cast<std::int32_t>(timestampScale_ / divisor),
            static_cast<std::int32_t>(nanoseconds / divisor)};
        MatroskaTimelineBlock observation;
        observation.ordinal = ordinal;
        observation.trackNumber = track.number;
        observation.type = track.type == 1 ? MatroskaTimelineTrackType::Video : MatroskaTimelineTrackType::Audio;
        observation.physicalBlockOffset = block.offset;
        observation.packetPosition = block.data;
        observation.payloadBytes = block.size() - header.headerBytes;
        observation.start = Timestamp{start, timeBase};
        if (duration) {
            if (*duration > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                rejectTimeline("An explicit BlockDuration exceeds the supported signed 64-bit time representation.");
                return;
            }
            observation.explicitDuration = Timestamp{static_cast<std::int64_t>(*duration), timeBase};
        }
        if (track.type == 2) {
            observation.sampleRate = static_cast<std::int32_t>(track.rate);
            observation.channels = track.channels;
            if (padding && padding->magnitude != 0) {
                // scanBlockGroup has already required exact, uint32-safe
                // conversion on this same TrackNumber and sample rate.
                const auto rateDivisor = std::gcd(nanoseconds, static_cast<std::uint64_t>(track.rate));
                const auto samples = (padding->magnitude / (nanoseconds / rateDivisor))
                    * (static_cast<std::uint64_t>(track.rate) / rateDivisor);
                if (padding->negative) observation.leadingDiscardSamples = static_cast<std::uint32_t>(samples);
                else observation.trailingDiscardSamples = static_cast<std::uint32_t>(samples);
            }
        }
        checkStop();
        const auto result = (*timelineVisitor_)(observation);
        if (const auto* error = errorIf(result)) throw *error;
        checkStop();
    }

    void scanBlockGroup(const Element& group, ClusterOffsets& offsets,
        std::optional<std::uint64_t> clusterTimestamp = {}) {
        Track* track = nullptr;
        std::optional<Element> block;
        BlockHeader header;
        std::optional<SignedMagnitude> padding;
        std::optional<std::uint64_t> duration;
        bool ambiguousDuration = false;
        bool references = false;
        bool virtualReferences = false;
        bool unsupported = false;
        for (auto offset = group.data; offset < group.end;) {
            const auto child = element(offset, group.end);
            if (child.id == 0xa1U) {
                if (track != nullptr) throw Unqualified{"A BlockGroup has multiple Blocks and no unambiguous timing binding."};
                track = &blockTrack(child, false, offsets, &header);
                block = child;
            } else if ((videoVisitor_ != nullptr || timelineVisitor_ != nullptr) && child.id == 0x9bU) {
                if (duration) ambiguousDuration = true;
                duration = unsignedValue(child);
            } else if ((videoVisitor_ != nullptr || timelineVisitor_ != nullptr) && (child.id == 0xfbU || child.id == 0xfdU)) {
                references = true;
                if (child.id == 0xfdU) virtualReferences = true;
            } else if (child.id == 0x75a2U) {
                const auto value = signedValue(child);
                if (padding && *padding != value) throw Unqualified{"Conflicting raw DiscardPadding declarations are unqualified."};
                padding = value;
            } else if (child.id == 0xa4U || child.id == 0x75a1U || child.id == 0x8eU || child.id == 0xc8U) {
                unsupported = true;
            }
            offset = child.end;
        }
        if (track == nullptr) throw Unqualified{"A BlockGroup lacks a Block for its raw timing declarations."};
        if (unsupported) rejectTrack(*track, "Block codec-state, additions, or legacy slicing semantics are unqualified.");
        if (track->type == 1 && (ambiguousDuration || references)) {
            rejectTail(ambiguousDuration
                ? "Repeated video BlockDuration declarations are outside unambiguous tail qualification."
                : "Referenced video Blocks are outside the supported independent-frame tail qualification.");
        }
        if (timelineVisitor_ != nullptr && (track->type == 1 || track->type == 2)
            && (ambiguousDuration || virtualReferences)) {
            rejectTimeline(ambiguousDuration
                ? "Repeated BlockDuration declarations are outside unambiguous whole-timeline qualification."
                : "Virtual Block references have unsupported whole-timeline presentation semantics.");
        }
        if (padding && padding->magnitude != 0 && track->type == 1) {
            rejectTrack(*track, "Nonzero raw video DiscardPadding is outside presentation qualification.");
        } else if (padding && padding->magnitude != 0 && track->type == 2) {
            if (!track->pcmS16 || track->rate == 0) {
                rejectTrack(*track, "Raw audio DiscardPadding has no supported exact PCM sample clock.");
            } else {
                constexpr std::uint64_t nanoseconds = 1'000'000'000;
                const auto divisor = std::gcd(nanoseconds, static_cast<std::uint64_t>(track->rate));
                const auto quantum = nanoseconds / divisor;
                if (padding->magnitude % quantum != 0) {
                    rejectTrack(*track, "Raw DiscardPadding is not an exact integer number of PCM samples before FFmpeg rounding.");
                } else {
                    // Matroska's signed nanoseconds are rescaled to int64 by
                    // FFmpeg and then stored in a uint32 skip-samples field.
                    // Exact-but-too-large sample counts must not wrap to zero.
                    const auto samplesPerUnit = static_cast<std::uint64_t>(track->rate) / divisor;
                    const auto units = padding->magnitude / quantum;
                    if (units > std::numeric_limits<std::uint32_t>::max() / samplesPerUnit) {
                        rejectTrack(*track, "Raw DiscardPadding exceeds the exact uint32 FFmpeg skip-samples range.");
                    }
                }
            }
        }
        if (block) {
            visitVideoBlock(*block, *track, header, clusterTimestamp, duration);
            visitTimelineBlock(*block, *track, header, clusterTimestamp, duration, padding);
        }
    }

    void scanCluster(const Element& cluster) {
        std::optional<std::uint64_t> timestamp;
        std::optional<std::uint64_t> videoTimestamp;
        if (videoVisitor_ != nullptr || timelineVisitor_ != nullptr) {
            // Timestamp can legally follow its Blocks. Resolve it without
            // retaining those Blocks; all extra reads use the same budgets.
            for (auto offset = cluster.data; offset < cluster.end;) {
                const auto child = element(offset, cluster.end);
                if (child.id == 0xe7U) {
                    const auto value = unsignedValue(child);
                    if (videoTimestamp && *videoTimestamp != value) {
                        rejectTail("Conflicting raw Cluster timestamps prevent video tail binding.");
                        if (timelineVisitor_ != nullptr) {
                            rejectTimeline("Conflicting raw Cluster timestamps prevent whole-timeline binding.");
                        }
                    }
                    if (!videoTimestamp) videoTimestamp = value;
                }
                offset = child.end;
            }
            if (!videoTimestamp) {
                rejectTail("A Cluster lacks a raw timestamp for video tail binding.");
                if (timelineVisitor_ != nullptr) {
                    rejectTimeline("A Cluster lacks a raw timestamp for whole-timeline binding.");
                }
            }
        }
        ClusterOffsets offsets;
        for (auto offset = cluster.data; offset < cluster.end;) {
            const auto child = element(offset, cluster.end);
            if (child.id == 0xe7U) {
                const auto value = unsignedValue(child);
                if (timestamp && *timestamp != value) rejectAll("Conflicting raw Cluster timestamps are unqualified.");
                if (!timestamp) timestamp = value;
                // FFmpeg's supported Matroska demuxer converts this operand to
                // double even for TrackTimestampScale == 1. Stay in its exact
                // integer range; do not certify its rounded packet timestamp.
                if (value > (std::uint64_t{1} << 53U)) rejectAll("Raw Cluster timestamp exceeds the supported exact demuxer integer range.");
            } else if (child.id == 0xa3U) {
                BlockHeader header;
                auto& track = blockTrack(child, true, offsets, &header);
                visitVideoBlock(child, track, header, videoTimestamp, {});
                visitTimelineBlock(child, track, header, videoTimestamp, {});
            } else if (child.id == 0xa0U) {
                scanBlockGroup(child, offsets, videoTimestamp);
            }
            offset = child.end;
        }
        if (!timestamp) {
            rejectAll("A Cluster lacks a raw timestamp for exact clock qualification.");
            return;
        }
        // Timestamp need not precede the Blocks physically. Retain only each
        // media type's minimum signed 16-bit offset, then test subtraction.
        // A nondefault track scale or nonzero delay was already unqualified.
        const auto precedesZero = [&](std::int32_t relative) {
            return relative < 0 && *timestamp < static_cast<std::uint64_t>(-static_cast<std::int64_t>(relative));
        };
        if (precedesZero(offsets.minimumAudio)) {
            audioExact_ = false;
            remember("Negative absolute raw audio Block timestamps have unverified non-display semantics.");
        }
        if (precedesZero(offsets.minimumVideo)) {
            videoExact_ = false;
            remember("Negative absolute raw video Block timestamps have unverified non-display semantics.");
        }
    }

    void scanSegment(const Element& segment) {
        std::optional<Element> info;
        std::optional<Element> tracks;
        // Resolve the complete TrackNumber inventory before inspecting blocks;
        // a legal Tracks element may physically follow its first Cluster.
        for (auto offset = segment.data; offset < segment.end;) {
            const auto child = element(offset, segment.end);
            if (child.id == 0x1549a966U) {
                if (info && !storedEqual(*info, child)) throw Unqualified{"Recurring Info declarations differ in their stored timing semantics."};
                if (!info) {
                    info = child;
                    scanInfo(child);
                }
            } else if (child.id == 0x1654ae6bU) {
                if (tracks && !storedEqual(*tracks, child)) throw Unqualified{"Recurring Tracks declarations differ in their stored timing semantics."};
                if (!tracks) {
                    tracks = child;
                    scanTracks(child);
                }
            } else if (child.id == 0x1043a770U) {
                rejectAll("Chapter presentation timelines are outside raw timing qualification.");
            }
            offset = child.end;
        }
        if (!info || !tracks || tracks_.empty()) throw Unqualified{"A complete raw Info and Tracks inventory is required for timing qualification."};
        std::sort(tracks_.begin(), tracks_.end(), [](const Track& lhs, const Track& rhs) { return lhs.number < rhs.number; });
        if (videoVisitor_ != nullptr && report_.ordinaryVideoTracks != 1) {
            rejectTail("Video tail qualification requires exactly one ordinary raw video track.");
        }
        for (auto offset = segment.data; offset < segment.end;) {
            const auto child = element(offset, segment.end);
            if (child.id == 0x1f43b675U) scanCluster(child);
            offset = child.end;
        }
    }

    void scanRoot() {
        const auto header = element(0, size_);
        if (header.id != 0x1a45dfa3U) malformed("Raw Matroska timing input lacks an EBML header", 0);
        bool docType = false;
        for (auto offset = header.data; offset < header.end;) {
            const auto child = element(offset, header.end);
            if (child.id == 0x4282U) {
                if (!textEquals(child, "matroska") && !textEquals(child, "webm")) {
                    throw Unqualified{"The raw EBML document type is outside Matroska timing qualification."};
                }
                docType = true;
            }
            offset = child.end;
        }
        if (!docType) throw Unqualified{"A raw Matroska/WebM document type is required for timing qualification."};
        bool sawSegment = false;
        for (auto offset = header.end; offset < size_;) {
            const auto child = element(offset, size_);
            if (child.id == 0x18538067U) {
                if (sawSegment) throw Unqualified{"Multiple Segments are outside raw timing qualification."};
                sawSegment = true;
                scanSegment(child);
            } else if (child.id != 0xecU && child.id != 0xbfU) {
                throw Unqualified{"An additional EBML root declaration is outside raw timing qualification."};
            }
            offset = child.end;
        }
        if (!sawSegment) throw Unqualified{"No finite Segment is available for raw timing qualification."};
    }

    std::FILE* file_;
    std::uint64_t size_;
    std::stop_token stop_;
    MatroskaTimingReport report_{};
    bool audioExact_{true};
    bool videoExact_{true};
    std::vector<Track> tracks_{};
    const MatroskaVideoBlockVisitor* videoVisitor_{nullptr};
    MatroskaVideoTailReport tail_{};
    bool tailExact_{true};
    std::uint64_t timestampScale_{1'000'000};
    std::optional<std::int64_t> previousVideoStart_{};
    const MatroskaTimelineVisitor* timelineVisitor_{nullptr};
    MatroskaTimelineReport timeline_{};
    bool timelineExact_{true};
};

} // namespace

Result<MatroskaTimingReport> inspectMatroskaTiming(
    std::FILE* borrowedFile, std::uint64_t physicalSize, std::stop_token stop) {
    if (borrowedFile == nullptr) return makeError(ErrorCode::InvalidArgument, "A borrowed ordinary input file is required for raw timing inspection.");
    if (physicalSize > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        MatroskaTimingReport report;
        report.reason = "Source size exceeds the supported signed 64-bit timing-inspection offsets.";
        return report;
    }
    if (std::ferror(borrowedFile) != 0) return makeError(ErrorCode::IoError, "Input has an IO error before raw timing inspection.");
    const auto position = tellPosition(borrowedFile);
    if (position < 0) return makeError(ErrorCode::IoError, "Unable to save the input position for raw timing inspection.");
    PositionGuard restore{borrowedFile, position};
    auto result = [&]() -> Result<MatroskaTimingReport> {
        try {
            return Scanner{borrowedFile, physicalSize, stop}.run();
        } catch (const Error& error) {
            return error;
        } catch (const std::bad_alloc&) {
            return makeError(ErrorCode::ResourceExhausted, "Allocation failed during Matroska raw timing inspection.");
        } catch (const std::exception&) {
            return makeError(ErrorCode::InternalError, "Unexpected exception during Matroska raw timing inspection.");
        }
    }();
    if (restore.restore() != 0) return makeError(ErrorCode::IoError, "Unable to restore the input position after raw timing inspection.");
    return result;
}

Result<MatroskaVideoTailReport> inspectMatroskaVideoTail(
    std::FILE* borrowedFile, std::uint64_t physicalSize,
    const MatroskaVideoBlockVisitor& visitor, std::stop_token stop) {
    if (borrowedFile == nullptr || !visitor) {
        return makeError(ErrorCode::InvalidArgument, "A borrowed ordinary input file and visitor are required for video tail inspection.");
    }
    if (physicalSize > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        MatroskaVideoTailReport report;
        report.reason = "Source size exceeds the supported signed 64-bit video-tail inspection offsets.";
        return report;
    }
    if (std::ferror(borrowedFile) != 0) return makeError(ErrorCode::IoError, "Input has an IO error before video tail inspection.");
    const auto position = tellPosition(borrowedFile);
    if (position < 0) return makeError(ErrorCode::IoError, "Unable to save the input position for video tail inspection.");
    PositionGuard restore{borrowedFile, position};
    auto result = [&]() -> Result<MatroskaVideoTailReport> {
        try {
            return Scanner{borrowedFile, physicalSize, stop, visitor}.runVideoTail();
        } catch (const Error& error) {
            return error;
        } catch (const std::bad_alloc&) {
            return makeError(ErrorCode::ResourceExhausted, "Allocation failed during Matroska video tail inspection.");
        } catch (const std::exception&) {
            return makeError(ErrorCode::InternalError, "Unexpected exception during Matroska video tail inspection.");
        }
    }();
    if (restore.restore() != 0) return makeError(ErrorCode::IoError, "Unable to restore the input position after video tail inspection.");
    return result;
}

Result<MatroskaTimelineReport> inspectMatroskaTimeline(
    std::FILE* borrowedFile, std::uint64_t physicalSize,
    const MatroskaTimelineVisitor& visitor, std::stop_token stop) {
    if (borrowedFile == nullptr || !visitor) {
        return makeError(ErrorCode::InvalidArgument, "A borrowed ordinary input file and visitor are required for whole-timeline inspection.");
    }
    if (physicalSize > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        MatroskaTimelineReport report;
        report.reason = "Source size exceeds the supported signed 64-bit whole-timeline inspection offsets.";
        return report;
    }
    if (std::ferror(borrowedFile) != 0) return makeError(ErrorCode::IoError, "Input has an IO error before whole-timeline inspection.");
    const auto position = tellPosition(borrowedFile);
    if (position < 0) return makeError(ErrorCode::IoError, "Unable to save the input position for whole-timeline inspection.");
    PositionGuard restore{borrowedFile, position};
    auto result = [&]() -> Result<MatroskaTimelineReport> {
        try {
            return Scanner{borrowedFile, physicalSize, stop, visitor}.runTimeline();
        } catch (const Error& error) {
            return error;
        } catch (const std::bad_alloc&) {
            return makeError(ErrorCode::ResourceExhausted, "Allocation failed during Matroska whole-timeline inspection.");
        } catch (const std::exception&) {
            return makeError(ErrorCode::InternalError, "Unexpected exception during Matroska whole-timeline inspection.");
        }
    }();
    if (restore.restore() != 0) return makeError(ErrorCode::IoError, "Unable to restore the input position after whole-timeline inspection.");
    return result;
}

} // namespace acgv::media::detail
