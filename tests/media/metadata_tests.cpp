#include "metadata_fixture.hpp"
#include "fixture.hpp"
#include "test_support.hpp"
#include "acgv/media/reader.hpp"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace {

using namespace acgv;
using namespace acgv::testmedia;
using Tags = std::vector<std::pair<std::string, std::string>>;

struct InputCloser {
    void operator()(AVFormatContext* context) const noexcept { avformat_close_input(&context); }
};
using RawInput = std::unique_ptr<AVFormatContext, InputCloser>;

RawInput inspect(const std::filesystem::path& path) {
    // Independent demux inspection validates what the muxer actually stored.
    // Authoring constants below remain the oracle for the intended content.
    const auto encoded = path.u8string();
    const std::string filename{reinterpret_cast<const char*>(encoded.data()), encoded.size()};
    AVFormatContext* raw = nullptr;
    const auto result = avformat_open_input(&raw, filename.c_str(), nullptr, nullptr);
    RawInput input{raw};
    check(result >= 0, "Could not independently open the metadata fixture.");
    check(avformat_find_stream_info(input.get(), nullptr) >= 0,
          "Could not independently inspect the metadata fixture.");
    return input;
}

Tags tags(const AVDictionary* dictionary) {
    Tags result;
    const AVDictionaryEntry* entry = nullptr;
    while ((entry = av_dict_get(dictionary, "", entry, AV_DICT_IGNORE_SUFFIX)) != nullptr) {
        result.emplace_back(entry->key, entry->value);
    }
    std::sort(result.begin(), result.end());
    return result;
}

Tags tags(const std::vector<media::MetadataEntry>& values) {
    Tags result;
    for (const auto& entry : values) {
        result.emplace_back(entry.key, entry.value);
    }
    std::sort(result.begin(), result.end());
    return result;
}

void hasTag(const std::vector<media::MetadataEntry>& values, const char* key, const char* value) {
    check(std::any_of(values.begin(), values.end(), [key, value](const auto& entry) {
        return entry.key == key && entry.value == value;
    }), std::string{"Missing authored metadata tag: "} + key + "=" + value);
}

void named(const std::optional<media::NamedMetadataValue>& value, int expected, const char* name,
           const char* field) {
    check(value.has_value() && value->value == expected,
          std::string{"Incorrect raw metadata value: "} + field);
    check(value->name == std::optional<std::string>{name},
          std::string{"Incorrect named metadata value: "} + field);
}

void checkFile(const media::MediaInfo& info, const std::filesystem::path& path) {
    check(info.sourcePath == std::filesystem::absolute(path), "Source path is not the opened absolute native path.");
    check(info.fileSize == std::filesystem::file_size(path), "Source file size is incorrect.");
    check(info.fileIdentity.has_value() && info.lastModified.has_value(), "Opened source identity/time is absent.");
#if defined(_WIN32)
    const auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    check(handle != INVALID_HANDLE_VALUE, "Cannot independently query the Windows source identity.");
    BY_HANDLE_FILE_INFORMATION native{};
    const bool queried = GetFileInformationByHandle(handle, &native) != FALSE;
    const bool closed = CloseHandle(handle) != FALSE;
    check(queried && closed, "Cannot complete the Windows source identity query.");
    const auto fileIndex = (static_cast<std::uint64_t>(native.nFileIndexHigh) << 32U) | native.nFileIndexLow;
    const auto modified = (static_cast<std::uint64_t>(native.ftLastWriteTime.dwHighDateTime) << 32U) |
        native.ftLastWriteTime.dwLowDateTime;
    check(*info.fileIdentity == media::FileIdentity{media::FileIdentityKind::WindowsVolumeFileIndex,
        native.dwVolumeSerialNumber, fileIndex}, "Source identity differs from independent Windows file information.");
    check(*info.lastModified == media::FileModificationTime{media::WindowsFileModificationTime{modified}},
          "Source modification time lost the original Windows epoch/precision.");
#else
    struct stat native{};
    check(::stat(path.c_str(), &native) == 0, "Cannot independently stat the source.");
    check(*info.fileIdentity == media::FileIdentity{media::FileIdentityKind::PosixDeviceInode,
        static_cast<std::uint64_t>(native.st_dev), static_cast<std::uint64_t>(native.st_ino)},
        "Source identity differs from independent POSIX stat.");
    check(*info.lastModified == media::FileModificationTime{media::UnixFileModificationTime{
        static_cast<std::int64_t>(native.st_mtim.tv_sec), static_cast<std::uint32_t>(native.st_mtim.tv_nsec)}},
        "Source modification time lost the original Unix epoch/precision.");
#endif
}

