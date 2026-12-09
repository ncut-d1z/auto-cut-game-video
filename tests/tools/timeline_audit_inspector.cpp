#include "timeline_audit_fixture.hpp"

extern "C" {
#include <libavutil/avutil.h>
}

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

using namespace acgv::testmedia;

struct Case { std::string name; TimelineAuditSpec spec; bool exactPts{true}; };

std::string jsonString(std::string_view text) {
    std::string result{"\""};
    for (const char c : text) {
        if (c == '\\' || c == '"') result.push_back('\\');
        if (c == '\n') result += "\\n";
        else if (c == '\r') result += "\\r";
        else result.push_back(c);
    }
    result.push_back('"');
    return result;
}

template<class T> void optional(std::ostream& out, const std::optional<T>& value) {
    if (value) out << *value;
    else out << "null";
}

std::vector<Case> cases() {
    std::vector<Case> result;
    TimelineAuditSpec spec;
    result.push_back({"two-audio-offsets", spec});
    spec.audio[0].ptsTicks = {1000, 1002, 900, 1006};
    result.push_back({"later-earlier-audio", spec});
    spec = {};
    spec.audio[1].discardPaddingNs = {-375000, 0, 0, 375000};
    result.push_back({"exact-leading-trailing-18", spec});
    spec = {};
    spec.audio[0].ptsTicks = {1000, 1200, 1100, 900};
    spec.audio[0].discardPaddingNs = {0, 375000, 0, 0};
    result.push_back({"max-audio-end-before-last-block", spec});
    spec = {};
    spec.audio[1].discardPaddingNs = {-2000000, 2000000, -2000000, 2000000};
    result.push_back({"fully-discarded-audio", spec});
    spec = {};
    spec.audio[1].ptsTicks.clear();
    result.push_back({"empty-audio-track", spec});
    spec = {};
    spec.lastVideoDurationTicks.reset();
    result.push_back({"no-video-tail-duration", spec});
    spec = {};
    spec.timestampScaleNs = 1;
    for (auto& pts : spec.videoPtsTicks) pts *= 1'000'000;
    for (auto& audio : spec.audio) for (auto& pts : audio.ptsTicks) pts *= 1'000'000;
    spec.lastVideoDurationTicks = 75'000'001;
    spec.audio[1].discardPaddingNs = {-375000, 0, 0, 375000};
    result.push_back({"nanosecond-clock-exact-padding", spec});
    spec = {};
    spec.timestampAfterBlocks = true;
    result.push_back({"timestamp-after-block", spec, false});
    spec = {};
    spec.videoPtsTicks[2] = 900;
    result.push_back({"later-earlier-video", spec});
    spec = {};
    spec.videoPtsTicks[2] = spec.videoPtsTicks[1];
    spec.audio[0].ptsTicks[2] = spec.audio[0].ptsTicks[1];
    result.push_back({"duplicate-video-and-audio", spec});
    spec = {};
    spec.audio.clear();
    result.push_back({"video-only", spec});
    spec = {};
    for (auto& audio : spec.audio) audio.blockDurationTicks = 2;
    spec.audio[1].discardPaddingNs = {-375000, 0, 0, 375000};
    result.push_back({"pcm-explicit-full-2ms-with-discard", spec});
    spec.audio[1].blockDurationTicks = 1;
    result.push_back({"pcm-explicit-short-1ms-with-discard", spec});
    spec.audio[1].blockDurationTicks = 3;
    result.push_back({"pcm-explicit-long-3ms-with-discard", spec});
    return result;
}

