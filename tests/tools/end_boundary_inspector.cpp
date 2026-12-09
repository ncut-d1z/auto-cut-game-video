#include "end_boundary_fixture.hpp"

extern "C" {
#include <libavutil/avutil.h>
}

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

using namespace acgv::testmedia;

struct Case {
    std::string name;
    EndBoundarySpec spec;
    bool exactPtsExpected{true};
    bool decodeErrorAllowed{false};
};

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
    const auto add = [&](std::string name, EndBoundarySpec spec, bool exact = true, bool errors = false) {
        result.push_back({std::move(name), std::move(spec), exact, errors});
    };
    EndBoundarySpec spec;
    add("explicit-75ms", spec);
    spec.ptsTicks = {1000, 1017, 1089, 1091, 1157, 1200};
    add("vfr-explicit-75ms", spec);
    spec = {};
    spec.lastBlockDurationTicks.reset();
    add("no-explicit-duration", spec);
    spec.lastBlockDurationTicks = 0;
    add("zero-explicit-duration", spec);
    spec = {};
    spec.defaultDurationNs.reset();
    spec.segmentDurationTicks.reset();
    add("explicit-no-hints", spec);
    spec.lastBlockDurationTicks.reset();
    add("missing-no-hints", spec);
    spec = {};
    spec.timestampScaleNs = 1;
    spec.ptsTicks = {1000000000, 1040000000, 1080000000, 1120000000, 1160000000, 1200000000};
    spec.lastBlockDurationTicks = 75000001;
    spec.segmentDurationTicks = 1240000000.0;
    add("nanosecond-duration", spec);
    spec.lastBlockDurationTicks = 1;
    add("one-nanosecond-duration", spec);
    spec = {};
    spec.timestampAfterBlocks = true;
    add("timestamp-after-block", spec, false);
    spec = {};
    spec.laceLastTwo = true;
    spec.lastBlockDurationTicks = 115;
    add("laced-last-two", spec, false);
    spec = {};
    spec.lastBlockDurationTicks = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    add("int64-max-duration", spec, false, true);
    spec.lastBlockDurationTicks = std::numeric_limits<std::uint64_t>::max();
    add("uint64-max-duration", spec, false, true);
    spec = {};
    spec.ptsTicks[2] = 900;
    add("earlier-than-first", spec);
    spec = {};
    spec.ptsTicks = {-40, 0, 40, 80, 120, 160};
    add("negative-absolute-start", spec);
    spec = {};
    spec.defaultDurationNs = 999999999;
    spec.segmentDurationTicks = 999999999.0;
    add("misleading-duration-hints", spec);
    spec = {};
    spec.firstBlockDurationTicks = 1000;
    add("earlier-explicit-duration-overlap", spec);
    return result;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error{"Usage: end_boundary_inspector NEW_OUTPUT_DIRECTORY"};
        const std::filesystem::path directory{argv[1]};
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error{"Output directory must not already exist."};
        std::uint64_t checks = 0;
        std::uint64_t pixelBytes = 0;
        std::size_t decodedCases = 0;
        std::size_t decodeErrors = 0;
        const auto check = [&](bool condition, const char* message) {
            ++checks;
            if (!condition) throw std::runtime_error{message};
        };
        std::cout << std::setprecision(17);
        std::cout << "{\"type\":\"environment\",\"ffmpeg\":" << jsonString(av_version_info()) << "}\n";
        for (const auto& test : cases()) {
            const auto fixture = writeEndBoundaryFixture(directory / (test.name + ".mkv"), test.spec);
            const auto raw = inspectEndBoundaryContainer(fixture.path);
            check(raw.finiteSegment, "Raw Segment must be finite.");
            check(raw.timestampScaleNs == test.spec.timestampScaleNs, "Raw scale differs from authoring.");
            check(raw.trackNumber == test.spec.trackNumber, "Raw track number differs from authoring.");
            check(raw.flagLacing == test.spec.laceLastTwo, "Raw track lacing flag differs from authoring.");
            check(raw.defaultDurationNs == test.spec.defaultDurationNs, "Raw DefaultDuration differs from authoring.");
            check(raw.segmentDurationTicks == test.spec.segmentDurationTicks, "Raw Info.Duration differs from authoring.");
            check(raw.blocks.size() == (test.spec.laceLastTwo ? 5U : 6U), "Raw Block count differs from authoring.");
            check(raw.blocks.back().durationTicks == test.spec.lastBlockDurationTicks, "Raw final BlockDuration differs from authoring.");
            std::vector<std::vector<std::uint8_t>> payloads;
            for (std::size_t i = 0; i < raw.blocks.size(); ++i) {
                const auto& block = raw.blocks[i];
                check(block.trackNumber == test.spec.trackNumber, "Raw Block TrackNumber differs from authoring.");
                const auto rawStart = static_cast<std::int64_t>(block.clusterTimestampTicks) + block.relativeTimestampTicks;
                check(rawStart == test.spec.ptsTicks[i], "Raw Block start differs from authoring.");
                check(block.simple == (i + 1U < raw.blocks.size() && !(i == 0 && test.spec.firstBlockDurationTicks)), "Raw Block form differs from authoring.");
                if (i + 1U < raw.blocks.size()) {
                    check(block.durationTicks == (i == 0 ? test.spec.firstBlockDurationTicks : std::nullopt),
                        "Earlier Block duration differs from authoring.");
                }
                for (const auto& payload : block.payloads) payloads.push_back(payload);
            }
            check(payloads == fixture.codedPayloads, "Raw payloads differ from complete FFV1 keyframes.");
            std::cout << "{\"type\":\"case\",\"name\":" << jsonString(test.name)
                << ",\"scale_ns\":" << raw.timestampScaleNs << ",\"track_number\":" << raw.trackNumber
                << ",\"codec_id\":" << jsonString(raw.codecId) << ",\"raw_duration\":";
            optional(std::cout, raw.blocks.back().durationTicks);
            std::cout << ",\"default_duration_ns\":";
            optional(std::cout, raw.defaultDurationNs);
            std::cout << ",\"info_duration_ticks\":";
            optional(std::cout, raw.segmentDurationTicks);
            std::cout << ",\"raw_blocks\":[";
            for (std::size_t i = 0; i < raw.blocks.size(); ++i) {
                if (i != 0) std::cout << ',';
                const auto& block = raw.blocks[i];
                std::cout << "{\"cluster\":" << block.clusterTimestampTicks << ",\"relative\":" << block.relativeTimestampTicks
                    << ",\"position\":" << block.blockPosition << ",\"flags\":" << static_cast<unsigned>(block.flags)
                    << ",\"pictures\":" << block.payloads.size() << ",\"duration\":";
                optional(std::cout, block.durationTicks);
                std::cout << '}';
            }
            std::cout << "]";
            std::optional<EndBoundaryDecodeInspection> decoded;
            try {
                decoded = inspectEndBoundaryFfmpeg(fixture);
            } catch (const std::exception& error) {
                if (!test.decodeErrorAllowed) throw;
                ++decodeErrors;
                std::cout << ",\"decode\":\"error\",\"error\":" << jsonString(error.what()) << "}\n";
                continue;
            }
            {
                const auto& observation = *decoded;
                ++decodedCases;
                check(observation.demuxEof && observation.drainedEof, "Independent decode did not reach actual EOF/drain.");
                check(observation.sourceBytesUnchanged, "Independent decode modified source bytes.");
                check(observation.codedPayloadsMatch, "Independent demux changed payloads.");
                check(observation.frames.size() == 6 && observation.packets.size() == 6, "Independent decode lost or added pictures.");
                for (std::size_t i = 0; i < observation.frames.size(); ++i) {
                    const auto& frame = observation.frames[i];
                    check(frame.allPixelsMatchAuthoringTruth && !frame.corrupt, "Independent decode failed complete pixel truth.");
                    check(frame.pixelBytesChecked == 65U * 49U * 3U, "Independent pixel coverage is incomplete.");
                    pixelBytes += frame.pixelBytesChecked;
                    check(observation.packets[i].payload == fixture.codedPayloads[i], "Independent packet payload changed.");
                    if (test.exactPtsExpected) {
                        check(frame.pts == test.spec.ptsTicks[i] && frame.bestEffortPts == test.spec.ptsTicks[i], "Independent raw/best-effort PTS differ from exact authored ticks.");
                        check(observation.packets[i].pts == test.spec.ptsTicks[i], "Independent packet PTS differs from exact authored ticks.");
                    }
                }
                std::cout << ",\"decode\":\"complete\",\"time_base\":[" << observation.timeBaseNum << ',' << observation.timeBaseDen
                    << "],\"packets\":[";
                for (std::size_t i = 0; i < observation.packets.size(); ++i) {
                    if (i != 0) std::cout << ',';
                    const auto& packet = observation.packets[i];
                    std::cout << "{\"pts\":"; optional(std::cout, packet.pts);
                    std::cout << ",\"dts\":"; optional(std::cout, packet.dts);
                    std::cout << ",\"duration\":" << packet.duration << ",\"position\":" << packet.position << '}';
                }
                std::cout << "],\"frames\":[";
                for (std::size_t i = 0; i < observation.frames.size(); ++i) {
                    if (i != 0) std::cout << ',';
                    const auto& frame = observation.frames[i];
                    std::cout << "{\"pts\":"; optional(std::cout, frame.pts);
                    std::cout << ",\"best_effort\":"; optional(std::cout, frame.bestEffortPts);
                    std::cout << ",\"duration\":" << frame.duration << ",\"pixels_match\":true,\"corrupt\":false}";
                }
                std::cout << "],\"demux_eof\":true,\"drained_eof\":true,\"payloads_unchanged\":true,\"source_unchanged\":true}" << '\n';
            }
        }
        std::cout << "{\"type\":\"summary\",\"status\":\"PASS\",\"cases\":" << cases().size()
            << ",\"decoded_cases\":" << decodedCases << ",\"allowed_decode_errors\":" << decodeErrors
            << ",\"checks\":" << checks << ",\"pixel_bytes_checked\":" << pixelBytes << "}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "End-boundary inspection failed: " << error.what() << '\n';
        return 1;
    }
}