void checkRawInventory(const media::MediaInfo& info, const AVFormatContext& raw) {
    check(info.streams.size() == raw.nb_streams, "Probe omitted an input stream.");
    check(tags(info.metadata) == tags(raw.metadata), "Probe changed raw container metadata bytes.");
    for (std::size_t index = 0; index < info.streams.size(); ++index) {
        const auto& actual = info.streams[index];
        const auto& original = *raw.streams[index];
        const auto& codec = *original.codecpar;
        check(actual.index == original.index, "Probe changed a stream index.");
        check(actual.disposition == original.disposition, "Probe changed raw disposition flags.");
        check(actual.attachedPicture == ((original.disposition & AV_DISPOSITION_ATTACHED_PIC) != 0),
              "Probe changed the attached-picture flag.");
        check(actual.codecName == avcodec_get_name(codec.codec_id), "Probe changed the codec name.");
        if (codec.codec_id == AV_CODEC_ID_NONE) {
            check(!actual.codecId.has_value(), "Unknown codec ID was represented as a known codec.");
        } else {
            check(actual.codecId == static_cast<std::int32_t>(codec.codec_id), "Probe changed the raw codec ID.");
        }
        check(tags(actual.metadata) == tags(original.metadata), "Probe changed raw stream metadata bytes.");
        check(actual.timeBase == std::optional<Rational>{{original.time_base.num, original.time_base.den}},
              "Probe changed the original stream time base.");
        const auto expectedStart = original.start_time == AV_NOPTS_VALUE ? std::nullopt :
            std::optional<std::int64_t>{original.start_time};
        check(actual.startPts == expectedStart, "Probe changed the original start PTS or its unknown status.");
        const auto expectedDuration = original.duration == AV_NOPTS_VALUE ? std::nullopt :
            std::optional<std::int64_t>{original.duration};
        check(actual.durationPts == expectedDuration, "Probe invented or changed a stream duration.");
        if (original.nb_frames == 0) {
            check(!actual.declaredFrameCount.has_value(), "Probe invented an undeclared frame count.");
        } else {
            check(actual.declaredFrameCount == static_cast<FrameIndex>(original.nb_frames),
                  "Probe changed the container-declared frame-count hint.");
        }
        if (codec.codec_type != AVMEDIA_TYPE_AUDIO) {
            check(!actual.audioChannelLayout.has_value(), "A non-audio stream acquired an audio layout.");
        }
        if (codec.codec_type != AVMEDIA_TYPE_VIDEO) {
            check(!actual.pixelFormat.has_value() && actual.componentBitDepths.empty(),
                  "A non-video stream acquired video pixel metadata.");
        }
    }
}

void startMs(const media::StreamInfo& stream, std::int64_t milliseconds) {
    check(stream.startPts.has_value() && stream.timeBase.has_value(), "Authored stream start is absent.");
    check(*stream.startPts * stream.timeBase->num * 1000 == milliseconds * stream.timeBase->den,
          "Probe rebased a stream or lost the authored offset.");
}

