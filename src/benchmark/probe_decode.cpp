#include "acgv/benchmark/probe_decode.hpp"
#include "acgv/diagnostics/process_metrics.hpp"
#include "acgv/media/reader.hpp"
#include "acgv/media/source_fingerprint.hpp"
#include "acgv/benchmark_build_info.hpp"
#include "json.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace acgv::benchmark {
namespace {
using Clock = std::chrono::steady_clock;
using Point = Clock::time_point;
using json::Value;
using diagnostics::ProcessMetrics;

std::int64_t nanoseconds(Point start, Point end) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
}
double seconds(Point start, Point end) { return std::chrono::duration<double>(end - start).count(); }
std::string utf8Path(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}
std::string utcNow() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &now) != 0) return "unavailable";
#else
    if (gmtime_r(&now, &utc) == nullptr) return "unavailable";
#endif
    std::array<char, 32> text{};
    if (std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", &utc) == 0) return "unavailable";
    return text.data();
}
std::string_view codeName(ErrorCode code) {
    switch (code) {
    case ErrorCode::InvalidArgument: return "InvalidArgument";
    case ErrorCode::InvalidConfig: return "InvalidConfig";
    case ErrorCode::InvalidCandidate: return "InvalidCandidate";
    case ErrorCode::Unsupported: return "Unsupported";
    case ErrorCode::IoError: return "IoError";
    case ErrorCode::ResourceExhausted: return "ResourceExhausted";
    case ErrorCode::DecodeError: return "DecodeError";
    case ErrorCode::EncodeError: return "EncodeError";
    case ErrorCode::MuxError: return "MuxError";
    case ErrorCode::TimestampUnreliable: return "TimestampUnreliable";
    case ErrorCode::Conflict: return "Conflict";
    case ErrorCode::NeedsReview: return "NeedsReview";
    case ErrorCode::Cancelled: return "Cancelled";
    case ErrorCode::InternalError: return "InternalError";
    }
    return "InternalError";
}
Value errorJson(const std::optional<Error>& error) {
    if (!error) return json::null();
    return json::object({{"code", json::string(codeName(error->code))},
        {"message", json::string(error->message)},
        {"library", error->library ? json::string(*error->library) : json::null()},
        {"libraryCode", json::optionalExact(error->libraryCode)}});
}
Value missingJson(const std::vector<diagnostics::MissingMetric>& missing) {
    std::vector<Value> values;
    for (const auto& entry : missing) values.push_back(json::object({
        {"metric", json::string(entry.metric)}, {"value", json::null()},
        {"reason", json::string(entry.reason)}}));
    return json::array(values);
}
Value metricsJson(const ProcessMetrics& metrics) {
    return json::object({{"userCpuNanoseconds", json::optionalExact(metrics.userCpuNanoseconds)},
        {"kernelCpuNanoseconds", json::optionalExact(metrics.kernelCpuNanoseconds)},
        {"workingSetBytes", json::optionalExact(metrics.workingSetBytes)},
        {"peakWorkingSetBytes", json::optionalExact(metrics.peakWorkingSetBytes)},
        {"privateBytes", json::optionalExact(metrics.privateBytes)},
        {"missing", missingJson(metrics.missing)}});
}
Value rationalJson(const std::optional<Rational>& value) {
    return value ? json::object({{"num", json::integer(value->num)},
        {"den", json::integer(value->den)}}) : json::null();
}
Value timestampJson(const std::optional<Timestamp>& value) {
    return value ? json::object({{"ticks", json::exact(value->ticks)},
        {"timeBase", rationalJson(value->timeBase)}}) : json::null();
}
Value environmentJson(const diagnostics::ProcessEnvironment& environment) {
    const auto textOrNull = [](const std::string& value) {
        return value.empty() ? json::null() : json::string(value);
    };
    return json::object({{"osName", textOrNull(environment.osName)},
        {"osVersion", textOrNull(environment.osVersion)},
        {"architecture", textOrNull(environment.architecture)},
        {"cpuModel", textOrNull(environment.cpuModel)},
        {"logicalProcessors", environment.logicalProcessors
            ? json::integer(*environment.logicalProcessors) : json::null()},
        {"processorBasis", json::string(environment.processorBasis)},
        {"totalPhysicalMemoryBytes", json::optionalExact(environment.totalPhysicalMemoryBytes)},
        {"resourceMethod", json::string(environment.resourceMethod)},
        {"missing", missingJson(environment.missing)},
        {"gpu", json::null()}, {"storage", json::null()}, {"displayDpi", json::null()},
        {"powerThermalState", json::null()}, {"backgroundLoad", json::null()}});
}
Value buildJson() {
    return json::object({{"projectVersion", json::string(ACGV_BENCH_PROJECT_VERSION)},
        {"gitCommit", json::string(ACGV_BENCH_GIT_COMMIT)},
        {"sourceState", json::string(ACGV_BENCH_SOURCE_STATE)},
        {"sourceSnapshotSha256", json::string(ACGV_BENCH_SOURCE_SHA256)},
        {"sourceCensus", json::string("benchmark-source-sha256.txt in build directory")},
        {"configuration", json::string(ACGV_BENCH_CONFIGURATION)},
        {"compiler", json::string(ACGV_BENCH_COMPILER)},
        {"cmake", json::string(ACGV_BENCH_CMAKE_VERSION)},
        {"ffmpeg", json::string(av_version_info())},
        {"avformatVersion", json::integer(avformat_version())},
        {"avcodecVersion", json::integer(avcodec_version())},
        {"avutilVersion", json::integer(avutil_version())},
        {"swscaleVersion", json::integer(swscale_version())},
        {"opencv", json::null()},
        {"opencvReason", json::string("Not linked or used by the probe-decode benchmark.")}});
}
Value configJson(const ProbeDecodeOptions& options) {
    return json::object({{"warmupRuns", json::integer(options.warmupRuns)},
        {"measuredRuns", json::integer(options.measuredRuns)},
        {"sampleIntervalMs", json::integer(options.sampleIntervalMs)},
        {"decoderThreadsRequested", json::integer(options.reader.decoderThreads)},
        {"effectiveDecoderThreads", json::null()},
        {"videoStreamRequested", options.reader.videoStreamIndex
            ? json::integer(*options.reader.videoStreamIndex) : json::null()},
        {"maxFrameBytes", json::exact(options.reader.maxFrameBytes)},
        {"maxMetadataBytes", json::exact(options.reader.maxMetadataBytes)},
        {"maxMetadataEntries", json::exact(options.reader.maxMetadataEntries)},
        {"backendRequested", json::string("CPU")}, {"backendEffective", json::string("CPU")},
        {"outputPixelFormat", json::string("bgr24")},
        {"spatialSampling", json::string("native dimensions; every decoded display frame")},
        {"frameRetention", json::string("one returned frame at a time; no frame cache")}});
}
Value workloadJson(const std::filesystem::path& path, const std::optional<media::MediaInfo>& info) {
    const media::StreamInfo* selected = nullptr;
    if (info && info->defaultVideoStream) {
        for (const auto& stream : info->streams)
            if (stream.index == *info->defaultVideoStream) selected = &stream;
    }
    return json::object({{"inputPath", json::string(utf8Path(path))},
        {"fileSizeBytes", info ? json::exact(info->fileSize) : json::null()},
        {"container", info ? json::string(info->containerName) : json::null()},
        {"selectedStream", selected ? json::integer(selected->index) : json::null()},
        {"codec", selected ? json::string(selected->codecName) : json::null()},
        {"pixelFormat", selected && selected->pixelFormat && selected->pixelFormat->name
            ? json::string(*selected->pixelFormat->name) : json::null()},
        {"width", selected ? json::integer(selected->width) : json::null()},
        {"height", selected ? json::integer(selected->height) : json::null()},
        {"sampleAspectRatio", selected ? rationalJson(selected->sampleAspectRatio) : json::null()},
        {"declaredAverageFrameRate", selected ? rationalJson(selected->averageFrameRate) : json::null()},
        {"containerDurationHint", info ? timestampJson(info->containerDuration) : json::null()},
        {"verifiedDurationSeconds", json::null()}, {"mediaRealtimeFactor", json::null()},
        {"audioDecoded", json::boolean(false)}});
}
Value missingMeasurements() {
    return missingJson({{"gpu", "N/A: CPU headless benchmark does not initialize GPU APIs; no GPU counters collected."},
        {"ioBytes", "Process or storage IO counters are not collected; input size is not IO traffic."},
        {"verifiedDurationSeconds", "No independent final presentation boundary audited by this benchmark."},
        {"mediaRealtimeFactor", "Unavailable without verified media duration; average FPS is not a frame clock."},
        {"effectiveDecoderThreads", "Reader exposes the requested thread limit, not FFmpeg's effective worker count."},
        {"controlledAllocationPeakBytes", "Reader limit is an allocation limit, not a measured total/RSS peak."},
        {"powerThermalState", "Not collected; no controlled thermal or power-state claim."},
        {"backgroundLoad", "Other process load is not sampled or controlled."},
        {"storage", "Storage device and physical cache residency are not collected."},
        {"displayDpi", "Headless workload; display configuration is not collected."},
        {"instrumentationOverheadSeconds", "Sampling, thread startup/shutdown and sample IO are included, but overhead is not independently isolated."},
        {"conversionSeconds", "Conversion and source checks are integrated in readNext; no separate conversion timer."}});
}
std::vector<Value> measurementNotes() {
    return {json::string("Input probe and SHA-256 pre-read warm the file cache; no cold-cache or steady-state claim."),
        json::string("Each run separately probes, opens a new sequential reader (which probes again), decodes all frames and drains to EOF."),
        json::string("decodeAndConvertSeconds includes readNext demux/decode/BGR conversion/allocation/source checks and small caller counters."),
        json::string("wallSeconds uses resource endpoint midpoints; raw collection ranges bound endpoint uncertainty. CPU counters are non-atomic OS snapshots."),
        json::string("Sampling thread startup/shutdown and periodic JSONL IO are included in process CPU and wall; final report serialization and input hashes are excluded."),
        json::string("OS peak working set is a process-lifetime high-water mark, not a per-run or per-stage peak."),
        json::string("Sampled memory peaks can miss short spikes. Midpoint-linear time-weighted means use only adjacent available samples."),
        json::string("Warmup, failed and cancelled runs are retained. Summary uses successful measured runs and explicitly counts excluded/unfinished runs."),
        json::string("P95 is nearest-rank ceil(0.95*n); with five runs it is the observed maximum and is not a tail guarantee."),
        json::string("All 64-bit counters, byte counts, PTS and nanoseconds are exact decimal strings; times/percentages are finite JSON numbers."),
        json::string("Diagnostic strings use valid UTF-8; invalid bytes are replaced with U+FFFD. SHA-256 identifies input contents independently."),
        json::string("These synthetic short runs establish instrumentation and size-path evidence, not Windows 11 acceptance or resource-optimal policy.")};
}
Status writeJson(const std::filesystem::path& path, const Value& value) {
    std::ofstream output{path, std::ios::binary | std::ios::out};
    if (!output) return makeError(ErrorCode::IoError, "Cannot create benchmark report.");
    output << value.text << '\n'; output.close();
    if (!output) return makeError(ErrorCode::IoError, "Cannot complete benchmark report; partial file retained.");
    return success();
}
bool sameSource(const media::MediaInfo& left, const media::MediaInfo& right) {
    return left.fileIdentity && right.fileIdentity && left.lastModified && right.lastModified
        && left.fileIdentity == right.fileIdentity && left.lastModified == right.lastModified
        && left.fileSize == right.fileSize && left.defaultVideoStream == right.defaultVideoStream;
}
Value sourceSnapshotJson(const std::optional<media::MediaInfo>& info) {
    if (!info) return json::null();
    Value identity{}, modified{};
    if (info->fileIdentity) {
        const auto& file = *info->fileIdentity;
        identity = json::object({{"kind", json::string(file.kind == media::FileIdentityKind::PosixDeviceInode
            ? "PosixDeviceInode" : "WindowsVolumeFileIndex")},
            {"volumeOrDevice", json::exact(file.volumeOrDevice)},
            {"fileIndexOrInode", json::exact(file.fileIndexOrInode)}});
    }
    if (info->lastModified) {
        if (const auto* posix = std::get_if<media::UnixFileModificationTime>(&*info->lastModified))
            modified = json::object({{"secondsSince1970", json::exact(posix->secondsSince1970)},
                {"nanoseconds", json::integer(posix->nanoseconds)}});
        else modified = json::object({{"ticks100nsSince1601", json::exact(
            std::get<media::WindowsFileModificationTime>(*info->lastModified).ticks100nsSince1601)}});
    }
    return json::object({{"fileSizeBytes", json::exact(info->fileSize)},
        {"identity", identity}, {"lastModified", modified}});
}
std::optional<std::uint64_t> difference(const std::optional<std::uint64_t>& first,
                                      const std::optional<std::uint64_t>& last) {
    if (!first || !last || *last < *first) return {};
    return *last - *first;
}
std::optional<std::uint64_t> sum(const std::optional<std::uint64_t>& first,
                               const std::optional<std::uint64_t>& second) {
    if (!first || !second || *first > std::numeric_limits<std::uint64_t>::max() - *second) return {};
    return *first + *second;
}
struct TimedSample {
    Point begin{};
    Point end{};
    ProcessMetrics metrics{};
    [[nodiscard]] Point midpoint() const { return begin + (end - begin) / 2; }
};
TimedSample capture() {
    TimedSample result; result.begin = Clock::now();
    result.metrics = diagnostics::sampleProcessMetrics(); result.end = Clock::now(); return result;
}
struct SampledMemory {
    std::optional<std::uint64_t> peak{};
    long double integral{};
    std::int64_t coveredNanoseconds{};
    void add(std::optional<std::uint64_t> current, std::optional<std::uint64_t> previous,
             std::int64_t interval) {
        if (current) peak = peak ? std::max(*peak, *current) : current;
        if (current && previous && interval > 0) {
            integral += (static_cast<long double>(*current) + static_cast<long double>(*previous))
                * 0.5L * static_cast<long double>(interval);
            coveredNanoseconds += interval;
        }
    }
    [[nodiscard]] Value average() const {
        return coveredNanoseconds > 0 ? json::real(static_cast<double>(
            integral / static_cast<long double>(coveredNanoseconds))) : json::null();
    }
};
class Sampler {
public:
    Sampler(const std::filesystem::path& path, std::string runId, std::uint32_t interval)
        : output_(path, std::ios::binary | std::ios::out), runId_(std::move(runId)), interval_(interval) {}
    ~Sampler() { stopThread(); }
    Status start() {
        if (!output_) return makeError(ErrorCode::IoError, "Cannot create raw resource sample file.");
        base_ = Clock::now(); first_ = capture(); append(first_, "begin");
        if (!output_) return makeError(ErrorCode::IoError, "Cannot write initial resource sample.");
        thread_ = std::thread([this] {
            try {
                std::unique_lock lock{mutex_};
                while (!wake_.wait_for(lock, std::chrono::milliseconds{interval_}, [this] { return stopping_; })) {
                    lock.unlock(); const auto sample = capture(); append(sample, "periodic");
                    ++periodicCount_; lock.lock();
                    if (!output_) { threadError_ = "Raw resource sample write failed."; break; }
                }
            } catch (const std::exception& error) { threadError_ = error.what(); }
            catch (...) { threadError_ = "Resource sampler failed with an unknown exception."; }
        });
        started_ = true; return success();
    }
    Status finish() {
        stopThread(); last_ = capture(); append(last_, "end"); output_.close();
        endpointsCaptured_ = true;
        if (!threadError_.empty()) return makeError(ErrorCode::IoError, threadError_);
        if (!output_) return makeError(ErrorCode::IoError, "Cannot complete raw resource samples; partial file retained.");
        return success();
    }
    [[nodiscard]] bool started() const noexcept { return started_; }
    [[nodiscard]] double wallSeconds() const { return seconds(first_.midpoint(), last_.midpoint()); }
    [[nodiscard]] double envelopeSeconds() const { return seconds(first_.begin, last_.end); }
    [[nodiscard]] const ProcessMetrics& firstMetrics() const { return first_.metrics; }
    [[nodiscard]] const ProcessMetrics& lastMetrics() const { return last_.metrics; }
    [[nodiscard]] Value report(std::string_view filename, const diagnostics::ProcessEnvironment& environment) const {
        const auto normalPeak = cpuPeakPercent_ && environment.logicalProcessors
            ? std::optional<double>{*cpuPeakPercent_ / static_cast<double>(*environment.logicalProcessors)} : std::nullopt;
        return json::object({{"rawFile", json::string(filename)},
            {"sampleCount", json::integer(sampleCount_)}, {"periodicSampleCount", json::integer(periodicCount_)},
            {"sampleIntervalMs", json::integer(interval_)},
            {"endpointSnapshotsAvailable", json::boolean(endpointsCaptured_)},
            {"rawFileComplete", json::boolean(endpointsCaptured_ && static_cast<bool>(output_) && threadError_.empty())},
            {"sampledWorkingSetPeakBytes", json::optionalExact(workingSet_.peak)},
            {"sampledWorkingSetTimeWeightedMeanBytes", workingSet_.average()},
            {"workingSetCoverageNanoseconds", json::exact(workingSet_.coveredNanoseconds)},
            {"sampledPrivateBytesPeak", json::optionalExact(privateBytes_.peak)},
            {"sampledPrivateBytesTimeWeightedMean", privateBytes_.average()},
            {"privateBytesCoverageNanoseconds", json::exact(privateBytes_.coveredNanoseconds)},
            {"osProcessLifetimePeakWorkingSetBytes", json::optionalExact(osPeak_)},
            {"sampledCpuCoreEquivalentPeakPercent", json::optionalReal(cpuPeakPercent_)},
            {"sampledCpuNormalizedPeakPercent", json::optionalReal(normalPeak)},
            {"noPeriodicSamples", json::boolean(periodicCount_ == 0)},
            {"shorterThanSamplingInterval", endpointsCaptured_
                ? json::boolean(wallSeconds() * 1000.0 < interval_) : json::null()},
            {"peakScope", json::string("sampled process values; OS high-water mark separately identified")},
            {"endpointMetricsMissing", missingJson(endpointMissing())}});
    }
private:
    void stopThread() {
        { std::lock_guard lock{mutex_}; stopping_ = true; }
        wake_.notify_all(); if (thread_.joinable()) thread_.join();
    }
    std::vector<diagnostics::MissingMetric> endpointMissing() const {
        auto result = first_.metrics.missing;
        result.insert(result.end(), last_.metrics.missing.begin(), last_.metrics.missing.end()); return result;
    }
    void append(const TimedSample& sample, std::string_view kind) {
        const auto interval = previous_ ? nanoseconds(previous_->midpoint(), sample.midpoint()) : 0;
        workingSet_.add(sample.metrics.workingSetBytes, previous_ ? previous_->metrics.workingSetBytes : std::nullopt, interval);
        privateBytes_.add(sample.metrics.privateBytes, previous_ ? previous_->metrics.privateBytes : std::nullopt, interval);
        if (sample.metrics.peakWorkingSetBytes)
            osPeak_ = osPeak_ ? std::max(*osPeak_, *sample.metrics.peakWorkingSetBytes) : sample.metrics.peakWorkingSetBytes;
        if (previous_ && interval > 0) {
            const auto delta = sum(difference(previous_->metrics.userCpuNanoseconds, sample.metrics.userCpuNanoseconds),
                                   difference(previous_->metrics.kernelCpuNanoseconds, sample.metrics.kernelCpuNanoseconds));
            if (delta) {
                const auto percent = static_cast<double>(*delta) / static_cast<double>(interval) * 100.0;
                cpuPeakPercent_ = cpuPeakPercent_ ? std::max(*cpuPeakPercent_, percent) : percent;
            }
        }
        output_ << json::object({{"runId", json::string(runId_)}, {"index", json::integer(sampleCount_)},
            {"kind", json::string(kind)}, {"collectionBeginOffsetNs", json::exact(nanoseconds(base_, sample.begin))},
            {"collectionEndOffsetNs", json::exact(nanoseconds(base_, sample.end))},
            {"midpointOffsetNs", json::exact(nanoseconds(base_, sample.midpoint()))},
            {"metrics", metricsJson(sample.metrics)}}).text << '\n';
        output_.flush(); ++sampleCount_; previous_ = sample;
    }
    std::ofstream output_;
    std::string runId_;
    std::uint32_t interval_;
    Point base_{};
    TimedSample first_{}, last_{};
    std::optional<TimedSample> previous_{};
    SampledMemory workingSet_{}, privateBytes_{};
    std::optional<std::uint64_t> osPeak_{};
    std::optional<double> cpuPeakPercent_{};
    std::uint32_t sampleCount_{}, periodicCount_{};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    bool stopping_{false}, started_{false}, endpointsCaptured_{false};
    std::string threadError_{};
};

