#include "acgv/media/timeline_evidence.hpp"
#include "ffmpeg_internal.hpp"

extern "C" {
#include <libavutil/intreadwrite.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <numeric>

namespace acgv::media {
namespace {

bool ordinaryAv(const StreamInfo& stream) noexcept {
    return !stream.attachedPicture && (stream.type == MediaType::Video || stream.type == MediaType::Audio);
}

bool sameSnapshot(const MediaInfo& expected, const MediaInfo& actual) noexcept {
    if (expected.sourceId != actual.sourceId || expected.timelineRevision != actual.timelineRevision
        || expected.sourcePath != actual.sourcePath || expected.fileSize != actual.fileSize
        || expected.fileIdentity != actual.fileIdentity || expected.lastModified != actual.lastModified
        || expected.containerName != actual.containerName || expected.streams.size() != actual.streams.size()) return false;
    for (std::size_t i = 0; i < expected.streams.size(); ++i) {
        const auto& lhs = expected.streams[i];
        const auto& rhs = actual.streams[i];
        if (lhs.index != rhs.index || lhs.type != rhs.type || lhs.attachedPicture != rhs.attachedPicture
            || lhs.codecId != rhs.codecId || lhs.codecName != rhs.codecName || lhs.timeBase != rhs.timeBase
            || lhs.width != rhs.width || lhs.height != rhs.height || lhs.sampleRate != rhs.sampleRate
            || lhs.channels != rhs.channels) return false;
    }
    return true;
}

void unresolved(StreamTimelineEvidence& evidence, StreamTimelineState state, const std::string& reason) {
    evidence.state = state;
    evidence.reason = reason;
}

void exhaust(StreamTimelineEvidence& evidence, TimelineEvidenceReport& report, const char* reason) {
    report.budgetExhausted = true;
    unresolved(evidence, StreamTimelineState::BudgetExhausted, reason);
}

struct NativeRecord {
    detail::MatroskaTimelineBlock block{};
    std::optional<std::int32_t> matchedStream{};
    bool decoded{false};
    NativeRecord* nextPending{nullptr};
};

// Fixed pages keep record addresses stable for the bounded in-flight decoder
// queue. Each stream has a forward cursor, so lookup is O(raw Blocks), without
// an unaccounted hash table or an O(frames squared) positional search.
class NativeRecords {
    struct Page {
        std::array<NativeRecord, 256> records{};
        std::size_t used{};
        std::unique_ptr<Page> next{};
    };
public:
    class Cursor {
    public:
        explicit Cursor(Page* page) : page_(page) {}
        NativeRecord* next() noexcept {
            if (page_ == nullptr) return nullptr;
            auto* result = &page_->records[offset_++];
            if (offset_ == page_->used) { page_ = page_->next.get(); offset_ = 0; }
            return result;
        }
        NativeRecord* findForward(std::uint64_t position) noexcept {
            while (page_ != nullptr) {
                const auto current = page_->records[offset_].block.packetPosition;
                if (current > position) return nullptr;
                auto* record = next();
                if (current == position) return record;
            }
            return nullptr;
        }
    private:
        Page* page_;
        std::size_t offset_{};
    };

    ~NativeRecords() {
        while (first_) { auto next = std::move(first_->next); first_ = std::move(next); }
    }
    bool append(const detail::MatroskaTimelineBlock& block, const TimelineEvidenceBudget& budget) {
        if (count_ == budget.maxNativeBlocks) return false;
        if (last_ == nullptr || last_->used == last_->records.size()) {
            if (sizeof(Page) > budget.maxNativeBlockBytes - allocatedBytes_) return false;
            auto page = std::make_unique<Page>();
            auto* added = page.get();
            if (last_) last_->next = std::move(page);
            else first_ = std::move(page);
            last_ = added;
            allocatedBytes_ += sizeof(Page);
        }
        last_->records[last_->used++].block = block;
        ++count_;
        return true;
    }
    [[nodiscard]] Cursor cursor() noexcept { return Cursor{first_.get()}; }
    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
    [[nodiscard]] std::uint64_t bytes() const noexcept { return allocatedBytes_; }
private:
    std::unique_ptr<Page> first_{};
    Page* last_{};
    std::uint64_t count_{};
    std::uint64_t allocatedBytes_{};
};

Status frameWithinLimit(const AVFrame& frame, std::uint64_t limit) {
    std::uint64_t bytes = 0;
    const auto account = [&](const AVBufferRef* buffer) {
        if (buffer == nullptr) return true;
        const auto size = static_cast<std::uint64_t>(buffer->size);
        if (size > limit - bytes) return false;
        bytes += size;
        return true;
    };
    for (const auto* buffer : frame.buf) {
        if (!account(buffer)) return makeError(ErrorCode::ResourceExhausted, "Decoded timeline frame exceeds its native buffer limit.");
    }
    if (frame.nb_extended_buf < 0 || (frame.nb_extended_buf != 0 && frame.extended_buf == nullptr)) {
        return makeError(ErrorCode::DecodeError, "Decoded timeline frame has an invalid extended-buffer list.");
    }
    for (int i = 0; i < frame.nb_extended_buf; ++i) {
        if (!account(frame.extended_buf[i])) return makeError(ErrorCode::ResourceExhausted, "Decoded timeline frame exceeds its native buffer limit.");
    }
    return success();
}

bool equalTime(Timestamp lhs, Timestamp rhs) {
    const auto compared = compareTimestamps(lhs, rhs);
    return !errorIf(compared) && std::get<std::strong_ordering>(compared) == 0;
}

Result<Timestamp> addSamples(Timestamp raw, std::uint64_t offset, std::int32_t rate) {
    if (offset == 0) return raw;
    if (rate <= 0 || offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return makeError(ErrorCode::TimestampUnreliable, "Unsupported exact sample-time operands.");
    }
    const auto baseDen = static_cast<std::uint64_t>(raw.timeBase.den / std::gcd(raw.timeBase.num, raw.timeBase.den));
    const auto magnitude = raw.ticks < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(raw.ticks)
                                      : static_cast<std::uint64_t>(raw.ticks);
    const auto rawDen = baseDen / std::gcd(baseDen, magnitude);
    const auto sampleRate = static_cast<std::uint64_t>(rate);
    const auto offsetDen = sampleRate / std::gcd(offset, sampleRate);
    const auto denominator = (rawDen / std::gcd(rawDen, offsetDen)) * offsetDen;
    if (denominator > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
        return makeError(ErrorCode::TimestampUnreliable, "The exact sample time needs a time base outside the supported integer range.");
    }
    return subtractTimestamps(raw, Timestamp{-static_cast<std::int64_t>(offset), {1, rate}},
        {1, static_cast<std::int32_t>(denominator)}, Rounding::Exact);
}

bool skipMatches(const std::uint8_t* data, std::size_t size, const detail::MatroskaTimelineBlock& block) {
    if (data == nullptr) return block.leadingDiscardSamples == 0 && block.trailingDiscardSamples == 0;
    return size >= 10 && AV_RL32(data) == block.leadingDiscardSamples
        && AV_RL32(data + 4) == block.trailingDiscardSamples && data[8] <= 1 && data[9] <= 1;
}

Status addCount(std::uint64_t& count, std::uint64_t amount) {
    if (amount > std::numeric_limits<std::uint64_t>::max() - count) {
        return makeError(ErrorCode::ResourceExhausted, "A timeline evidence counter exceeded its integer range.");
    }
    count += amount;
    return success();
}

Result<bool> inspectFrame(StreamTimelineEvidence& evidence, NativeRecord& record,
    const AVFrame& frame, const AVCodecContext& codec, const AVCodecParameters& parameters,
    Rational base, std::optional<Timestamp>& highWater) {
    const auto unknown = [&](const char* reason) -> Result<bool> {
        unresolved(evidence, StreamTimelineState::Unknown, reason);
        return false;
    };
    const auto& block = record.block;
    const auto pts = detail::optionalPts(frame.pts);
    const auto best = detail::optionalPts(frame.best_effort_timestamp);
    if (!pts) {
        evidence.issues = evidence.issues | FrameTimeIssue::Missing;
        return unknown("A decoded frame has no original PTS; the complete presentation minimum is unknown.");
    }
    if (best && best != pts) {
        evidence.issues = evidence.issues | FrameTimeIssue::ConflictingTimestamps;
        return unknown("Original and best-effort PTS disagree during the full timeline audit.");
    }
    const Timestamp raw{*pts, base};
    if (!equalTime(raw, block.start)) return unknown("Decoded original PTS disagrees with its exact native Block timestamp.");
    if (frame.time_base.num != 0) {
        const auto declared = detail::optionalRational(frame.time_base);
        if (!declared || !equalTime(Timestamp{1, *declared}, Timestamp{1, base})) {
            return unknown("Decoded and stream time bases disagree during the full timeline audit.");
        }
    }
    if ((frame.flags & AV_FRAME_FLAG_DISCARD) != 0) {
        return unknown("A decoder-discarded frame has unverified presentation semantics.");
    }
    if (highWater) {
        const auto compared = compareTimestamps(raw, *highWater);
        if (errorIf(compared)) return *errorIf(compared);
        const auto order = std::get<std::strong_ordering>(compared);
        if (order == 0) evidence.issues = evidence.issues | FrameTimeIssue::Duplicate;
        else if (order < 0) evidence.issues = evidence.issues | FrameTimeIssue::Reversed;
        else highWater = raw;
    } else highWater = raw;

    AuditedPresentation start{evidence.decodedFrames - 1, *pts, best, base, 0, 0, 0, raw, block.physicalBlockOffset};
    std::optional<AuditedPresentation> end;
    if (evidence.type == MediaType::Audio) {
        if (frame.nb_samples <= 0 || frame.sample_rate <= 0 || frame.sample_rate != parameters.sample_rate
            || codec.sample_rate != frame.sample_rate || frame.sample_rate != block.sampleRate
            || frame.format != AV_SAMPLE_FMT_S16 || frame.ch_layout.nb_channels != parameters.ch_layout.nb_channels
            || frame.ch_layout.nb_channels != block.channels || block.channels <= 0
            || av_channel_layout_compare(&frame.ch_layout, &parameters.ch_layout) != 0
            || parameters.initial_padding != 0 || parameters.trailing_padding != 0
            || parameters.seek_preroll != 0 || codec.delay != 0) {
            return unknown("PCM decoded layout, rate, format or delay disagrees with the qualified native stream.");
        }
        const auto samples = static_cast<std::uint64_t>(frame.nb_samples);
        const auto sampleBytes = static_cast<std::uint64_t>(block.channels) * 2;
        if (block.payloadBytes % sampleBytes != 0 || block.payloadBytes / sampleBytes != samples) {
            return unknown("PCM payload extent and decoded sample count lack one-Block/one-frame correspondence.");
        }
        if (block.explicitDuration && !equalTime(*block.explicitDuration,
                Timestamp{static_cast<std::int64_t>(samples), {1, frame.sample_rate}})) {
            return unknown("Explicit PCM BlockDuration disagrees with the complete decoded sample extent.");
        }
        const auto* side = av_frame_get_side_data(&frame, AV_FRAME_DATA_SKIP_SAMPLES);
        if (side && (side->size < 10 || side->data == nullptr)) {
            return makeError(ErrorCode::DecodeError, "Audio frame skip data is shorter than its required ten bytes.");
        }
        if (!skipMatches(side ? side->data : nullptr, side ? side->size : 0, block)) {
            return unknown("Decoded PCM skip instructions disagree with exact native DiscardPadding.");
        }
        const auto leading = static_cast<std::uint64_t>(block.leadingDiscardSamples);
        const auto trailing = static_cast<std::uint64_t>(block.trailingDiscardSamples);
        if (leading > samples || trailing > samples - leading) {
            return unknown("PCM sample discard extends outside its matched native Block.");
        }
        if (const auto status = addCount(evidence.leadingSamplesDiscarded, leading); errorIf(status)) return *errorIf(status);
        if (const auto status = addCount(evidence.trailingSamplesDiscarded, trailing); errorIf(status)) return *errorIf(status);
        record.decoded = true;
        if (leading + trailing == samples) return true;
        const auto first = addSamples(raw, leading, frame.sample_rate);
        const auto last = addSamples(raw, samples - trailing, frame.sample_rate);
        if (errorIf(first) || errorIf(last)) return unknown("An exact PCM presentation boundary is outside the supported rational time range.");
        start.sampleOffset = leading;
        start.decodedSamples = samples;
        start.sampleRate = frame.sample_rate;
        start.time = std::get<Timestamp>(first);
        end = start;
        end->sampleOffset = samples - trailing;
        end->time = std::get<Timestamp>(last);
        if (const auto status = addCount(evidence.validSamples, samples - leading - trailing); errorIf(status)) return *errorIf(status);
        if (evidence.maximumAudioEnd) {
            const auto compared = compareTimestamps(start.time, evidence.maximumAudioEnd->time);
            if (errorIf(compared)) return *errorIf(compared);
            if (std::get<std::strong_ordering>(compared) < 0) evidence.audioIntervalsNotOrdered = true;
        }
    }
    if (!evidence.firstPresentation) evidence.firstPresentation = start;
    if (!evidence.minimumPresentation) evidence.minimumPresentation = start;
    else {
        const auto compared = compareTimestamps(start.time, evidence.minimumPresentation->time);
        if (errorIf(compared)) return *errorIf(compared);
        if (std::get<std::strong_ordering>(compared) < 0) evidence.minimumPresentation = start;
    }
    if (end) {
        if (!evidence.maximumAudioEnd) evidence.maximumAudioEnd = end;
        else {
            const auto compared = compareTimestamps(end->time, evidence.maximumAudioEnd->time);
            if (errorIf(compared)) return *errorIf(compared);
            if (std::get<std::strong_ordering>(compared) > 0) evidence.maximumAudioEnd = end;
        }
    }
    ++evidence.validPresentations;
    record.decoded = true;
    return true;
}

Status scanStream(const SourceSpec& source, const TimelineEvidenceOptions& options, std::stop_token stop,
    NativeRecords& records, TimelineEvidenceReport& report, StreamTimelineEvidence& evidence) {
    auto opened = detail::InputSession::open(source, options.reader, stop);
    if (errorIf(opened)) return *errorIf(opened);
    auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
    const auto metadata = input->metadata();
    if (errorIf(metadata)) return *errorIf(metadata);
    if (!sameSnapshot(report.sourceSnapshot, std::get<MediaInfo>(metadata))) {
        return makeError(ErrorCode::Conflict, "SourceChanged: source or stream inventory changed during the complete timeline audit.");
    }
    const auto finish = [&]() { return input->checkState(); };
    const auto unknown = [&](const char* reason) {
        unresolved(evidence, StreamTimelineState::Unknown, reason);
        return finish();
    };
    if (evidence.streamIndex < 0 || static_cast<unsigned int>(evidence.streamIndex) >= input->format()->nb_streams) {
        return makeError(ErrorCode::Conflict, "SourceChanged: a timeline stream no longer exists.");
    }
    const auto* stream = input->format()->streams[evidence.streamIndex];
    const auto* parameters = stream->codecpar;
    const auto base = detail::optionalRational(stream->time_base);
    if (!base) return unknown("A timeline stream has no valid presentation time base.");
    const bool audio = evidence.type == MediaType::Audio;
    const auto* decoder = avcodec_find_decoder(parameters->codec_id);
    if (decoder == nullptr) {
        unresolved(evidence, StreamTimelineState::Unsupported, "A CPU decoder is unavailable for the qualified timeline codec.");
        return finish();
    }
    if (audio && (parameters->initial_padding != 0 || parameters->trailing_padding != 0
        || parameters->seek_preroll != 0 || parameters->sample_rate <= 0 || parameters->ch_layout.nb_channels <= 0)) {
        return unknown("PCM codec padding, preroll or stream parameters have unverified presentation semantics.");
    }
    detail::CodecPtr codec{avcodec_alloc_context3(decoder)};
    detail::PacketPtr packet{av_packet_alloc()};
    detail::FramePtr frame{av_frame_alloc()};
    if (!codec || !packet || !frame) return makeError(ErrorCode::ResourceExhausted, "Unable to allocate timeline decoder resources.");
    const int copied = avcodec_parameters_to_context(codec.get(), parameters);
    if (copied < 0) return detail::ffmpegError(ErrorCode::DecodeError, "Copy timeline decoder parameters", copied);
    codec->pkt_timebase = stream->time_base;
    codec->thread_count = options.reader.decoderThreads;
    codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    codec->error_concealment = 0;
    if (audio) codec->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;
    const int initialized = avcodec_open2(codec.get(), decoder, nullptr);
    if (const auto status = finish(); errorIf(status)) return *errorIf(status);
    if (initialized < 0) return detail::ffmpegError(ErrorCode::DecodeError, "Open timeline CPU decoder", initialized);

    auto cursor = records.cursor();
    NativeRecord* pendingPacket = nullptr;
    NativeRecord* firstPendingFrame = nullptr;
    NativeRecord* lastPendingFrame = nullptr;
    bool demuxEnded = false;
    bool flushSent = false;
    std::optional<Timestamp> highWater;
    for (;;) {
        if (const auto status = finish(); errorIf(status)) return *errorIf(status);
        const int received = avcodec_receive_frame(codec.get(), frame.get());
        if (received == 0) {
            if (report.decodedFrames == options.budget.maxDecodedFrames) {
                exhaust(evidence, report, "Aggregate decoded-frame audit budget was exhausted.");
                return finish();
            }
            ++report.decodedFrames;
            ++evidence.decodedFrames;
            if ((frame->flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame->decode_error_flags != 0) {
                return makeError(ErrorCode::DecodeError, "Decoder reported a corrupt or concealed timeline frame.");
            }
            if (const auto status = frameWithinLimit(*frame, options.budget.maxDecodedFrameBytes); errorIf(status)) return *errorIf(status);
            if (firstPendingFrame == nullptr) return unknown("Decoder produced a frame without a matched native Block.");
            auto* record = firstPendingFrame;
            firstPendingFrame = record->nextPending;
            if (firstPendingFrame == nullptr) lastPendingFrame = nullptr;
            record->nextPending = nullptr;
            const auto inspected = inspectFrame(evidence, *record, *frame, *codec, *parameters, *base, highWater);
            av_frame_unref(frame.get());
            if (const auto status = finish(); errorIf(status)) return *errorIf(status);
            if (errorIf(inspected)) return *errorIf(inspected);
            if (!std::get<bool>(inspected)) return finish();
            continue;
        }
        if (received == AVERROR_EOF) {
            if (!demuxEnded || !flushSent) return makeError(ErrorCode::DecodeError, "Timeline decoder reached EOF without a true drained demux EOF.");
            evidence.decoderDrained = true;
            if (firstPendingFrame != nullptr || evidence.packetsMatched != evidence.decodedFrames) {
                return unknown("Not every matched native Block produced exactly one decoded frame.");
            }
            evidence.state = evidence.validPresentations == 0 ? StreamTimelineState::EmptyAtEof : StreamTimelineState::Complete;
            evidence.reason.clear();
            return finish();
        }
        if (received != AVERROR(EAGAIN)) return detail::ffmpegError(ErrorCode::DecodeError, "Receive timeline frame", received);
        if (flushSent) return makeError(ErrorCode::DecodeError, "Timeline decoder requested input after accepting its final drain packet.");
        if (pendingPacket != nullptr) {
            const int sent = avcodec_send_packet(codec.get(), packet.get());
            if (sent == AVERROR(EAGAIN)) return makeError(ErrorCode::DecodeError, "Timeline decoder made no progress with its packet retained.");
            if (sent < 0) return detail::ffmpegError(ErrorCode::DecodeError, "Send timeline packet", sent);
            pendingPacket->matchedStream = evidence.streamIndex;
            if (lastPendingFrame) lastPendingFrame->nextPending = pendingPacket;
            else firstPendingFrame = pendingPacket;
            lastPendingFrame = pendingPacket;
            ++evidence.packetsMatched;
            pendingPacket = nullptr;
            av_packet_unref(packet.get());
            continue;
        }
        if (demuxEnded) {
            const int sent = avcodec_send_packet(codec.get(), nullptr);
            if (sent < 0 && sent != AVERROR_EOF) return detail::ffmpegError(ErrorCode::DecodeError, "Drain timeline decoder", sent);
            flushSent = true;
            continue;
        }
        const int read = av_read_frame(input->format(), packet.get());
        if (const auto status = finish(); errorIf(status)) return *errorIf(status);
        if (read == AVERROR_EOF) { demuxEnded = true; evidence.demuxEof = true; continue; }
        if (read < 0) return detail::ffmpegError(ErrorCode::IoError, "Read timeline packet", read);
        if (report.packetsAdmitted == options.budget.maxPackets) {
            exhaust(evidence, report, "Aggregate compressed-packet audit budget was exhausted.");
            return finish();
        }
        ++report.packetsAdmitted;
        if (packet->size < 0 || (packet->size != 0 && packet->data == nullptr)) {
            return makeError(ErrorCode::DecodeError, "Demuxer returned an invalid timeline packet extent.");
        }
        const auto bytes = static_cast<std::uint64_t>(packet->size);
        if (bytes > options.budget.maxPacketBytes - report.packetBytesAdmitted) {
            exhaust(evidence, report, "Aggregate compressed-payload audit byte budget was exhausted.");
            return finish();
        }
        report.packetBytesAdmitted += bytes;
        if (packet->stream_index != evidence.streamIndex) { av_packet_unref(packet.get()); continue; }
        if ((packet->flags & AV_PKT_FLAG_CORRUPT) != 0 || packet->size == 0) {
            return makeError(ErrorCode::DecodeError, "Selected timeline packet is corrupt or has no coded payload.");
        }
        if (packet->pos < 0 || (packet->flags & AV_PKT_FLAG_DISCARD) != 0) {
            return unknown("A selected packet lacks a physical Block position or has unverified discard semantics.");
        }
        auto* record = cursor.findForward(static_cast<std::uint64_t>(packet->pos));
        const auto type = audio ? detail::MatroskaTimelineTrackType::Audio : detail::MatroskaTimelineTrackType::Video;
        if (record == nullptr || record->matchedStream || record->block.type != type || record->block.payloadBytes != bytes) {
            return unknown("Native Block position, type or payload size does not match the selected packet exactly once.");
        }
        if (evidence.rawTrackNumber && *evidence.rawTrackNumber != record->block.trackNumber) {
            return unknown("A decoded stream maps to more than one native TrackNumber.");
        }
        for (const auto& other : report.streams) {
            if (other.streamIndex != evidence.streamIndex && other.rawTrackNumber == record->block.trackNumber) {
                return unknown("A native TrackNumber maps to more than one decoded stream.");
            }
        }
        evidence.rawTrackNumber = record->block.trackNumber;
        const auto pts = detail::optionalPts(packet->pts);
        if (!pts) {
            evidence.issues = evidence.issues | FrameTimeIssue::Missing;
            return unknown("A selected packet lacks original presentation time.");
        }
        if (!equalTime(Timestamp{*pts, *base}, record->block.start)) {
            return unknown("Demuxed packet PTS disagrees with its exact native Block timestamp.");
        }
        if (audio) {
            std::size_t sideSize = 0;
            const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &sideSize);
            if (side && sideSize < 10) return makeError(ErrorCode::DecodeError, "Audio packet skip data is shorter than its required ten bytes.");
            if (!skipMatches(side, sideSize, record->block)) return unknown("Demuxed PCM skip instructions disagree with exact native DiscardPadding.");
        }
        pendingPacket = record;
    }
}

} // namespace

Result<CollectedTimelineEvidence> collectTimelineEvidenceSnapshot(const SourceSpec& source,
    TimelineEvidenceOptions options, std::stop_token stop) {
    try {
        auto opened = detail::InputSession::open(source, options.reader, stop);
        if (errorIf(opened)) return *errorIf(opened);
        auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
        auto metadata = input->metadata();
        if (errorIf(metadata)) return *errorIf(metadata);
        TimelineEvidenceReport report{std::get<MediaInfo>(std::move(metadata)), {}};
        const auto count = static_cast<std::uint64_t>(std::count_if(report.sourceSnapshot.streams.begin(), report.sourceSnapshot.streams.end(), ordinaryAv));
        if (count > options.budget.maxOrdinaryStreams) return makeError(ErrorCode::ResourceExhausted, "Ordinary stream count exceeds the timeline evidence budget.");
        report.streams.reserve(static_cast<std::size_t>(count));
        const bool matroska = input->format()->iformat == av_find_input_format("matroska")
            || input->format()->iformat == av_find_input_format("webm");
        for (const auto& stream : report.sourceSnapshot.streams) {
            if (!ordinaryAv(stream)) continue;
            StreamTimelineEvidence evidence;
            evidence.streamIndex = stream.index;
            evidence.type = stream.type;
            const auto supported = stream.type == MediaType::Video ? AV_CODEC_ID_FFV1 : AV_CODEC_ID_PCM_S16LE;
            if (!matroska || stream.codecId != supported) {
                unresolved(evidence, StreamTimelineState::Unsupported,
                    "Complete presentation auditing currently requires finite Matroska with FFV1 video and PCM S16LE audio.");
            }
            report.streams.push_back(std::move(evidence));
        }
        NativeRecords records;
        if (matroska) {
            bool storageExhausted = false;
            std::optional<std::uint64_t> previousPosition;
            std::optional<std::uint64_t> previousOrdinal;
            const auto visitor = [&](const detail::MatroskaTimelineBlock& block) -> Status {
                if ((previousOrdinal && block.ordinal <= *previousOrdinal)
                    || (previousPosition && block.packetPosition <= *previousPosition)) {
                    return makeError(ErrorCode::InternalError, "Native timeline visitor returned inconsistent ordinal or physical order.");
                }
                if (!records.append(block, options.budget)) {
                    storageExhausted = true;
                    return makeError(ErrorCode::ResourceExhausted, "Native Block evidence storage budget was exhausted.");
                }
                previousPosition = block.packetPosition;
                previousOrdinal = block.ordinal;
                return success();
            };
            auto inspected = input->timelineBlocks(visitor);
            report.nativeBlocks = records.count();
            report.nativeBlockBytes = records.bytes();
            if (errorIf(inspected) && (!storageExhausted || errorIf(inspected)->code != ErrorCode::ResourceExhausted)) {
                return *errorIf(inspected);
            }
            std::string limitation;
            if (storageExhausted) {
                report.budgetExhausted = true;
                limitation = "Native Block evidence storage budget was exhausted.";
            } else {
                const auto& policy = std::get<detail::MatroskaTimelineReport>(inspected);
                report.nativeHeadersInspected = policy.timing.inspectedHeaders;
                report.nativeBytesRead = policy.timing.inspectedBytes;
                report.budgetExhausted = policy.timing.budgetExhausted;
                const auto audioCount = static_cast<std::uint64_t>(std::count_if(report.streams.begin(), report.streams.end(),
                    [](const auto& stream) { return stream.type == MediaType::Audio; }));
                report.nativeQualified = policy.qualified && policy.blockCount == records.count()
                    && policy.timing.ordinaryAudioTracks == audioCount
                    && policy.timing.ordinaryVideoTracks == count - audioCount;
                limitation = policy.reason.empty() ? "Native timing declarations or ordinary stream inventory are not fully qualified." : policy.reason;
            }
            if (!report.nativeQualified) {
                for (auto& stream : report.streams) {
                    if (stream.state != StreamTimelineState::Unsupported) unresolved(stream,
                        report.budgetExhausted ? StreamTimelineState::BudgetExhausted : StreamTimelineState::Unknown, limitation);
                }
            }
        }
        if (const auto status = input->checkState(); errorIf(status)) return *errorIf(status);
        input.reset();
        if (report.nativeQualified) {
            for (auto& evidence : report.streams) {
                if (evidence.state == StreamTimelineState::Unsupported) continue;
                if (report.budgetExhausted) {
                    unresolved(evidence, StreamTimelineState::BudgetExhausted, "An earlier stream exhausted the aggregate timeline work budget.");
                    continue;
                }
                const auto scanned = scanStream(source, options, stop, records, report, evidence);
                if (errorIf(scanned)) {
                    auto error = *errorIf(scanned);
                    error.sourceId = source.sourceId.value();
                    error.streamIndex = evidence.streamIndex;
                    return error;
                }
            }
            report.allStreamsComplete = std::all_of(report.streams.begin(), report.streams.end(), [](const auto& stream) {
                return stream.state == StreamTimelineState::Complete || stream.state == StreamTimelineState::EmptyAtEof;
            });
            if (report.allStreamsComplete) {
                auto cursor = records.cursor();
                while (const auto* record = cursor.next()) {
                    if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Complete timeline evidence collection was cancelled.");
                    if (!record->matchedStream || !record->decoded) {
                        report.allStreamsComplete = false;
                        for (auto& stream : report.streams) unresolved(stream, StreamTimelineState::Unknown,
                            "At least one ordinary native Block lacks complete decoded correspondence.");
                        break;
                    }
                }
            }
        }
        if (report.allStreamsComplete) {
            for (const auto& stream : report.streams) {
                if (!stream.minimumPresentation) continue;
                const auto candidate = stream.minimumPresentation->time;
                if (!report.commonMinimum) report.commonMinimum = candidate;
                else {
                    const auto compared = compareTimestamps(candidate, *report.commonMinimum);
                    if (errorIf(compared)) return *errorIf(compared);
                    if (std::get<std::strong_ordering>(compared) < 0) report.commonMinimum = candidate;
                }
            }
        }
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Complete timeline evidence collection was cancelled.");
        if (const auto status = detail::verifySourceSnapshot(report.sourceSnapshot); errorIf(status)) return *errorIf(status);
        auto retained = std::make_shared<const TimelineEvidenceReport>(std::move(report));
        if (stop.stop_requested()) return makeError(ErrorCode::Cancelled, "Retaining complete timeline evidence was cancelled.");
        return CollectedTimelineEvidence{std::move(retained)};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while collecting complete timeline evidence.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while collecting complete timeline evidence.");
    }
}

} // namespace acgv::media