void multistreamInventory() {
    TestDirectory directory;
    const auto fixture = writeMultiStreamFixture(directory.path() / std::filesystem::path{u8"多流 元数据.mkv"});
    const auto before = fileBytes(fixture.path);
    const auto raw = inspect(fixture.path);
    check(raw->nb_streams == 6, "Fixture did not preserve all six authored streams.");
    auto info = take(media::probeMedia(sourceFor(fixture.path)), "probe six-stream MKV");
    checkFile(info, fixture.path);
    checkRawInventory(info, *raw);
    check(info.defaultVideoStream == 1, "The explicitly default second video was not selected.");
    hasTag(info.metadata, "title", "ACGV multistream metadata fixture");
    hasTag(info.metadata, "ACGV_FIXTURE_ID", "multistream-v1");
    const std::array<media::MediaType, 6> types{media::MediaType::Video, media::MediaType::Video,
        media::MediaType::Audio, media::MediaType::Audio, media::MediaType::Subtitle, media::MediaType::Attachment};
    const std::array<const char*, 5> languages{"eng", "jpn", "eng", "jpn", "fra"};
    const std::array<const char*, 5> titles{"First camera", "Second camera", "Mono commentary",
        "Stereo game audio", "Synthetic captions"};
    const std::array<std::int64_t, 5> starts{1000, 1100, 1500, 1750, 1200};
    for (std::size_t index = 0; index < types.size(); ++index) {
        check(info.streams[index].type == types[index], "Probe changed an authored media type.");
        if (index < languages.size()) {
            hasTag(info.streams[index].metadata, "language", languages[index]);
            hasTag(info.streams[index].metadata, "title", titles[index]);
            startMs(info.streams[index], starts[index]);
        }
    }
    for (std::size_t index = 0; index < 2; ++index) {
        const auto& stream = info.streams[index];
        check(stream.codecId == AV_CODEC_ID_FFV1, "Fixture video codec is not the authored FFV1.");
        named(stream.pixelFormat, AV_PIX_FMT_BGR0, "bgr0", "pixel format");
        check(stream.componentBitDepths == std::vector<std::int32_t>{8, 8, 8},
              "Probe lost the actual three 8-bit components or treated padding as a channel.");
        named(stream.color.matrix, AVCOL_SPC_RGB, "gbr", "color matrix");
        named(stream.color.range, AVCOL_RANGE_JPEG, "pc", "color range");
        named(stream.color.primaries, AVCOL_PRI_BT709, "bt709", "primaries");
        named(stream.color.transfer, AVCOL_TRC_BT709, "bt709", "transfer");
        check(!stream.color.chromaLocation.has_value(), "RGB chroma siting was invented.");
        check(!stream.displayTransform.matrix.has_value() &&
              stream.displayTransform.status == media::DisplayTransformStatus::Unspecified,
              "Absent display transform was mislabeled as an authored transform.");
    }
    check(info.streams[0].width == 64 && info.streams[0].height == 48 &&
          info.streams[0].sampleAspectRatio == std::optional<Rational>{{2, 1}},
          "The first stream lost its native dimensions or authored 2:1 SAR.");
    check(info.streams[1].width == 80 && info.streams[1].height == 60,
          "The second stream lost its distinct native dimensions.");
    for (std::size_t index = 2; index < 4; ++index) {
        const auto& stream = info.streams[index];
        const auto channels = static_cast<std::int32_t>(index - 1);
        check(stream.codecId == AV_CODEC_ID_PCM_S16LE && stream.sampleRate == 48000 && stream.channels == channels,
              "Probe changed authored PCM rate, codec or channel count.");
        check(stream.bitsPerCodedSample == 16, "Probe lost the PCM sample bit depth.");
        check(stream.audioChannelLayout.has_value(), "Audio layout inventory is absent.");
        const auto& layout = *stream.audioChannelLayout;
        check(raw->streams[index]->codecpar->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC,
              "This fixture no longer exercises Matroska's unspecified PCM speaker layout.");
        check(layout.order == media::ChannelOrder::Unspecified && layout.rawOrder == AV_CHANNEL_ORDER_UNSPEC &&
              layout.channelCount == channels && !layout.nativeMask.has_value() &&
              !layout.nonDiegeticMask.has_value() && layout.channelMap.empty(),
              "Probe guessed speaker positions from a container that only stored the channel count.");
        check(layout.description.has_value() && !layout.description->empty(), "Audio layout description is absent.");
    }
    check((info.streams[2].disposition & AV_DISPOSITION_COMMENT) != 0 &&
          (info.streams[3].disposition & AV_DISPOSITION_DEFAULT) != 0 &&
          (info.streams[4].disposition & AV_DISPOSITION_FORCED) != 0,
          "Authored commentary/default/forced dispositions were lost.");
    hasTag(info.streams[5].metadata, "filename", "synthetic-notes.txt");
    hasTag(info.streams[5].metadata, "mimetype", "text/plain");
    hasTag(info.streams[5].metadata, "title", "Fixture attachment");
    check(!info.streams[5].codecId.has_value(), "Text attachment was assigned a fabricated codec.");
    check(fileBytes(fixture.path) == before, "Metadata probing modified the input file.");
}

