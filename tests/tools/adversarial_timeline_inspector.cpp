#include "adversarial_timeline_fixture.hpp"

extern "C" {
#include <libavutil/avutil.h>
}

#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {

using namespace acgv::testmedia;

std::string timestamp(std::optional<std::int64_t> value) {
    return value ? std::to_string(*value) : "missing";
}

void report(std::ostream& out, const AdversarialTimelineFixture& fixture,
            const AdversarialTimelineInspection& observed) {
    out << "fixture=" << fixture.path.filename().string() << " format=" << observed.formatName
        << " codec=" << observed.codecName << " time_base=" << observed.timeBaseNum << '/' << observed.timeBaseDen
        << " genpts_requested=" << observed.generatedPtsRequested << '\n';
    if (fixture.unmodifiedControl) {
        out << "coded_packet_bytes_unchanged=" << fixture.codedPacketBytesUnchanged
            << " crc_elements_in_mutated_ancestors=" << fixture.crcElementsInMutatedAncestors
            << " changed_file_offsets=";
        for (const auto offset : fixture.changedFileOffsets) out << offset << ',';
        out << '\n';
    } else {
        out << "coded_packet_bytes_comparison=not_applicable_native_encoding\n";
    }
    for (std::size_t i = 0; i < observed.packets.size(); ++i) {
        const auto& packet = observed.packets[i];
        out << "packet " << i << " pts=" << timestamp(packet.pts) << " dts=" << timestamp(packet.dts)
            << " pos=" << packet.position << " bytes=" << packet.size << " key=" << packet.key << '\n';
    }
    for (std::size_t i = 0; i < observed.frames.size(); ++i) {
        const auto& frame = observed.frames[i];
        out << "frame " << i << " original=" << timestamp(frame.originalPts)
            << " best_effort=" << timestamp(frame.bestEffortPts) << " packet_dts=" << timestamp(frame.packetDts)
            << " pixel_format=" << frame.pixelFormat << " pixel_id=" << static_cast<unsigned int>(frame.pixelId)
            << " all_pixels_match=" << frame.allPixelsMatchAuthoringTruth << " corrupt=" << frame.corrupt << '\n';
    }
    const auto missingOriginal = std::count_if(observed.frames.begin(), observed.frames.end(), [](const auto& frame) {
        return !frame.originalPts;
    });
    const auto missingBestEffort = std::count_if(observed.frames.begin(), observed.frames.end(), [](const auto& frame) {
        return !frame.bestEffortPts;
    });
    std::size_t reversedOriginal = 0;
    std::size_t reversedBestEffort = 0;
    for (std::size_t i = 1; i < observed.frames.size(); ++i) {
        const auto& previous = observed.frames[i - 1];
        const auto& current = observed.frames[i];
        if (previous.originalPts && current.originalPts && *current.originalPts < *previous.originalPts) ++reversedOriginal;
        if (previous.bestEffortPts && current.bestEffortPts && *current.bestEffortPts < *previous.bestEffortPts) ++reversedBestEffort;
    }
    out << "summary frames=" << observed.frames.size() << " missing_original=" << missingOriginal
        << " missing_best_effort=" << missingBestEffort << " reversed_original=" << reversedOriginal
        << " reversed_best_effort=" << reversedBestEffort << '\n';
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error{"Usage: adversarial_timeline_inspector NEW_OUTPUT_DIRECTORY"};
        const std::filesystem::path directory{argv[1]};
        if (!std::filesystem::create_directory(directory)) {
            throw std::runtime_error{"Output directory must not already exist."};
        }
        std::ofstream log{directory / "inspection.log"};
        if (!log) throw std::runtime_error{"Cannot create inspection log."};
        log << "FFmpeg runtime=" << av_version_info() << '\n';
        std::cout << "FFmpeg runtime=" << av_version_info() << '\n';
        const std::array<AdversarialTimelineFixture, 4> fixtures{
            writeReversedPtsFixture(directory / "reversed.mkv"),
            writeMissingPtsFixture(directory / "laced-missing.mkv"),
            writeElementaryTimelineFixture(directory / "native.m2v", AdversarialTimelineKind::Mpeg2Elementary),
            writeElementaryTimelineFixture(directory / "native.m4v", AdversarialTimelineKind::Mpeg4Elementary)
        };
        for (const auto& fixture : fixtures) {
            const auto observed = inspectAdversarialTimeline(fixture);
            report(log, fixture, observed);
            report(std::cout, fixture, observed);
        }
        log.close();
        if (!log) throw std::runtime_error{"Cannot finish inspection log."};
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Adversarial timeline inspector failed: " << error.what() << '\n';
        return 1;
    }
}