std::vector<std::uint8_t> sampleBytes(const std::vector<std::int16_t>& samples) {
    std::vector<std::uint8_t> result;
    for (const auto sample : samples) {
        const auto bits = static_cast<std::uint16_t>(sample);
        result.push_back(static_cast<std::uint8_t>(bits));
        result.push_back(static_cast<std::uint8_t>(bits >> 8U));
    }
    return result;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error{"Usage: timeline_audit_inspector NEW_OUTPUT_DIRECTORY"};
        const std::filesystem::path directory{argv[1]};
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error{"Output directory must not already exist."};
        std::uint64_t checks = 0;
        std::uint64_t frames = 0;
        std::uint64_t pixelBytes = 0;
        std::uint64_t audioSamples = 0;
        const auto check = [&](bool condition, const char* message) {
            ++checks;
            if (!condition) throw std::runtime_error{message};
        };
        const auto inputs = cases();
        std::cout << "{\"type\":\"environment\",\"ffmpeg\":" << jsonString(av_version_info()) << "}\n";
        for (const auto& test : inputs) {
            const auto fixture = writeTimelineAuditFixture(directory / (test.name + ".mkv"), test.spec);
            const auto raw = inspectTimelineAuditContainer(fixture.path);
            const auto decoded = inspectTimelineAuditFfmpeg(fixture);
            check(raw.finiteSegment && raw.timestampScaleNs == test.spec.timestampScaleNs, "Raw timeline clock differs from authoring.");
            check(raw.tracks.size() == 1U + test.spec.audio.size(), "Raw timeline track inventory differs from authoring.");
            check(raw.tracks[0].number == test.spec.videoTrackNumber && raw.tracks[0].type == 1, "Raw FFV1 TrackNumber/type changed.");
            for (std::size_t i = 0; i < test.spec.audio.size(); ++i) {
                const auto& track = raw.tracks[i + 1U];
                const auto& expected = test.spec.audio[i];
                check(track.number == expected.trackNumber && track.type == 2 && track.codecId == "A_PCM/INT/LIT", "Raw PCM track binding changed.");
                check(track.sampleRate == expected.sampleRate && track.channels == 1 && track.bitDepth == 16, "Raw PCM sample layout changed.");
            }
            check(decoded.demuxEof && decoded.sourceBytesUnchanged && decoded.allPayloadsMatch, "Independent decode did not preserve source/payload/EOF.");
            check(decoded.packets.size() == raw.blocks.size(), "Raw Block/decoded packet counts differ.");
            check(decoded.streams.size() == raw.tracks.size(), "Raw/decoded stream counts differ.");
            std::vector<std::size_t> blockOrdinals(raw.tracks.size());
            bool sawPacketTimestampMismatch = false;
            for (std::size_t i = 0; i < raw.blocks.size(); ++i) {
                const auto& block = raw.blocks[i];
                const auto found = std::find_if(raw.tracks.begin(), raw.tracks.end(), [&](const auto& track) { return track.number == block.trackNumber; });
                check(found != raw.tracks.end(), "Raw Block has no TrackNumber binding.");
                const auto streamIndex = static_cast<std::size_t>(found - raw.tracks.begin());
                const auto ordinal = blockOrdinals[streamIndex]++;
                const auto rawExpected = streamIndex == 0 ? test.spec.videoPtsTicks[ordinal] : test.spec.audio[streamIndex - 1U].ptsTicks[ordinal];
                check(block.startTicks == rawExpected && block.flags == 0, "Raw Block PTS/flags differ from authoring.");
                const auto& packet = decoded.packets[i];
                check(packet.streamIndex == static_cast<std::int32_t>(streamIndex) && packet.position == static_cast<std::int64_t>(block.packetPosition), "Raw/packet physical binding differs.");
                check(packet.payload == block.payload, "Raw/packet complete payload bytes differ.");
                sawPacketTimestampMismatch = sawPacketTimestampMismatch || packet.pts != rawExpected;
                if (test.exactPts) check(packet.pts == rawExpected, "FFmpeg packet PTS differs from independent authoring truth.");
                if (streamIndex == 0) {
                    check(block.payload == fixture.videoPayloads[ordinal], "Raw FFV1 payload differs from independent seed.");
                    check(block.durationTicks == (ordinal + 1U == test.spec.videoPtsTicks.size() ? test.spec.lastVideoDurationTicks : std::nullopt), "Raw video BlockDuration differs from authoring.");
                } else {
                    const auto& audio = test.spec.audio[streamIndex - 1U];
                    const auto padding = ordinal < audio.discardPaddingNs.size() ? std::optional<std::int64_t>{audio.discardPaddingNs[ordinal]} : std::nullopt;
                    check(block.discardPaddingNs == padding, "Raw PCM DiscardPadding differs from authoring.");
                    check(block.durationTicks == audio.blockDurationTicks, "Raw PCM BlockDuration differs from authoring.");
                    check(block.payload == sampleBytes(fixture.audioSamples[streamIndex - 1U][ordinal]), "Raw PCM payload differs from authoring.");
                    const auto amount = padding.value_or(0);
                    const auto skip = static_cast<std::uint32_t>((amount < 0 ? -amount : amount) * audio.sampleRate / 1'000'000'000);
                    check(packet.leadingSkip == (amount < 0 ? skip : 0) && packet.trailingSkip == (amount > 0 ? skip : 0), "Packet skip counts differ from exact authored samples.");
                }
            }
            check(test.exactPts || sawPacketTimestampMismatch, "Timestamp-after-Block pressure input no longer exhibits a raw/demux discrepancy.");
            std::cout << "{\"type\":\"case\",\"name\":" << jsonString(test.name)
                << ",\"scale_ns\":" << raw.timestampScaleNs << ",\"packets\":" << decoded.packets.size() << ",\"audio_block_duration_ticks\":[";
            for (std::size_t i = 0; i < test.spec.audio.size(); ++i) {
                if (i != 0) std::cout << ',';
                optional(std::cout, test.spec.audio[i].blockDurationTicks);
            }
            std::cout << "],\"streams\":[";
            for (std::size_t i = 0; i < decoded.streams.size(); ++i) {
                const auto& stream = decoded.streams[i];
                check(stream.drainedEof, "Independent timeline stream did not drain to true EOF.");
                check(stream.frames.size() == blockOrdinals[i], "Independent timeline Block/frame counts differ.");
                check(stream.timeBaseNum == 1 && stream.timeBaseDen == (test.spec.timestampScaleNs == 1 ? 1'000'000'000 : 1000), "Independent timeline stream clock is unexpected.");
                if (i != 0) std::cout << ',';
                std::cout << "{\"index\":" << stream.streamIndex << ",\"codec\":" << jsonString(stream.codecName)
                    << ",\"time_base\":[" << stream.timeBaseNum << ',' << stream.timeBaseDen << "],\"frames\":[";
                for (std::size_t j = 0; j < stream.frames.size(); ++j) {
                    const auto& frame = stream.frames[j];
                    ++frames;
                    const auto expected = i == 0 ? test.spec.videoPtsTicks[j] : test.spec.audio[i - 1U].ptsTicks[j];
                    check(!frame.corrupt, "Independent decoded frame is corrupt.");
                    if (test.exactPts) check(frame.pts == expected && frame.bestEffortPts == frame.pts,
                        "Independent decoded frame PTS differs from authoring truth.");
                    if (i == 0) {
                        check(frame.allPixelsMatchAuthoringTruth && frame.pixelBytesChecked == 65U * 49U * 3U, "Complete FFV1 pixels differ from authoring truth.");
                        pixelBytes += frame.pixelBytesChecked;
                    } else {
                        const auto& audio = test.spec.audio[i - 1U];
                        check(frame.sampleRate == audio.sampleRate && frame.samples == fixture.audioSamples[i - 1U][j], "Complete PCM samples differ from authoring truth.");
                        const auto amount = j < audio.discardPaddingNs.size() ? audio.discardPaddingNs[j] : 0;
                        const auto skip = static_cast<std::uint32_t>((amount < 0 ? -amount : amount) * audio.sampleRate / 1'000'000'000);
                        check(frame.leadingSkip == (amount < 0 ? skip : 0) && frame.trailingSkip == (amount > 0 ? skip : 0), "Decoded skip counts differ from exact authored samples.");
                        audioSamples += frame.samples.size();
                    }
                    if (j != 0) std::cout << ',';
                    std::cout << "{\"pts\":";
                    optional(std::cout, frame.pts);
                    std::cout << ",\"best_effort_pts\":";
                    optional(std::cout, frame.bestEffortPts);
                    std::cout << ",\"duration_hint\":" << frame.duration << ",\"leading_skip\":" << frame.leadingSkip
                        << ",\"trailing_skip\":" << frame.trailingSkip << ",\"samples\":" << frame.samples.size() << '}';
                }
                std::cout << "],\"drained_eof\":true}";
            }
            std::cout << "],\"source_unchanged\":true,\"payloads_unchanged\":true,\"demux_eof\":true}\n";
        }
        std::cout << "{\"type\":\"summary\",\"cases\":" << inputs.size() << ",\"checks\":" << checks
            << ",\"decoded_frames\":" << frames << ",\"pixel_bytes_checked\":" << pixelBytes
            << ",\"pcm_samples_checked\":" << audioSamples << ",\"failures\":0}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