void readSelectedVideo(const MultiStreamFixture& fixture, std::int32_t selected, bool explicitSelection) {
    media::ReaderOptions options;
    if (explicitSelection) {
        options.videoStreamIndex = selected;
    }
    auto reader = take(media::SequentialVideoReader::open(sourceFor(fixture.path), options), "open chosen video");
    auto retainedInfo = reader->info();
    check(retainedInfo.defaultVideoStream == selected, "Reader opened a different stream from its metadata selection.");
    for (std::uint64_t index = 0; index < 3; ++index) {
        auto outcome = take(reader->readNext(), "read chosen video");
        const auto* frame = std::get_if<media::BgrFrame>(&outcome);
        check(frame != nullptr, "Reader reached EOF before the chosen video's authored frames.");
        check(frame->key.streamIndex == selected && frame->key.displayIndex == index,
              "Reader mixed packet streams or did not use sequential display indexes.");
        check(frame->key.originalPts == (selected == 0 ? 1000 : 1100) + static_cast<std::int64_t>(index) * 40 &&
              frame->key.timeBase == Rational{1, 1000}, "Chosen video PTS was rebased or came from another stream.");
        check(frame->width == (selected == 0 ? 64 : 80) && frame->height == (selected == 0 ? 48 : 60),
              "Reader decoded the wrong stream's raster.");
        check(frame->pixels && !frame->pixels->empty() && (*frame->pixels)[0] == expectedBgrByte(index, 0, 0, 0),
              "Chosen video pixels do not match independently authored frame IDs.");
    }
    const auto end = take(reader->readNext(), "read chosen video EOF");
    const auto* eof = std::get_if<media::EndOfStream>(&end);
    check(eof && eof->decodedFrames == 3, "Nonselected streams changed the chosen video's EOF frame count.");
    reader.reset();
    // The returned records own their strings/vectors after all reader/demux
    // resources have been released, including metadata for unselected streams.
    hasTag(retainedInfo.streams[0].metadata, "title", "First camera");
    hasTag(retainedInfo.streams[1].metadata, "title", "Second camera");
    hasTag(retainedInfo.streams[5].metadata, "filename", "synthetic-notes.txt");
}