struct RunResult {
    Value report{};
    std::optional<Error> error{};
    double wallSeconds{};
    double decodeSeconds{};
    std::optional<double> cpuSeconds{};
    std::uint64_t decodedFrames{};
};
RunResult runOnce(const ProbeDecodeOptions& options, const media::SourceSpec& source,
                  const media::MediaInfo& baseline, const std::string& inputHash,
                  const diagnostics::ProcessEnvironment& environment,
                  std::uint32_t index, std::stop_token stop) {
    RunResult result;
    std::ostringstream name; name << "run-" << std::setfill('0') << std::setw(4) << index;
    const auto id = name.str(); const auto samplesName = id + ".resources.jsonl";
    const auto startedUtc = utcNow();
    Sampler sampler{options.outputDirectory / samplesName, id, options.sampleIntervalMs};
    auto sampled = sampler.start(); if (const auto* error = errorIf(sampled)) result.error = *error;
    std::optional<media::MediaInfo> info{};
    std::unique_ptr<media::SequentialVideoReader> reader;
    std::uint64_t pixelBytes{}, bufferBytes{}, missingPts{}, unreliablePts{}, formatChanges{};
    std::optional<std::uint64_t> formatEpoch{};
    std::optional<Timestamp> firstPts{}, lastPts{};
    bool eof = false, snapshotMatches = false;
    bool probeAttempted = false, openAttempted = false, decodeAttempted = false;
    double probeSeconds{}, openSeconds{}, decodeSeconds{}, cleanupSeconds{};
    const auto workloadStart = Clock::now();
    if (!result.error) {
        probeAttempted = true;
        auto begin = Clock::now();
        auto probed = media::probeMedia(source, options.reader, stop);
        probeSeconds = seconds(begin, Clock::now());
        if (const auto* error = errorIf(probed)) result.error = *error;
        else {
            info = std::get<media::MediaInfo>(std::move(probed)); snapshotMatches = sameSource(baseline, *info);
            if (!snapshotMatches) result.error = makeError(ErrorCode::Conflict, "Source snapshot changed before measured decode.");
        }
    }
    if (!result.error) {
        openAttempted = true;
        const auto begin = Clock::now();
        auto opened = media::SequentialVideoReader::open(source, options.reader, stop);
        openSeconds = seconds(begin, Clock::now());
        if (const auto* error = errorIf(opened)) result.error = *error;
        else {
            reader = std::get<std::unique_ptr<media::SequentialVideoReader>>(std::move(opened));
            if (!sameSource(baseline, reader->info())) {
                snapshotMatches = false; result.error = makeError(ErrorCode::Conflict, "Source snapshot changed during reader open.");
            }
        }
    }
    if (!result.error) {
        decodeAttempted = true;
        const auto begin = Clock::now();
        for (;;) {
            auto read = reader->readNext(stop);
            if (const auto* error = errorIf(read)) { result.error = *error; break; }
            const auto& outcome = std::get<media::ReadOutcome>(read);
            if (const auto* end = std::get_if<media::EndOfStream>(&outcome)) {
                eof = end->decodedFrames == result.decodedFrames;
                if (!eof) result.error = makeError(ErrorCode::InternalError, "Reader EOF count disagrees with delivered frames.");
                break;
            }
            const auto& frame = std::get<media::BgrFrame>(outcome);
            const auto bytes = static_cast<std::uint64_t>(frame.width) * static_cast<std::uint64_t>(frame.height) * 3U;
            const auto storage = static_cast<std::uint64_t>(frame.pixels->size());
            if (result.decodedFrames == std::numeric_limits<std::uint64_t>::max()
                || pixelBytes > std::numeric_limits<std::uint64_t>::max() - bytes
                || bufferBytes > std::numeric_limits<std::uint64_t>::max() - storage) {
                result.error = makeError(ErrorCode::ResourceExhausted, "Benchmark counter would overflow."); break;
            }
            if (frame.key.originalPts) {
                const Timestamp pts{*frame.key.originalPts, frame.key.timeBase};
                if (result.decodedFrames == 0) firstPts = pts;
                lastPts = pts;
            } else { ++missingPts; lastPts.reset(); }
            if (frame.key.timestampQuality == TimestampQuality::Unreliable) ++unreliablePts;
            if (formatEpoch && *formatEpoch != frame.formatEpoch) ++formatChanges;
            formatEpoch = frame.formatEpoch;
            ++result.decodedFrames; pixelBytes += bytes; bufferBytes += storage;
        }
        decodeSeconds = seconds(begin, Clock::now());
    }
    const bool cleanupAttempted = static_cast<bool>(reader);
    const auto cleanupStart = Clock::now(); reader.reset(); cleanupSeconds = seconds(cleanupStart, Clock::now());
    const auto workloadEnd = Clock::now();
    if (sampler.started()) {
        sampled = sampler.finish();
        if (const auto* error = errorIf(sampled)) result.error = *error;
        result.wallSeconds = sampler.wallSeconds();
    }
    result.decodeSeconds = decodeSeconds;
    const auto user = sampler.started() ? difference(sampler.firstMetrics().userCpuNanoseconds,
                                                     sampler.lastMetrics().userCpuNanoseconds) : std::nullopt;
    const auto kernel = sampler.started() ? difference(sampler.firstMetrics().kernelCpuNanoseconds,
                                                       sampler.lastMetrics().kernelCpuNanoseconds) : std::nullopt;
    const auto total = sum(user, kernel);
    const auto percent = total && result.wallSeconds > 0.0
        ? std::optional<double>{static_cast<double>(*total) / (result.wallSeconds * 1.0e9) * 100.0} : std::nullopt;
    const auto normalized = percent && environment.logicalProcessors && *environment.logicalProcessors > 0
        ? std::optional<double>{*percent / static_cast<double>(*environment.logicalProcessors)} : std::nullopt;
    if (total) result.cpuSeconds = static_cast<double>(*total) / 1.0e9;
    const auto status = !result.error ? "success" : result.error->code == ErrorCode::Cancelled ? "cancelled" : "failed";
    result.report = json::object({{"schemaVersion", json::integer(std::uint32_t{1})},
        {"run", json::object({{"id", json::string(id)}, {"index", json::integer(index)},
            {"phase", json::string(index < options.warmupRuns ? "warmup" : "measured")},
            {"startedUtc", json::string(startedUtc)}, {"completedUtc", json::string(utcNow())}})},
        {"inputSha256", json::string(inputHash)}, {"workload", workloadJson(options.input, info)},
        {"configuration", configJson(options)},
        {"timing", json::object({{"wallSeconds", sampler.started() ? json::real(result.wallSeconds) : json::null()},
            {"instrumentedEnvelopeSeconds", sampler.started() ? json::real(sampler.envelopeSeconds()) : json::null()},
            {"workloadWallSeconds", probeAttempted ? json::real(seconds(workloadStart, workloadEnd)) : json::null()},
            {"probeSeconds", probeAttempted ? json::real(probeSeconds) : json::null()},
            {"openSeconds", openAttempted ? json::real(openSeconds) : json::null()},
            {"decodeAndConvertSeconds", decodeAttempted ? json::real(decodeSeconds) : json::null()},
            {"cleanupSeconds", cleanupAttempted ? json::real(cleanupSeconds) : json::null()}})},
        {"counts", json::object({{"decodedFrames", json::exact(result.decodedFrames)},
            {"bgrPixelBytes", json::exact(pixelBytes)}, {"bgrBufferBytes", json::exact(bufferBytes)},
            {"missingOriginalPtsFrames", json::exact(missingPts)}, {"unreliablePtsFrames", json::exact(unreliablePts)},
            {"formatEpochChanges", json::exact(formatChanges)},
            {"firstRawPts", timestampJson(firstPts)}, {"lastRawPts", timestampJson(lastPts)}})},
        {"throughput", json::object({{"decodedDisplayFramesPerSecond", !result.error && eof && decodeSeconds > 0.0
            ? json::real(static_cast<double>(result.decodedFrames) / decodeSeconds) : json::null()},
            {"scope", json::string("entire readNext loop including BGR conversion and counters; excludes probe/open")},
            {"mediaRealtimeFactor", json::null()}})},
        {"cpu", json::object({{"userNanoseconds", json::optionalExact(user)},
            {"kernelNanoseconds", json::optionalExact(kernel)}, {"totalNanoseconds", json::optionalExact(total)},
            {"coreEquivalentPercent", json::optionalReal(percent)}, {"normalizedPercent", json::optionalReal(normalized)},
            {"logicalProcessors", environment.logicalProcessors ? json::integer(*environment.logicalProcessors) : json::null()},
            {"processorBasis", json::string(environment.processorBasis)},
            {"scope", json::string("this process and all its threads, excludes children; sampling overhead included")},
            {"deltaUnavailableReason", total ? json::null() : json::string("Missing/nonmonotonic endpoint counters or checked sum overflow.")}})},
        {"resources", sampler.report(samplesName, environment)}, {"missingMetrics", missingMeasurements()},
        {"outcome", json::object({{"status", json::string(status)}, {"eofVerified", json::boolean(eof)},
            {"sourceSnapshotMatches", json::boolean(snapshotMatches)}, {"error", errorJson(result.error)}})}
    });
    return result;
}
Value statistics(std::vector<double> values) {
    if (values.empty()) return json::object({{"count", json::integer(std::uint32_t{0})},
        {"min", json::null()}, {"median", json::null()}, {"max", json::null()}, {"p95", json::null()}});
    std::sort(values.begin(), values.end()); const auto count = values.size();
    const auto median = count % 2 == 0 ? (values[count / 2 - 1] + values[count / 2]) / 2.0 : values[count / 2];
    const auto percentileIndex = (95U * count + 99U) / 100U - 1U;
    return json::object({{"count", json::integer(static_cast<std::uint32_t>(count))},
        {"min", json::real(values.front())}, {"median", json::real(median)},
        {"max", json::real(values.back())}, {"p95", json::real(values[percentileIndex])}});
}
RunResult interruptedRunRecord(std::uint32_t index, const ProbeDecodeOptions& options, Error error) {
    RunResult result;
    result.error = std::move(error);
    std::ostringstream name;
    name << "run-" << std::setfill('0') << std::setw(4) << index;
    result.report = json::object({{"schemaVersion", json::integer(std::uint32_t{1})},
        {"run", json::object({{"id", json::string(name.str())}, {"index", json::integer(index)},
            {"phase", json::string(index < options.warmupRuns ? "warmup" : "measured")},
            {"completedUtc", json::string(utcNow())}})},
        {"counts", json::null()}, {"timing", json::null()}, {"cpu", json::null()},
        {"resources", json::object({{"rawFile", json::string(name.str() + ".resources.jsonl")},
            {"complete", json::boolean(false)},
            {"reason", json::string("Exceptional failure; any created raw file is retained and may be partial.")}})},
        {"outcome", json::object({{"status", json::string("failed")},
            {"eofVerified", json::boolean(false)}, {"error", errorJson(result.error)}})}
    });
    return result;
}
Status validate(const ProbeDecodeOptions& options) {
    if (options.input.empty() || options.outputDirectory.empty())
        return makeError(ErrorCode::InvalidArgument, "Input and a new output directory are required.");
    if (options.warmupRuns > 10 || options.measuredRuns == 0 || options.measuredRuns > 100
        || options.sampleIntervalMs == 0 || options.sampleIntervalMs > 60000
        || options.reader.decoderThreads < 1 || options.reader.decoderThreads > 64
        || options.reader.maxFrameBytes == 0
        || options.reader.maxFrameBytes > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
        || options.reader.maxMetadataBytes == 0
        || options.reader.maxMetadataEntries == 0
        || (options.reader.videoStreamIndex && *options.reader.videoStreamIndex < 0))
        return makeError(ErrorCode::InvalidArgument, "Benchmark option is outside its documented range.");
    return success();
}

} // namespace

