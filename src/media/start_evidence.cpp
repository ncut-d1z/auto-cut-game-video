#include "acgv/media/start_evidence.hpp"
#include "ffmpeg_internal.hpp"

extern "C" {
#include <libavutil/intreadwrite.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <numeric>
#include <utility>

namespace acgv::media {
namespace {

bool ordinaryAv(const StreamInfo& stream) noexcept {
    return !stream.attachedPicture && (stream.type == MediaType::Video || stream.type == MediaType::Audio);
}

void unresolved(StreamStartEvidence& evidence, StreamStartState state, const char* reason) {
    evidence.state = state;
    evidence.reason = reason;
    evidence.firstPresentation.reset();
}

Status sameSnapshot(const MediaInfo& expected, const MediaInfo& actual) {
    if (expected.sourceId != actual.sourceId || expected.timelineRevision != actual.timelineRevision
        || expected.fileSize != actual.fileSize || expected.fileIdentity != actual.fileIdentity
        || expected.lastModified != actual.lastModified) {
        return makeError(ErrorCode::Conflict, "SourceChanged: native source snapshot changed between stream pre-reads.");
    }
    return {};
}

Status frameAllocationWithinLimit(const AVFrame& frame, std::uint64_t limit) {
    std::uint64_t bytes = 0;
    const auto account = [&](const AVBufferRef* buffer) -> bool {
        if (buffer == nullptr) {
            return true;
        }
        const auto size = static_cast<std::uint64_t>(buffer->size);
        if (size > limit - bytes) {
            return false;
        }
        bytes += size;
        return true;
    };
    for (const auto* buffer : frame.buf) {
        if (!account(buffer)) {
            return makeError(ErrorCode::ResourceExhausted, "Decoded evidence frame exceeds the configured frame-buffer limit.");
        }
    }
    if (frame.nb_extended_buf < 0 || (frame.nb_extended_buf != 0 && frame.extended_buf == nullptr)) {
        return makeError(ErrorCode::DecodeError, "Decoded evidence frame has an invalid extended-buffer list.");
    }
    for (int i = 0; i < frame.nb_extended_buf; ++i) {
        if (!account(frame.extended_buf[i])) {
            return makeError(ErrorCode::ResourceExhausted, "Decoded evidence frame exceeds the configured frame-buffer limit.");
        }
    }
    return {};
}

void captureRawTime(StreamStartEvidence& evidence, const AVFrame& frame, Rational base) {
    evidence.originalPts = detail::optionalPts(frame.pts);
    evidence.bestEffortPts = detail::optionalPts(frame.best_effort_timestamp);
    evidence.timeBase = base;
    if (evidence.originalPts) {
        evidence.rawFrameTimestamp = Timestamp{*evidence.originalPts, base};
    }
}

bool qualifyTime(StreamStartEvidence& evidence, const AVFrame& frame, Rational base) {
    captureRawTime(evidence, frame, base);
    if (!evidence.originalPts) {
        unresolved(evidence, StreamStartState::Unknown,
            "The first non-discarded decoded frame has no original PTS; later timestamps cannot establish its start.");
        return false;
    }
    if (evidence.bestEffortPts && evidence.bestEffortPts != evidence.originalPts) {
        unresolved(evidence, StreamStartState::Unknown, "Original and best-effort PTS disagree at the first presentation.");
        return false;
    }
    if (frame.time_base.num != 0) {
        const auto declared = detail::optionalRational(frame.time_base);
        if (!declared) {
            unresolved(evidence, StreamStartState::Unknown, "The decoded frame advertises an invalid time base.");
            return false;
        }
        const auto comparison = compareTimestamps(Timestamp{1, *declared}, Timestamp{1, base});
        if (errorIf(comparison) || std::get<std::strong_ordering>(comparison) != 0) {
            unresolved(evidence, StreamStartState::Unknown,
                "Frame and stream time bases differ; raw PTS cannot be assigned a common meaning.");
            return false;
        }
    }
    return true;
}

void resolvePresentation(StreamStartEvidence& evidence) {
    if (evidence.sampleOffset == 0) {
        evidence.firstPresentation = evidence.rawFrameTimestamp;
        evidence.state = StreamStartState::Observed;
        evidence.reason.clear();
        return;
    }
    const auto raw = *evidence.rawFrameTimestamp;
    const auto baseDen = static_cast<std::uint64_t>(raw.timeBase.den / std::gcd(raw.timeBase.num, raw.timeBase.den));
    const auto rawMagnitude = raw.ticks < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(raw.ticks)
                                          : static_cast<std::uint64_t>(raw.ticks);
    const auto rawDen = baseDen / std::gcd(baseDen, rawMagnitude);
    const auto sampleRate = static_cast<std::uint64_t>(evidence.sampleRate);
    const auto offsetDen = sampleRate / std::gcd(evidence.sampleOffset, sampleRate);
    const auto denominator = (rawDen / std::gcd(rawDen, offsetDen)) * offsetDen;
    if (denominator > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())
        || evidence.sampleOffset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        unresolved(evidence, StreamStartState::Unknown,
            "The current evidence policy cannot obtain a supported exact common time base; unrounded operands are retained.");
        return;
    }
    // Subtracting a negative offset combines the exact rational operands before
    // conversion. No skip duration is rounded into the stream's coarse ticks.
    const auto combined = subtractTimestamps(raw,
        Timestamp{-static_cast<std::int64_t>(evidence.sampleOffset), {1, evidence.sampleRate}},
        {1, static_cast<std::int32_t>(denominator)}, Rounding::Exact);
    if (errorIf(combined)) {
        unresolved(evidence, StreamStartState::Unknown,
            "The current evidence policy cannot complete this exact time conversion; unrounded operands are retained.");
        return;
    }
    evidence.firstPresentation = std::get<Timestamp>(combined);
    evidence.state = StreamStartState::Observed;
    evidence.reason.clear();
}

// Returns true when the stream has a conclusive record (Observed or Unknown),
// false when this frame is entirely skipped and decoding must continue.
Result<bool> inspectFrame(StreamStartEvidence& evidence, const AVFrame& frame,
    const AVCodecContext& codec, const AVCodecParameters& parameters, Rational base,
    std::uint64_t& leadingSkipRemaining, std::uint64_t maxFrameBytes) {
    if ((frame.flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame.decode_error_flags != 0) {
        return makeError(ErrorCode::DecodeError, "Decoder reported a corrupt or concealed start-evidence frame.");
    }
    if (const auto status = frameAllocationWithinLimit(frame, maxFrameBytes); errorIf(status)) {
        return *errorIf(status);
    }
    if (evidence.type == MediaType::Video) {
        if ((frame.flags & AV_FRAME_FLAG_DISCARD) != 0) {
            return false;
        }
        if (qualifyTime(evidence, frame, base)) {
            resolvePresentation(evidence);
        }
        return true;
    }
    if (frame.nb_samples <= 0 || frame.sample_rate <= 0 || frame.sample_rate != parameters.sample_rate
        || codec.sample_rate != frame.sample_rate || frame.format != AV_SAMPLE_FMT_S16
        || frame.ch_layout.nb_channels != parameters.ch_layout.nb_channels) {
        unresolved(evidence, StreamStartState::Unknown,
            "PCM sample count, rate, format or channel layout is not consistent with the supported stream parameters.");
        return true;
    }
    evidence.sampleRate = frame.sample_rate;
    const auto samples = static_cast<std::uint64_t>(frame.nb_samples);
    std::uint64_t endDiscard = 0;
    if (const auto* side = av_frame_get_side_data(&frame, AV_FRAME_DATA_SKIP_SAMPLES)) {
        if (side->size < 10 || side->data == nullptr) {
            return makeError(ErrorCode::DecodeError, "Audio frame skip side data is shorter than its required ten bytes.");
        }
        evidence.sawFrameSkipData = true;
        const auto startSkip = static_cast<std::uint64_t>(AV_RL32(side->data));
        endDiscard = AV_RL32(side->data + 4);
        if (side->data[8] > 1 || side->data[9] > 1) {
            unresolved(evidence, StreamStartState::Unknown, "Audio skip side data uses an unsupported skip reason.");
            return true;
        }
        if (startSkip != 0) {
            if (startSkip > std::numeric_limits<std::uint64_t>::max() - evidence.skipSamplesDeclared) {
                return makeError(ErrorCode::ResourceExhausted, "Audio skip-evidence counter exhausted.");
            }
            evidence.skipSamplesDeclared += startSkip;
            if (startSkip > samples) {
                captureRawTime(evidence, frame, base);
                unresolved(evidence, StreamStartState::Unknown,
                    "One leading-skip instruction spans multiple decoded frames; packet/lace correspondence is unverified.");
                return true;
            }
            if (leadingSkipRemaining != 0) {
                unresolved(evidence, StreamStartState::Unknown,
                    "Overlapping leading-skip instructions have unresolved packet/frame semantics.");
                return true;
            }
            leadingSkipRemaining = startSkip;
        }
    }
    if (endDiscard > samples) {
        unresolved(evidence, StreamStartState::Unknown, "Trailing skip exceeds the current decoded audio frame.");
        return true;
    }
    const auto startDiscard = std::min(samples, leadingSkipRemaining);
    leadingSkipRemaining -= startDiscard;
    if (startDiscard > std::numeric_limits<std::uint64_t>::max() - evidence.leadingSamplesDiscarded) {
        return makeError(ErrorCode::ResourceExhausted, "Discarded-sample evidence counter exhausted.");
    }
    evidence.leadingSamplesDiscarded += startDiscard;
    if ((frame.flags & AV_FRAME_FLAG_DISCARD) != 0 || startDiscard >= samples - endDiscard) {
        return false;
    }
    evidence.sampleOffset = startDiscard;
    evidence.validSamplesInFirstFrame = samples - startDiscard - endDiscard;
    if (parameters.initial_padding > 0 || codec.delay > 0) {
        captureRawTime(evidence, frame, base);
        unresolved(evidence, StreamStartState::Unknown,
            "PCM initial padding/decoder delay has unverified semantics even with frame skip data; it was not added a second time.");
        return true;
    }
    if (qualifyTime(evidence, frame, base)) {
        resolvePresentation(evidence);
    }
    return true;
}

void exhaustBudget(StreamStartEvidence& evidence, StartEvidenceReport& report, const char* reason) {
    unresolved(evidence, StreamStartState::BudgetExhausted, reason);
    report.budgetExhausted = true;
}

Status scanStream(const SourceSpec& source, const StartEvidenceOptions& options, std::stop_token stop,
    StartEvidenceReport& report, StreamStartEvidence& evidence) {
    auto opened = detail::InputSession::open(source, options.reader, stop);
    if (errorIf(opened)) {
        return *errorIf(opened);
    }
    auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
    auto metadata = input->metadata();
    if (errorIf(metadata)) {
        return *errorIf(metadata);
    }
    if (const auto status = sameSnapshot(report.sourceSnapshot, std::get<MediaInfo>(metadata)); errorIf(status)) {
        return *errorIf(status);
    }
    const auto finish = [&]() -> Status { return input->checkState(); };
    if (evidence.streamIndex < 0 || static_cast<unsigned int>(evidence.streamIndex) >= input->format()->nb_streams) {
        return makeError(ErrorCode::Conflict, "SourceChanged: stream inventory changed during the evidence pre-read.");
    }
    const auto* stream = input->format()->streams[evidence.streamIndex];
    const auto* parameters = stream->codecpar;
    evidence.initialPaddingHint = parameters->initial_padding;
    evidence.timeBase = detail::optionalRational(stream->time_base);
    if (!evidence.timeBase) {
        unresolved(evidence, StreamStartState::Unknown, "Stream has no valid presentation time base.");
        return finish();
    }
    const bool videoSupported = evidence.type == MediaType::Video
        && (parameters->codec_id == AV_CODEC_ID_FFV1 || parameters->codec_id == AV_CODEC_ID_MPEG4);
    const bool matroska = input->format()->iformat == av_find_input_format("matroska")
        || input->format()->iformat == av_find_input_format("webm");
    const bool audioSupported = evidence.type == MediaType::Audio && parameters->codec_id == AV_CODEC_ID_PCM_S16LE
        && matroska;
    if (!videoSupported && !audioSupported) {
        unresolved(evidence, StreamStartState::Unsupported, evidence.type == MediaType::Audio && !matroska
            ? "MOV/MP4 audio edit-list and priming semantics are outside the current start-evidence policy."
            : "Codec is outside the tested FFV1/MPEG4 video and Matroska PCM_S16LE start-evidence policy.");
        return finish();
    }
    if (audioSupported && (parameters->initial_padding < 0 || parameters->trailing_padding != 0
        || parameters->seek_preroll != 0 || parameters->sample_rate <= 0 || parameters->ch_layout.nb_channels <= 0)) {
        unresolved(evidence, StreamStartState::Unknown,
            "PCM padding, preroll, sample rate or channel metadata has unsupported or invalid semantics.");
        return finish();
    }
    const auto* decoder = avcodec_find_decoder(parameters->codec_id);
    if (decoder == nullptr) {
        unresolved(evidence, StreamStartState::Unsupported, "No CPU decoder is available for this otherwise supported stream.");
        return finish();
    }
    detail::CodecPtr codec{avcodec_alloc_context3(decoder)};
    detail::PacketPtr packet{av_packet_alloc()};
    detail::FramePtr frame{av_frame_alloc()};
    if (!codec || !packet || !frame) {
        return makeError(ErrorCode::ResourceExhausted, "Unable to allocate start-evidence decoder resources.");
    }
    const int copied = avcodec_parameters_to_context(codec.get(), parameters);
    if (copied < 0) {
        return detail::ffmpegError(ErrorCode::DecodeError, "Copy start-evidence decoder parameters", copied);
    }
    codec->pkt_timebase = stream->time_base;
    codec->thread_count = options.reader.decoderThreads;
    codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    codec->error_concealment = 0;
    if (audioSupported) {
        codec->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;
    }
    const int initialized = avcodec_open2(codec.get(), decoder, nullptr);
    if (const auto status = finish(); errorIf(status)) {
        return *errorIf(status);
    }
    if (initialized < 0) {
        return detail::ffmpegError(ErrorCode::DecodeError, "Open start-evidence CPU decoder", initialized);
    }
    bool packetPending = false;
    bool demuxEnded = false;
    bool flushSent = false;
    std::uint64_t leadingSkipRemaining = 0;
    bool haveSubmittedAudioPacket = false;
    std::int64_t submittedAudioPosition = -1;
    std::optional<std::int64_t> submittedAudioPts;
    bool submittedAudioHadSkip = false;
    std::uint64_t framesFromSubmittedAudioPacket = 0;
    bool observedAwaitingBlockCheck = false;
    for (;;) {
        if (const auto status = finish(); errorIf(status)) {
            return *errorIf(status);
        }
        if (report.decodedFrames == options.budget.maxDecodedFrames) {
            exhaustBudget(evidence, report, "Aggregate decoded-frame pre-read budget was exhausted.");
            return finish();
        }
        const int received = avcodec_receive_frame(codec.get(), frame.get());
        if (received == 0) {
            ++report.decodedFrames;
            ++evidence.decodedFrames;
            if (audioSupported) {
                ++framesFromSubmittedAudioPacket;
                if (!haveSubmittedAudioPacket || framesFromSubmittedAudioPacket != 1
                    || detail::optionalPts(frame->pts) != submittedAudioPts) {
                    captureRawTime(evidence, *frame, *evidence.timeBase);
                    unresolved(evidence, StreamStartState::Unknown,
                        "PCM packet/frame timestamp correspondence is outside the verified one-frame-per-packet path.");
                    return finish();
                }
            }
            const auto inspected = inspectFrame(evidence, *frame, *codec, *parameters, *evidence.timeBase,
                leadingSkipRemaining, options.budget.maxDecodedFrameBytes);
            av_frame_unref(frame.get());
            if (const auto status = finish(); errorIf(status)) {
                return *errorIf(status);
            }
            if (errorIf(inspected)) {
                return *errorIf(inspected);
            }
            if (std::get<bool>(inspected)) {
                if (evidence.state == StreamStartState::Observed && audioSupported && submittedAudioHadSkip) {
                    if (submittedAudioPosition < 0) {
                        unresolved(evidence, StreamStartState::Unknown,
                            "Audio skip packet has no physical Block position; laced-padding correspondence is unknown.");
                        return finish();
                    }
                    // Matroska may expose several laces as separate packets
                    // with the same Block position while repeating padding on
                    // each. Confirm a different next selected Block or true
                    // drained EOF before accepting this provisional sample.
                    observedAwaitingBlockCheck = true;
                } else {
                    return {};
                }
            }
            continue;
        }
        if (received == AVERROR_EOF) {
            if (!demuxEnded || !flushSent) {
                return makeError(ErrorCode::DecodeError, "Evidence decoder reached EOF without a true drained demux EOF.");
            }
            if (observedAwaitingBlockCheck) {
                return finish();
            }
            if (leadingSkipRemaining != 0 || parameters->initial_padding > 0) {
                unresolved(evidence, StreamStartState::Unknown,
                    "EOF left unresolved leading padding; no first valid audio sample is established.");
            } else {
                evidence.state = StreamStartState::EmptyAtEof;
                evidence.reason = "True demux and decoder EOF produced no non-discarded presentation.";
            }
            return finish();
        }
        if (received != AVERROR(EAGAIN)) {
            return detail::ffmpegError(ErrorCode::DecodeError, "Receive start-evidence frame", received);
        }
        if (flushSent) {
            return makeError(ErrorCode::DecodeError, "Evidence decoder requested input after accepting its final drain packet.");
        }
        if (packetPending) {
            const int sent = avcodec_send_packet(codec.get(), packet.get());
            if (sent == AVERROR(EAGAIN)) {
                return makeError(ErrorCode::DecodeError, "Evidence decoder made no progress with its pending packet retained.");
            }
            if (sent < 0) {
                return detail::ffmpegError(ErrorCode::DecodeError, "Send start-evidence packet", sent);
            }
            if (audioSupported) {
                haveSubmittedAudioPacket = true;
                submittedAudioPosition = packet->pos;
                submittedAudioPts = detail::optionalPts(packet->pts);
                std::size_t sideSize = 0;
                const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &sideSize);
                submittedAudioHadSkip = side != nullptr && sideSize >= 10
                    && (AV_RL32(side) != 0 || AV_RL32(side + 4) != 0);
                framesFromSubmittedAudioPacket = 0;
            }
            av_packet_unref(packet.get());
            packetPending = false;
            continue;
        }
        if (demuxEnded) {
            const int sent = avcodec_send_packet(codec.get(), nullptr);
            if (sent < 0 && sent != AVERROR_EOF) {
                return detail::ffmpegError(ErrorCode::DecodeError, "Drain start-evidence decoder", sent);
            }
            flushSent = true;
            continue;
        }
        if (report.packetsRead == options.budget.maxPackets) {
            exhaustBudget(evidence, report, "Aggregate compressed-packet pre-read budget was exhausted.");
            return finish();
        }
        const int read = av_read_frame(input->format(), packet.get());
        if (const auto status = finish(); errorIf(status)) {
            return *errorIf(status);
        }
        if (read == AVERROR_EOF) {
            demuxEnded = true;
            continue;
        }
        if (read < 0) {
            return detail::ffmpegError(ErrorCode::IoError, "Read start-evidence packet", read);
        }
        ++report.packetsRead;
        if (packet->size < 0 || (packet->size != 0 && packet->data == nullptr)) {
            return makeError(ErrorCode::DecodeError, "Demuxer returned an invalid evidence packet extent.");
        }
        const auto bytes = static_cast<std::uint64_t>(packet->size);
        if (bytes > options.budget.maxPacketBytes - report.packetBytesAdmitted) {
            exhaustBudget(evidence, report, "Aggregate compressed-payload byte pre-read budget was exhausted.");
            return finish();
        }
        report.packetBytesAdmitted += bytes;
        if (packet->stream_index != evidence.streamIndex) {
            av_packet_unref(packet.get());
            continue;
        }
        if ((packet->flags & AV_PKT_FLAG_CORRUPT) != 0 || packet->size == 0) {
            return makeError(ErrorCode::DecodeError, "Selected start-evidence packet is corrupt or has no compressed payload.");
        }
        if (audioSupported) {
            std::size_t sideSize = 0;
            const auto* side = av_packet_get_side_data(packet.get(), AV_PKT_DATA_SKIP_SAMPLES, &sideSize);
            if (side != nullptr && sideSize < 10) {
                return makeError(ErrorCode::DecodeError, "Audio packet skip side data is shorter than its required ten bytes.");
            }
            const bool packetHasSkip = side != nullptr && (AV_RL32(side) != 0 || AV_RL32(side + 4) != 0);
            if (packetHasSkip && packet->pos < 0) {
                unresolved(evidence, StreamStartState::Unknown,
                    "Audio skip packet has no physical Block position; laced-padding correspondence is unknown.");
                return finish();
            }
            if (haveSubmittedAudioPacket && (submittedAudioHadSkip || packetHasSkip)
                && (submittedAudioPosition < 0 || packet->pos < 0 || packet->pos == submittedAudioPosition)) {
                unresolved(evidence, StreamStartState::Unknown,
                    "Several PCM packets may share one Matroska Block; repeated skip side data cannot establish the first valid sample.");
                evidence.validSamplesInFirstFrame = 0;
                return finish();
            }
            if (observedAwaitingBlockCheck) {
                return finish();
            }
        }
        packetPending = true;
    }
}

} // namespace

Result<StartEvidenceReport> collectStartEvidence(const SourceSpec& source,
    StartEvidenceOptions options, std::stop_token stop) {
    try {
        auto opened = detail::InputSession::open(source, options.reader, stop);
        if (errorIf(opened)) {
            return *errorIf(opened);
        }
        auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
        auto collected = input->metadata();
        if (errorIf(collected)) {
            return *errorIf(collected);
        }
        StartEvidenceReport report{std::get<MediaInfo>(std::move(collected)), {}};
        const auto count = static_cast<std::uint64_t>(std::count_if(report.sourceSnapshot.streams.begin(),
            report.sourceSnapshot.streams.end(), ordinaryAv));
        if (count > options.budget.maxOrdinaryStreams) {
            return makeError(ErrorCode::ResourceExhausted, "Ordinary A/V stream count exceeds the evidence-record budget.");
        }
        report.streams.reserve(static_cast<std::size_t>(count));
        for (const auto& stream : report.sourceSnapshot.streams) {
            if (ordinaryAv(stream)) {
                StreamStartEvidence evidence;
                evidence.streamIndex = stream.index;
                evidence.type = stream.type;
                report.streams.push_back(std::move(evidence));
            }
        }
        if (const auto status = input->checkState(); errorIf(status)) {
            return *errorIf(status);
        }
        input.reset();
        for (auto& evidence : report.streams) {
            if (stop.stop_requested()) {
                return makeError(ErrorCode::Cancelled, "Start-evidence collection was cancelled.");
            }
            if (report.budgetExhausted) {
                unresolved(evidence, StreamStartState::BudgetExhausted,
                    "An earlier stream exhausted the aggregate pre-read work budget.");
                continue;
            }
            const auto scanned = scanStream(source, options, stop, report, evidence);
            if (const auto* error = errorIf(scanned)) {
                auto contextual = *error;
                contextual.sourceId = source.sourceId.value();
                contextual.streamIndex = evidence.streamIndex;
                return contextual;
            }
        }
        if (stop.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Start-evidence collection was cancelled.");
        }
        if (const auto status = detail::verifySourceSnapshot(report.sourceSnapshot); errorIf(status)) {
            return *errorIf(status);
        }
        report.allStreamsResolved = std::all_of(report.streams.begin(), report.streams.end(), [](const auto& stream) {
            return stream.state == StreamStartState::Observed || stream.state == StreamStartState::EmptyAtEof;
        });
        if (report.allStreamsResolved) {
            for (const auto& evidence : report.streams) {
                if (!evidence.firstPresentation) {
                    continue;
                }
                if (!report.commonCandidate) {
                    report.commonCandidate = evidence.firstPresentation;
                } else {
                    const auto compared = compareTimestamps(*evidence.firstPresentation, *report.commonCandidate);
                    if (errorIf(compared)) {
                        return *errorIf(compared);
                    }
                    if (std::get<std::strong_ordering>(compared) < 0) {
                        report.commonCandidate = evidence.firstPresentation;
                    }
                }
            }
        }
        return report;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while collecting stream-start evidence.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while collecting stream-start evidence.");
    }
}

Result<CollectedStartEvidence> collectStartEvidenceSnapshot(const SourceSpec& source,
    StartEvidenceOptions options, std::stop_token stop) {
    try {
        auto collected = collectStartEvidence(source, options, stop);
        if (const auto* error = errorIf(collected)) return *error;
        if (stop.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Collecting an immutable stream-start snapshot was cancelled.");
        }
        auto qualified = std::get<StartEvidenceReport>(std::move(collected));
        auto opened = detail::InputSession::open(source, options.reader, stop);
        if (const auto* error = errorIf(opened)) return *error;
        auto input = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
        const auto metadata = input->metadata();
        if (const auto* error = errorIf(metadata)) return *error;
        const auto& current = std::get<MediaInfo>(metadata);
        if (const auto status = sameSnapshot(qualified.sourceSnapshot, current); errorIf(status)) return *errorIf(status);
        if (current.sourcePath != qualified.sourceSnapshot.sourcePath) {
            return makeError(ErrorCode::Conflict, "SourceChanged: native timing qualification has a different source path.");
        }
        const bool matroska = input->format()->iformat == av_find_input_format("matroska")
            || input->format()->iformat == av_find_input_format("webm");
        bool audioQualified = false;
        bool videoQualified = false;
        std::string reason = "Native timing qualification for origin adoption currently requires Matroska; decoded observations remain available separately.";
        if (matroska) {
            auto inspected = input->timingPolicy();
            if (const auto* error = errorIf(inspected)) return *error;
            const auto& policy = std::get<detail::MatroskaTimingReport>(inspected);
            const auto audioCount = static_cast<std::uint64_t>(std::count_if(current.streams.begin(), current.streams.end(),
                [](const auto& stream) { return ordinaryAv(stream) && stream.type == MediaType::Audio; }));
            const auto videoCount = static_cast<std::uint64_t>(std::count_if(current.streams.begin(), current.streams.end(),
                [](const auto& stream) { return ordinaryAv(stream) && stream.type == MediaType::Video; }));
            const bool inventoryMatches = audioCount == policy.ordinaryAudioTracks && videoCount == policy.ordinaryVideoTracks;
            audioQualified = policy.complete && !policy.budgetExhausted && inventoryMatches && policy.audioClockExact;
            videoQualified = policy.complete && !policy.budgetExhausted && inventoryMatches && policy.videoClockExact;
            reason = !policy.complete || policy.budgetExhausted || inventoryMatches
                ? policy.reason : "Native and FFmpeg ordinary audio/video inventories disagree.";
            if (reason.empty()) reason = "The complete native timing qualification is unavailable for this stream class.";
        }
        for (auto& stream : qualified.streams) {
            const bool supported = stream.type == MediaType::Audio ? audioQualified : videoQualified;
            if (!supported && (stream.state == StreamStartState::Observed || stream.state == StreamStartState::EmptyAtEof)) {
                stream.state = matroska ? StreamStartState::Unknown : StreamStartState::Unsupported;
                stream.reason = reason;
                stream.firstPresentation.reset();
            }
        }
        qualified.allStreamsResolved = std::all_of(qualified.streams.begin(), qualified.streams.end(), [](const auto& stream) {
            return stream.state == StreamStartState::Observed || stream.state == StreamStartState::EmptyAtEof;
        });
        if (!qualified.allStreamsResolved) qualified.commonCandidate.reset();
        if (const auto status = input->checkState(); errorIf(status)) return *errorIf(status);
        auto report = std::make_shared<const StartEvidenceReport>(std::move(qualified));
        if (stop.stop_requested()) {
            return makeError(ErrorCode::Cancelled, "Collecting an immutable stream-start snapshot was cancelled.");
        }
        return CollectedStartEvidence{std::move(report)};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Allocation failed while retaining immutable stream-start evidence.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while retaining immutable stream-start evidence.");
    }
}

} // namespace acgv::media