void deterministicSelection() {
    TestDirectory directory;
    const std::array<VideoDefaults, 3> defaults{VideoDefaults::Second, VideoDefaults::Both, VideoDefaults::Neither};
    for (std::size_t index = 0; index < defaults.size(); ++index) {
        const auto fixture = writeMultiStreamFixture(directory.path() / ("default-" + std::to_string(index) + ".mkv"),
            defaults[index]);
        const auto before = fileBytes(fixture.path);
        const auto raw = inspect(fixture.path);
        const bool firstDefault = (raw->streams[0]->disposition & AV_DISPOSITION_DEFAULT) != 0;
        const bool secondDefault = (raw->streams[1]->disposition & AV_DISPOSITION_DEFAULT) != 0;
        check(firstDefault == (defaults[index] == VideoDefaults::Both) &&
              secondDefault == (defaults[index] != VideoDefaults::Neither),
              "Muxer did not preserve the test's authored default-disposition case.");
        const auto info = take(media::probeMedia(sourceFor(fixture.path)), "probe deterministic default selection");
        check(info.defaultVideoStream == fixture.expectedDefaultVideo,
              "Default choice must use default disposition, then the lowest ordinary video index.");
        readSelectedVideo(fixture, fixture.expectedDefaultVideo, false);
        if (index == 0) {
            for (std::int32_t selected = 0; selected < 2; ++selected) {
                media::ReaderOptions options;
                options.videoStreamIndex = selected;
                const auto chosen = take(media::probeMedia(sourceFor(fixture.path), options), "probe explicit video selection");
                check(chosen.defaultVideoStream == selected && chosen.streams.size() == 6,
                      "Explicit video selection discarded inventory or did not override the default.");
                readSelectedVideo(fixture, selected, true);
            }
            for (const auto invalid : std::array<std::int32_t, 6>{2, 3, 4, 5, 99, -1}) {
                media::ReaderOptions options;
                options.videoStreamIndex = invalid;
                expectError(media::probeMedia(sourceFor(fixture.path), options), ErrorCode::InvalidArgument,
                    "reject nonvideo/missing stream selection in probe");
                expectError(media::SequentialVideoReader::open(sourceFor(fixture.path), options), ErrorCode::InvalidArgument,
                    "reject nonvideo/missing stream selection in reader");
            }
        }
        check(fileBytes(fixture.path) == before, "Stream selection or decoding modified the source file.");
    }
}