std::string probeDecodeUsage() {
    return "acgv_bench probe-decode --input PATH --output-dir NEWDIR [--warmup 1] [--repeats 5] "
        "[--sample-ms 200] [--threads 1] [--stream N] [--max-frame-bytes N]\n"
        "Ranges: warmup 0..10, repeats 1..100, sample-ms 1..60000, threads 1..64, stream 0..2147483647, "
        "max-frame-bytes 1..9223372036854775807 (production reader limit).\n"
        "The output directory must be new and its parent must exist. Failed batches are retained.\n"
        "CPU native-size sequential decoding only; missing GPU/duration/IO metrics remain null.\n";
}
Result<ProbeDecodeOptions> parseProbeDecodeArguments(std::span<const std::string> arguments) {
    if (arguments.empty() || arguments.front() != "probe-decode")
        return makeError(ErrorCode::InvalidArgument, "Expected probe-decode subcommand.");
    ProbeDecodeOptions result; std::set<std::string> seen;
    for (std::size_t index = 1; index < arguments.size(); index += 2) {
        const auto& key = arguments[index];
        if (index + 1 >= arguments.size() || !seen.insert(key).second)
            return makeError(ErrorCode::InvalidArgument, "Missing option value or duplicate option.");
        const auto& value = arguments[index + 1];
        if (key == "--input" || key == "--output-dir") {
            if (value.empty() || value.find('\0') != std::string::npos)
                return makeError(ErrorCode::InvalidArgument, "Path is empty or contains an embedded null.");
            const std::u8string path{reinterpret_cast<const char8_t*>(value.data()), value.size()};
            if (key == "--input") result.input = std::filesystem::path{path};
            else result.outputDirectory = std::filesystem::path{path};
            continue;
        }
        std::uint64_t number{};
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
        if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
            return makeError(ErrorCode::InvalidArgument, "Expected an unsigned decimal integer option value.");
        if (key == "--max-frame-bytes") result.reader.maxFrameBytes = number;
        else if (key == "--stream" && number <= static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
            result.reader.videoStreamIndex = static_cast<std::int32_t>(number);
        else if (key == "--threads" && number <= 64) result.reader.decoderThreads = static_cast<std::int32_t>(number);
        else if (key == "--warmup" && number <= 10) result.warmupRuns = static_cast<std::uint32_t>(number);
        else if (key == "--repeats" && number <= 100) result.measuredRuns = static_cast<std::uint32_t>(number);
        else if (key == "--sample-ms" && number <= 60000) result.sampleIntervalMs = static_cast<std::uint32_t>(number);
        else return makeError(ErrorCode::InvalidArgument, "Unknown option or out-of-range value.");
    }
    const auto checked = validate(result); if (const auto* error = errorIf(checked)) return *error;
    return result;
}

Status runProbeDecodeBenchmark(const ProbeDecodeOptions& options, std::stop_token stop) {
    const auto valid = validate(options); if (const auto* error = errorIf(valid)) return *error;
    std::error_code fileError;
    if (!std::filesystem::create_directory(options.outputDirectory, fileError))
        return makeError(ErrorCode::IoError, "Cannot create a new output directory; existing paths are never overwritten.");
    // Once the directory exists, retain it and any raw records even on failure.
    const auto batchStart = Clock::now(); const auto startedUtc = utcNow();
    const auto environment = diagnostics::processEnvironment();
    auto sourceId = SourceId::parse("benchmark-input");
    const media::SourceSpec source{options.input, std::get<SourceId>(std::move(sourceId)), TimelineRevision{1}};
    std::optional<Error> batchError{};
    std::optional<media::MediaInfo> baseline{};
    std::optional<std::string> inputHash{}, finalHash{};
    std::uint32_t executedWarmup{}, executedMeasured{}, failedRuns{}, successfulMeasured{};
    std::vector<Value> runFiles; std::vector<double> walls, decodes, cpus;
    double preflightSeconds{}, postflightSeconds{};
    bool sourceUnchanged = false;
    try {
        const auto preflightStart = Clock::now();
        auto probed = media::probeMedia(source, options.reader, stop);
        if (const auto* error = errorIf(probed)) batchError = *error;
        else baseline = std::get<media::MediaInfo>(std::move(probed));
        if (!batchError) {
            auto hashed = media::sha256SourceSnapshot(*baseline, stop);
            if (const auto* error = errorIf(hashed)) batchError = *error;
            else inputHash = std::get<std::string>(std::move(hashed));
        }
        if (!batchError) {
            auto checked = media::probeMedia(source, options.reader, stop);
            if (const auto* error = errorIf(checked)) batchError = *error;
            else if (!sameSource(*baseline, std::get<media::MediaInfo>(checked)))
                batchError = makeError(ErrorCode::Conflict, "Input snapshot changed while hashing.");
        }
        preflightSeconds = seconds(preflightStart, Clock::now());
        if (!batchError) {
            for (std::uint32_t index = 0; index < options.warmupRuns + options.measuredRuns; ++index) {
                if (index < options.warmupRuns) ++executedWarmup; else ++executedMeasured;
                RunResult run;
                try {
                    run = runOnce(options, source, *baseline, *inputHash, environment, index, stop);
                } catch (const std::bad_alloc&) {
                    run = interruptedRunRecord(index, options, makeError(ErrorCode::ResourceExhausted,
                        "Run allocation failed; partial evidence retained."));
                } catch (const std::exception& error) {
                    run = interruptedRunRecord(index, options, makeError(ErrorCode::InternalError,
                        std::string{"Run exception; partial evidence retained: "} + error.what()));
                }
                std::ostringstream name; name << "run-" << std::setfill('0') << std::setw(4) << index << ".json";
                auto written = writeJson(options.outputDirectory / name.str(), run.report);
                runFiles.push_back(json::string(name.str()));
                if (const auto* error = errorIf(written)) run.error = *error;
                if (run.error) { ++failedRuns; if (!batchError) batchError = *run.error; }
                else if (index >= options.warmupRuns) {
                    ++successfulMeasured; walls.push_back(run.wallSeconds); decodes.push_back(run.decodeSeconds);
                    if (run.cpuSeconds) cpus.push_back(*run.cpuSeconds);
                }
                if (stop.stop_requested() || (run.error && (run.error->code == ErrorCode::Conflict
                    || run.error->code == ErrorCode::Cancelled || run.error->code == ErrorCode::IoError
                    || run.error->code == ErrorCode::InternalError))) break;
            }
        }
        const auto postflightStart = Clock::now();
        if (baseline && inputHash) {
            // Cancellation is respected; unverified postflight is explicit.
            auto hashed = media::sha256SourceSnapshot(*baseline, stop);
            if (const auto* error = errorIf(hashed)) { if (!batchError) batchError = *error; }
            else {
                finalHash = std::get<std::string>(std::move(hashed));
                auto checked = media::probeMedia(source, options.reader, stop);
                if (const auto* error = errorIf(checked)) { if (!batchError) batchError = *error; }
                else sourceUnchanged = *inputHash == *finalHash && sameSource(*baseline, std::get<media::MediaInfo>(checked));
                if (!sourceUnchanged && !batchError) batchError = makeError(ErrorCode::Conflict, "Postflight input hash or snapshot differs.");
            }
        }
        postflightSeconds = seconds(postflightStart, Clock::now());
    } catch (const std::bad_alloc&) {
        batchError = makeError(ErrorCode::ResourceExhausted, "Benchmark allocation failed; partial evidence retained.");
    } catch (const std::exception& error) {
        batchError = makeError(ErrorCode::InternalError, std::string{"Benchmark exception; partial evidence retained: "} + error.what());
    }
    const auto completed = executedWarmup == options.warmupRuns && executedMeasured == options.measuredRuns;
    if (!batchError && (!completed || !sourceUnchanged))
        batchError = makeError(ErrorCode::InternalError, "Benchmark did not complete all requested runs and source verification.");
    const auto status = !batchError ? "success" : batchError->code == ErrorCode::Cancelled ? "cancelled" : "failed";
    const auto batch = json::object({{"schemaVersion", json::integer(std::uint32_t{1})},
        {"command", json::string("probe-decode")}, {"startedUtc", json::string(startedUtc)},
        {"completedUtc", json::string(utcNow())}, {"build", buildJson()},
        {"environment", environmentJson(environment)}, {"configuration", configJson(options)},
        {"workload", workloadJson(options.input, baseline)},
        {"requested", json::object({{"warmupRuns", json::integer(options.warmupRuns)},
            {"measuredRuns", json::integer(options.measuredRuns)}})},
        {"executed", json::object({{"warmupRuns", json::integer(executedWarmup)},
            {"measuredRuns", json::integer(executedMeasured)}, {"failedRuns", json::integer(failedRuns)},
            {"notAttemptedRuns", json::integer(options.warmupRuns + options.measuredRuns - executedWarmup - executedMeasured)}})},
        {"preflight", json::object({{"sha256", inputHash ? json::string(*inputHash) : json::null()},
            {"fileSizeBytes", baseline ? json::exact(baseline->fileSize) : json::null()},
            {"sourceSnapshot", sourceSnapshotJson(baseline)},
            {"seconds", json::real(preflightSeconds)},
            {"scope", json::string("probe, SHA-256 and snapshot probe; excluded from individual runs")}})},
        {"postflight", json::object({{"sha256", finalHash ? json::string(*finalHash) : json::null()},
            {"sourceUnchanged", json::boolean(sourceUnchanged)}, {"seconds", json::real(postflightSeconds)}})},
        {"runFiles", json::array(runFiles)},
        {"summary", json::object({{"successfulMeasuredRuns", json::integer(successfulMeasured)},
            {"sourceVerificationPassed", json::boolean(sourceUnchanged)},
            {"eligibleForComparison", json::boolean(!batchError && sourceUnchanged && completed)},
            {"wallSeconds", statistics(walls)}, {"decodeAndConvertSeconds", statistics(decodes)},
            {"cpuSeconds", statistics(cpus)},
            {"population", json::string("successful measured runs only; warmup/failures retained separately")},
            {"p95Method", json::string("nearest rank ceil(0.95*n)")}})},
        {"batchElapsedSeconds", json::real(seconds(batchStart, Clock::now()))},
        {"measurementNotes", json::array(measurementNotes())}, {"missingMetrics", missingMeasurements()},
        {"outcome", json::object({{"status", json::string(status)}, {"allRunsCompleted", json::boolean(completed)},
            {"error", errorJson(batchError)}})}
    });
    const auto written = writeJson(options.outputDirectory / "batch.json", batch);
    if (const auto* error = errorIf(written)) return *error;
    if (batchError) return *batchError;
    return success();
}

} // namespace acgv::benchmark