void attachedPicture() {
    TestDirectory directory;
    const auto fixture = writeCoverFixture(directory.path() / "main video and cover.mp4");
    const auto before = fileBytes(fixture.path);
    const auto raw = inspect(fixture.path);
    check(raw->nb_streams == 2 && raw->streams[1]->codecpar->codec_id == AV_CODEC_ID_PNG &&
          (raw->streams[1]->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0,
          "MP4 fixture did not actually persist a PNG attached picture.");
    const auto info = take(media::probeMedia(sourceFor(fixture.path)), "probe attached picture");
    checkRawInventory(info, *raw);
    checkFile(info, fixture.path);
    check(info.defaultVideoStream == 0 && !info.streams[0].attachedPicture && info.streams[1].attachedPicture,
          "Attached cover was selected as the ordinary default video.");
    check(info.streams[0].codecId == AV_CODEC_ID_MPEG4 && info.streams[1].codecId == AV_CODEC_ID_PNG &&
          info.streams[1].width == 16 && info.streams[1].height == 16,
          "Probe lost the distinct regular-video/cover codec or dimensions.");
    hasTag(info.metadata, "title", "ACGV cover metadata fixture");
    hasTag(info.streams[0].metadata, "language", "eng");
    hasTag(info.streams[0].metadata, "handler_name", "Synthetic main video");
    check(!info.streams[1].color.primaries.has_value() && !info.streams[1].color.transfer.has_value(),
          "Probe guessed unspecified PNG-cover primaries or transfer.");
    auto reader = take(media::SequentialVideoReader::open(sourceFor(fixture.path)), "open main video beside cover");
    const auto outcome = take(reader->readNext(), "read main video beside cover");
    const auto* frame = std::get_if<media::BgrFrame>(&outcome);
    check(frame && frame->key.streamIndex == 0 && frame->width == 64 && frame->height == 48,
          "Reader decoded cover art as the main video.");
    reader.reset();
    media::ReaderOptions options;
    options.videoStreamIndex = 1;
    expectError(media::probeMedia(sourceFor(fixture.path), options), ErrorCode::InvalidArgument, "reject explicit cover selection");
    expectError(media::SequentialVideoReader::open(sourceFor(fixture.path), options), ErrorCode::InvalidArgument,
        "reject explicit cover decoding");
    check(fileBytes(fixture.path) == before, "Cover probing/selection modified the source.");
}

void displayMatrix() {
    TestDirectory directory;
    const auto fixture = writeCoverFixture(directory.path() / "90 degree display matrix.mp4", true);
    const auto before = fileBytes(fixture.path);
    const auto raw = inspect(fixture.path);
    const auto* side = av_packet_side_data_get(raw->streams[0]->codecpar->coded_side_data,
        raw->streams[0]->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    check(side && side->size == sizeof(fixture.authoredDisplayMatrix), "MP4 lost its authored display matrix.");
    std::array<std::int32_t, 9> actualMatrix{};
    std::memcpy(actualMatrix.data(), side->data, sizeof(actualMatrix));
    check(actualMatrix == fixture.authoredDisplayMatrix, "Muxing changed the authored matrix values.");
    const auto info = take(media::probeMedia(sourceFor(fixture.path)), "probe rotated input");
    const auto& transform = info.streams[0].displayTransform;
    check(transform.matrix == fixture.authoredDisplayMatrix,
          "Probe normalized or discarded raw fixed-point matrix values.");
    check(transform.matrixSource.has_value() && !transform.matrixSource->empty(), "Display matrix provenance is absent.");
    check(transform.rotationDegrees.has_value() && std::abs(*transform.rotationDegrees + 90.0) < 0.000001,
          "Probe changed FFmpeg's signed counterclockwise rotation hint.");
    check(transform.status == media::DisplayTransformStatus::RequiresNormalization,
          "A real rotated transform was treated as identity or unspecified.");
    check(info.streams[0].width == 64 && info.streams[0].height == 48,
          "Probe applied rotation to the coded raster dimensions.");
    expectError(media::SequentialVideoReader::open(sourceFor(fixture.path)), ErrorCode::Unsupported,
        "reject unimplemented display normalization");
    check(fileBytes(fixture.path) == before, "Rotated-input inspection modified the source.");
}

void metadataBudgets() {
    TestDirectory directory;
    const auto fixture = writeMultiStreamFixture(directory.path() / "metadata budgets.mkv");
    const auto before = fileBytes(fixture.path);
    for (const bool bytes : {true, false}) {
        media::ReaderOptions options;
        if (bytes) {
            options.maxMetadataBytes = 1;
        } else {
            options.maxMetadataEntries = 1;
        }
        expectError(media::probeMedia(sourceFor(fixture.path), options), ErrorCode::ResourceExhausted,
            "fail an insufficient positive metadata budget");
        expectError(media::SequentialVideoReader::open(sourceFor(fixture.path), options), ErrorCode::ResourceExhausted,
            "fail reader metadata budget without partial inventory");
        if (bytes) {
            options.maxMetadataBytes = 0;
        } else {
            options.maxMetadataEntries = 0;
        }
        expectError(media::probeMedia(sourceFor(fixture.path), options), ErrorCode::InvalidArgument,
            "reject zero metadata budget");
    }
    const auto info = take(media::probeMedia(sourceFor(fixture.path)), "probe after metadata budget failures");
    check(info.streams.size() == 6, "Failed metadata copies poisoned a later complete probe.");
    check(fileBytes(fixture.path) == before, "Metadata-budget failures modified the source.");
}

} // namespace

int main() {
    TestRun tests;
    tests.group("six-stream MKV raw metadata and source identity", multistreamInventory);
    tests.group("deterministic defaults and explicit ordinary-video selection", deterministicSelection);
    tests.group("MP4 attached picture inventory and exclusion", attachedPicture);
    tests.group("raw MP4 display matrix and unsupported normalization", displayMatrix);
    tests.group("metadata budgets fail without partial inventory", metadataBudgets);
    return tests.finish();
}
