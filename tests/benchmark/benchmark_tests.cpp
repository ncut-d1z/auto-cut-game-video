#include "acgv/benchmark/probe_decode.hpp"
#include "fixture.hpp"
#include "test_support.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stop_token>
#include <string_view>

namespace {

using namespace acgv;
using namespace acgv::testmedia;
namespace bench = acgv::benchmark;

std::string utf8Path(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream input{path, std::ios::binary};
    check(input.is_open(), "The benchmark did not retain an expected report: " + utf8Path(path));
    const std::string result{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    check(!input.bad(), "Could not finish reading a retained benchmark report.");
    return result;
}

// Test-only structural access to declared fields, not a replacement JSON
// parser. Independent validation parses complete artifacts separately.
std::string compact(std::string_view input) {
    std::string result;
    bool quoted = false;
    bool escaped = false;
    for (const char character : input) {
        if (quoted) {
            result.push_back(character);
            if (escaped) escaped = false;
            else if (character == '\\') escaped = true;
            else if (character == '"') quoted = false;
        } else if (character == '"') {
            quoted = true;
            result.push_back(character);
        } else if (character != ' ' && character != '\t' && character != '\r' && character != '\n') {
            result.push_back(character);
        }
    }
    check(!quoted && !escaped, "A retained report has an incomplete JSON string.");
    return result;
}

std::string token(std::string_view json, std::string_view key) {
    const auto marker = std::string{"\""} + std::string{key} + "\":";
    const auto position = json.find(marker);
    check(position != std::string_view::npos, "A retained report is missing field " + std::string{key});
    const auto start = position + marker.size();
    bool quoted = false;
    bool escaped = false;
    std::size_t depth = 0;
    for (std::size_t i = start; i < json.size(); ++i) {
        const char character = json[i];
        if (quoted) {
            if (escaped) escaped = false;
            else if (character == '\\') escaped = true;
            else if (character == '"') {
                quoted = false;
                if (depth == 0) return std::string{json.substr(start, i + 1U - start)};
            }
            continue;
        }
        if (character == '"') quoted = true;
        else if (character == '{' || character == '[') ++depth;
        else if (character == '}' || character == ']') {
            if (depth == 0) return std::string{json.substr(start, i - start)};
            if (--depth == 0) return std::string{json.substr(start, i + 1U - start)};
        } else if (character == ',' && depth == 0) return std::string{json.substr(start, i - start)};
    }
    throw std::runtime_error{"Cannot locate the end of retained field " + std::string{key}};
}

std::string stringField(std::string_view json, std::string_view key) {
    auto value = token(json, key);
    check(value.size() >= 2 && value.front() == '"' && value.back() == '"',
        "Expected a JSON string for " + std::string{key});
    return value.substr(1, value.size() - 2);
}

std::uint64_t unsignedField(std::string_view json, std::string_view key) {
    auto value = token(json, key);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    std::uint64_t result{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    check(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(),
        "An integer report field was rounded, malformed or out of range: " + std::string{key});
    return result;
}

std::optional<std::uint64_t> optionalExact(std::string_view json, std::string_view key) {
    if (token(json, key) == "null") return {};
    (void)stringField(json, key);
    return unsignedField(json, key);
}

void expectMissingMetric(std::string_view json, std::string_view metric) {
    const auto entries = token(json, "missingMetrics");
    const auto marker = std::string{"\"metric\":\""} + std::string{metric} + "\"";
    const auto found = entries.find(marker);
    check(found != std::string::npos, "An unavailable metric has no declared missing reason: " + std::string{metric});
    const auto entry = std::string_view{entries}.substr(found);
    check(token(entry, "value") == "null" && !stringField(entry, "reason").empty(),
        "An unavailable metric was converted to zero or has an empty missing reason.");
}

double realField(std::string_view json, std::string_view key) {
    const auto value = token(json, key);
    double result{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    check(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() && std::isfinite(result) && result >= 0,
        "A measured scalar is not a finite nonnegative number: " + std::string{key});
    return result;
}

void sameReal(double actual, double expected, const char* message) {
    check(std::abs(actual - expected) <= 1e-12 * std::max(1.0, std::abs(expected)), message);
}

std::string quoteValidUtf8(std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result{"\""};
    for (const char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        if (character == '"' || character == '\\') {
            result.push_back('\\'); result.push_back(character);
        } else if (byte < 0x20U) {
            result += "\\u00";
            result.push_back(digits[byte >> 4U]); result.push_back(digits[byte & 15U]);
        } else result.push_back(character);
    }
    result.push_back('"');
    return result;
}

std::string referenceSha(const std::vector<std::uint8_t>& bytes) {
    const auto release = [](AVSHA* value) { av_free(value); };
    std::unique_ptr<AVSHA, decltype(release)> state{av_sha_alloc(), release};
    check(state != nullptr && av_sha_init(state.get(), 256) == 0, "Cannot initialize the independent source hash check.");
    check(bytes.size() <= std::numeric_limits<unsigned int>::max(), "Small test fixture exceeded hash inspector scope.");
    av_sha_update(state.get(), bytes.data(), static_cast<unsigned int>(bytes.size()));
    std::array<std::uint8_t, 32> digest{};
    av_sha_final(state.get(), digest.data());
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) { result.push_back(digits[byte >> 4U]); result.push_back(digits[byte & 15U]); }
    return result;
}

std::string runStem(std::uint32_t index) {
    const auto digits = std::to_string(index);
    return "run-" + std::string(4U - digits.size(), '0') + digits;
}

void expectFailed(const Status& result, const char* message) {
    check(errorIf(result) != nullptr, message);
}

std::vector<std::string> arguments(const std::filesystem::path& input, const std::filesystem::path& output) {
    return {"probe-decode", "--input", utf8Path(input), "--output-dir", utf8Path(output)};
}

void acceptedCliArguments() {
    TestDirectory directory;
    const auto input = directory.path() / u8"\u8f93\u5165 \u5f55\u50cf.mkv";
    const auto output = directory.path() / u8"\u6d4b\u91cf \u7ed3\u679c";
    const auto defaults = take(bench::parseProbeDecodeArguments(arguments(input, output)), "parse default benchmark arguments");
    check(defaults.input == input && defaults.outputDirectory == output && defaults.warmupRuns == 1
        && defaults.measuredRuns == 5 && defaults.sampleIntervalMs == 200 && defaults.reader.decoderThreads == 1,
        "CLI defaults or Unicode paths differ from the measurement protocol.");
    auto explicitArguments = arguments(input, output);
    const std::vector<std::string> settings{"--warmup", "0", "--repeats", "100", "--sample-ms", "60000",
        "--threads", "64", "--stream", "2147483647", "--max-frame-bytes", "9223372036854775807"};
    explicitArguments.insert(explicitArguments.end(), settings.begin(), settings.end());
    const auto maximum = take(bench::parseProbeDecodeArguments(explicitArguments), "parse exact upper limits");
    check(maximum.warmupRuns == 0 && maximum.measuredRuns == 100 && maximum.sampleIntervalMs == 60000
        && maximum.reader.decoderThreads == 64 && maximum.reader.videoStreamIndex == std::numeric_limits<std::int32_t>::max()
        && maximum.reader.maxFrameBytes == static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()),
        "CLI narrowed or rounded an explicitly permitted integer boundary.");
    auto minimumArguments = arguments(input, output);
    minimumArguments.insert(minimumArguments.end(), {"--warmup", "10", "--repeats", "1", "--sample-ms", "1",
        "--threads", "1", "--stream", "0", "--max-frame-bytes", "1"});
    const auto minimum = take(bench::parseProbeDecodeArguments(minimumArguments), "parse minimum positive limits");
    check(minimum.warmupRuns == 10 && minimum.measuredRuns == 1 && minimum.sampleIntervalMs == 1
        && minimum.reader.videoStreamIndex == 0 && minimum.reader.maxFrameBytes == 1,
        "CLI changed a valid endpoint of an option range.");
    check(bench::probeDecodeUsage().find("probe-decode") != std::string::npos,
        "The benchmark does not expose its real command syntax.");
    check(!std::filesystem::exists(output), "Argument parsing created an output directory or started work.");
}

void rejectedCliArguments() {
    TestDirectory directory;
    const auto base = arguments(directory.path() / "input.mkv", directory.path() / "output");
    const std::array<std::pair<const char*, const char*>, 19> invalid{{
        {"--warmup", "11"}, {"--warmup", "-1"}, {"--repeats", "0"}, {"--repeats", "101"},
        {"--sample-ms", "0"}, {"--sample-ms", "60001"}, {"--threads", "0"}, {"--threads", "65"},
        {"--stream", "-1"}, {"--stream", "2147483648"}, {"--max-frame-bytes", "0"},
        {"--max-frame-bytes", "18446744073709551616"}, {"--repeats", "1.5"}, {"--repeats", "1x"},
        {"--repeats", ""}, {"--repeats", "999999999999999999999999999999"}, {"--unknown", "1"},
        {"--max-frame-bytes", "18446744073709551615"}, {"--max-frame-bytes", "9223372036854775808"}
    }};
    for (const auto& [name, value] : invalid) {
        auto valueArguments = base;
        valueArguments.emplace_back(name); valueArguments.emplace_back(value);
        expectError(bench::parseProbeDecodeArguments(valueArguments), ErrorCode::InvalidArgument, "reject invalid numeric or unknown CLI option");
    }
    for (const auto& values : std::vector<std::vector<std::string>>{
            {}, {"probe-decode"}, {"wrong-command", "--input", "x", "--output-dir", "y"},
            {"probe-decode", "--input", "x"}, {"probe-decode", "--output-dir", "y"}}) {
        expectError(bench::parseProbeDecodeArguments(values), ErrorCode::InvalidArgument, "reject incomplete benchmark command");
    }
    auto missingValue = base;
    missingValue.emplace_back("--repeats");
    expectError(bench::parseProbeDecodeArguments(missingValue), ErrorCode::InvalidArgument, "reject missing option value");
    auto duplicate = base;
    duplicate.insert(duplicate.end(), {"--warmup", "1", "--warmup", "2"});
    expectError(bench::parseProbeDecodeArguments(duplicate), ErrorCode::InvalidArgument, "reject duplicated numeric option");
    duplicate = base;
    duplicate.insert(duplicate.end(), {"--input", "different.mkv"});
    expectError(bench::parseProbeDecodeArguments(duplicate), ErrorCode::InvalidArgument, "reject duplicated source option");
    check(!std::filesystem::exists(directory.path() / "output"), "Rejected argument parsing wrote output artifacts.");
}

void inspectSamples(const std::filesystem::path& output, std::string_view run, std::uint32_t runIndex) {
    const auto resources = token(run, "resources");
    const auto sampleCount = unsignedField(resources, "sampleCount");
    const auto periodicCount = unsignedField(resources, "periodicSampleCount");
    const auto stem = runStem(runIndex);
    check(sampleCount >= 2 && stringField(resources, "rawFile") == stem + ".resources.jsonl",
        "A successful run has no explicit boundary samples or lost the raw-series reference.");
    std::istringstream input{readText(output / (stem + ".resources.jsonl"))};
    std::vector<std::string> lines;
    for (std::string line; std::getline(input, line);) {
        if (!line.empty()) lines.push_back(compact(line));
    }
    check(lines.size() == sampleCount, "The resource summary and retained JSONL sample count disagree.");
    std::uint64_t foundPeriodic = 0;
    std::optional<std::uint64_t> previousMidpoint;
    std::optional<std::uint64_t> sampledWorkingSetPeak;
    std::optional<std::uint64_t> lifetimeWorkingSetPeak;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const auto begin = optionalExact(line, "collectionBeginOffsetNs");
        const auto end = optionalExact(line, "collectionEndOffsetNs");
        const auto midpoint = optionalExact(line, "midpointOffsetNs");
        check(begin && end && midpoint && *begin <= *midpoint && *midpoint <= *end,
            "A resource sample discarded its exact collection window or has an invalid midpoint.");
        check(!previousMidpoint || *midpoint >= *previousMidpoint, "Resource timestamps are not monotonic within the run.");
        previousMidpoint = midpoint;
        check(unsignedField(line, "index") == i, "Resource sample sequence contains a gap or duplicate.");
        check(stringField(line, "runId") == stringField(token(run, "run"), "id"),
            "A raw resource sample is attributed to another run.");
        const auto kind = stringField(line, "kind");
        if (i == 0) check(kind == "begin", "The first resource sample is not an explicit run boundary.");
        else if (i + 1U == lines.size()) check(kind == "end", "The last resource sample is not an explicit run boundary.");
        else { check(kind == "periodic", "An interior resource sample has an unrecognized scope."); ++foundPeriodic; }
        const auto metrics = token(line, "metrics");
        if (const auto working = optionalExact(metrics, "workingSetBytes")) {
            sampledWorkingSetPeak = sampledWorkingSetPeak ? std::max(*sampledWorkingSetPeak, *working) : *working;
        }
        if (const auto lifetime = optionalExact(metrics, "peakWorkingSetBytes")) {
            lifetimeWorkingSetPeak = lifetimeWorkingSetPeak ? std::max(*lifetimeWorkingSetPeak, *lifetime) : *lifetime;
        }
#ifdef __linux__
        check(token(metrics, "privateBytes") == "null" && token(metrics, "missing").find("\"metric\":\"privateBytes\"") != std::string::npos,
            "Linux RSS or virtual size was substituted for unmeasured private committed bytes.");
#endif
    }
    check(foundPeriodic == periodicCount, "Periodic sampling coverage was confused with boundary-only sampling.");
    check(optionalExact(resources, "sampledWorkingSetPeakBytes") == sampledWorkingSetPeak
        && optionalExact(resources, "osProcessLifetimePeakWorkingSetBytes") == lifetimeWorkingSetPeak,
        "Sampled memory peaks and process-lifetime high-water marks were mixed or do not match raw observations.");
    check(token(resources, "noPeriodicSamples") == (periodicCount == 0 ? "true" : "false"),
        "A boundary-only run lost its explicit lack of periodic coverage.");
#ifdef __linux__
    check(token(resources, "sampledPrivateBytesPeak") == "null", "Unmeasured private committed memory became a zero peak.");
#endif
    const auto firstMetrics = token(lines.front(), "metrics");
    const auto lastMetrics = token(lines.back(), "metrics");
    const auto cpu = token(run, "cpu");
    std::optional<std::uint64_t> userDelta;
    std::optional<std::uint64_t> kernelDelta;
    for (const auto& [rawName, runName] : std::array<std::pair<const char*, const char*>, 2>{{
            {"userCpuNanoseconds", "userNanoseconds"}, {"kernelCpuNanoseconds", "kernelNanoseconds"}}}) {
        const auto first = optionalExact(firstMetrics, rawName);
        const auto last = optionalExact(lastMetrics, rawName);
        const auto reported = optionalExact(cpu, runName);
        if (first && last && *last >= *first) {
            check(reported && *reported == *last - *first, "Run CPU time uses a different window from the retained boundary samples.");
            if (std::string_view{rawName} == "userCpuNanoseconds") userDelta = reported;
            else kernelDelta = reported;
        } else check(!reported, "Missing or invalid cumulative CPU counters were replaced with a measured value.");
    }
    if (userDelta && kernelDelta) {
        const auto total = optionalExact(cpu, "totalNanoseconds");
        check(total && *total == *userDelta + *kernelDelta, "Process CPU total differs from its user-plus-kernel operands.");
        const auto wall = realField(token(run, "timing"), "wallSeconds");
        if (wall > 0) {
            const auto equivalent = static_cast<double>(*total) / (wall * 1.0e9) * 100.0;
            sameReal(realField(cpu, "coreEquivalentPercent"), equivalent, "CPU percentage uses a different wall/counter basis.");
            if (token(cpu, "logicalProcessors") != "null") {
                const auto processors = unsignedField(cpu, "logicalProcessors");
                check(processors > 0, "Normalized CPU percentage has no positive declared processor denominator.");
                sameReal(realField(cpu, "normalizedPercent"), equivalent / static_cast<double>(processors),
                    "Normalized CPU percentage does not use the reported processor basis.");
            }
        }
    }
}

void completeWarmupAndRepeatedRuns() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / u8"\u89c6\u9891 \u91c7\u6837.mkv");
    const auto before = fileBytes(fixture.path);
    const auto expectedHash = referenceSha(before);
    const auto output = directory.path() / u8"\u6027\u80fd \u7ed3\u679c";
    auto options = take(bench::parseProbeDecodeArguments(arguments(fixture.path, output)), "parse real repeated workload");
    options.reader.maxFrameBytes = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    take(bench::runProbeDecodeBenchmark(options), "run actual warmup plus five measured decodes");
    const auto batch = compact(readText(output / "batch.json"));
    check(token(batch, "schemaVersion") == "1" && stringField(token(batch, "outcome"), "status") == "success",
        "A complete benchmark did not retain a versioned successful batch outcome.");
    const auto requested = token(batch, "requested");
    const auto executed = token(batch, "executed");
    check(unsignedField(requested, "warmupRuns") == 1 && unsignedField(requested, "measuredRuns") == 5
        && unsignedField(executed, "warmupRuns") == 1 && unsignedField(executed, "measuredRuns") == 5
        && unsignedField(executed, "failedRuns") == 0,
        "Warmup/measured/failed accounting changed the declared repetition protocol.");
    check(stringField(token(batch, "preflight"), "sha256") == expectedHash
        && stringField(token(batch, "postflight"), "sha256") == expectedHash
        && token(token(batch, "postflight"), "sourceUnchanged") == "true",
        "The retained input identity is not the actual unchanged source content hash.");
    check(token(token(batch, "environment"), "gpu") == "null", "Unmeasured GPU counters were reported as zero utilization.");
    expectMissingMetric(batch, "gpu");
    expectMissingMetric(batch, "ioBytes");
    std::vector<double> measuredWalls;
    for (std::uint32_t i = 0; i < 6; ++i) {
        const auto run = compact(readText(output / (runStem(i) + ".json")));
        const auto identity = token(run, "run");
        check(unsignedField(identity, "index") == i && stringField(identity, "phase") == (i == 0 ? "warmup" : "measured"),
            "A retained individual run has the wrong repetition identity or warmup phase.");
        check(stringField(run, "inputSha256") == expectedHash, "An individual run is not bound to the batch's real input.");
        check(token(token(run, "workload"), "inputPath") == quoteValidUtf8(utf8Path(fixture.path)),
            "Valid Unicode input paths were narrowed or corrupted in result serialization.");
        const auto counts = token(run, "counts");
        check(token(token(run, "workload"), "verifiedDurationSeconds") == "null"
            && token(token(run, "throughput"), "mediaRealtimeFactor") == "null",
            "A decoder EOF or nominal FPS was promoted into independently verified duration/realtime throughput.");
        expectMissingMetric(run, "verifiedDurationSeconds");
        expectMissingMetric(run, "mediaRealtimeFactor");
        expectMissingMetric(run, "ioBytes");
        check(stringField(counts, "decodedFrames") == "6" && stringField(counts, "bgrPixelBytes") == "57330",
            "Benchmark work counts are not the six actual BGR pictures or were serialized through floating point.");
        check(stringField(token(counts, "firstRawPts"), "ticks") == "2000"
            && stringField(token(counts, "lastRawPts"), "ticks") == "2200",
            "Benchmark PTS endpoints were fabricated from FPS or lost exact integer representation.");
        const auto firstBase = token(token(counts, "firstRawPts"), "timeBase");
        check(unsignedField(firstBase, "num") == 1 && unsignedField(firstBase, "den") == 1000,
            "Raw PTS lost its actual rational time base.");
        const auto outcome = token(run, "outcome");
        check(stringField(outcome, "status") == "success" && token(outcome, "eofVerified") == "true"
            && token(outcome, "error") == "null", "A successful run did not require actual reader EOF.");
        const auto timing = token(run, "timing");
        const auto wall = realField(timing, "wallSeconds");
        const auto envelope = realField(timing, "instrumentedEnvelopeSeconds");
        const auto workload = realField(timing, "workloadWallSeconds");
        const auto phaseTotal = realField(timing, "probeSeconds") + realField(timing, "openSeconds")
            + realField(timing, "decodeAndConvertSeconds") + realField(timing, "cleanupSeconds");
        check(wall <= envelope + 1e-6 && workload <= envelope + 1e-6 && phaseTotal <= envelope + 1e-6,
            "Reported measurement stages lie outside their instrumented run envelope.");
        if (i != 0) measuredWalls.push_back(wall);
        inspectSamples(output, run, i);
    }
    check(!std::filesystem::exists(output / "run-0006.json"), "The benchmark silently ran extra repetitions.");
    std::sort(measuredWalls.begin(), measuredWalls.end());
    const auto summary = token(batch, "summary");
    const auto walls = token(summary, "wallSeconds");
    check(unsignedField(summary, "successfulMeasuredRuns") == 5 && unsignedField(walls, "count") == 5,
        "Warmup was admitted into the measured aggregate or a successful repetition disappeared.");
    sameReal(realField(walls, "min"), measuredWalls.front(), "Aggregate minimum does not match retained measured runs.");
    sameReal(realField(walls, "median"), measuredWalls[2], "Aggregate median does not match five retained measured runs.");
    sameReal(realField(walls, "max"), measuredWalls.back(), "Aggregate maximum does not match retained measured runs.");
    sameReal(realField(walls, "p95"), measuredWalls.back(), "Five-sample nearest-rank P95 does not match the retained maximum.");
    check(fileBytes(fixture.path) == before, "Benchmark hashing or repeated decoding modified its input recording.");
}

void failedRunsRemainReviewable() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "frame budget.mkv");
    const auto before = fileBytes(fixture.path);
    bench::ProbeDecodeOptions options;
    options.input = fixture.path;
    options.outputDirectory = directory.path() / "failed decode";
    options.warmupRuns = 0;
    options.measuredRuns = 1;
    options.reader.maxFrameBytes = 1;
    expectError(bench::runProbeDecodeBenchmark(options), ErrorCode::ResourceExhausted, "retain an actual BGR budget failure");
    const auto batch = compact(readText(options.outputDirectory / "batch.json"));
    const auto run = compact(readText(options.outputDirectory / "run-0000.json"));
    check(stringField(token(batch, "outcome"), "status") == "failed"
        && unsignedField(token(batch, "executed"), "failedRuns") == 1
        && unsignedField(token(batch, "summary"), "successfulMeasuredRuns") == 0,
        "The failed workload was omitted or included among successful measurements.");
    const auto outcome = token(run, "outcome");
    check(stringField(outcome, "status") == "failed" && token(outcome, "eofVerified") == "false"
        && token(outcome, "error") != "null", "A failed decoded-frame allocation was reported as successful EOF.");
    check(std::filesystem::is_regular_file(options.outputDirectory / "run-0000.resources.jsonl"),
        "Failure discarded the run's retained resource observations.");
    check(fileBytes(fixture.path) == before, "A failed benchmark changed the source recording.");
}

void preflightFailuresAndCancellation() {
    TestDirectory directory;
    bench::ProbeDecodeOptions options;
    options.input = directory.path() / "missing.mkv";
    options.outputDirectory = directory.path() / "missing input report";
    options.warmupRuns = 0;
    options.measuredRuns = 1;
    expectFailed(bench::runProbeDecodeBenchmark(options), "A nonexistent input was treated as a measured workload.");
    auto batch = compact(readText(options.outputDirectory / "batch.json"));
    check(stringField(token(batch, "outcome"), "status") == "failed"
        && !std::filesystem::exists(options.outputDirectory / "run-0000.json"),
        "Preflight failure lost its batch report or invented an executed run.");
    const auto corrupt = directory.path() / "invalid media.mkv";
    { std::ofstream output{corrupt, std::ios::binary}; output << "not a media file\n"; }
    const auto corruptBefore = fileBytes(corrupt);
    options.input = corrupt;
    options.outputDirectory = directory.path() / "corrupt input report";
    expectFailed(bench::runProbeDecodeBenchmark(options), "An invalid media file was benchmarked as successfully decoded.");
    batch = compact(readText(options.outputDirectory / "batch.json"));
    check(stringField(token(batch, "outcome"), "status") == "failed"
        && !std::filesystem::exists(options.outputDirectory / "run-0000.json"),
        "A malformed source's preflight failure became a normal run.");
    check(fileBytes(corrupt) == corruptBefore, "Preflight probing modified an invalid source.");
    const auto fixture = writeFixture(directory.path() / "cancel before hashing.mkv");
    const auto before = fileBytes(fixture.path);
    options.input = fixture.path;
    options.outputDirectory = directory.path() / "cancelled report";
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(bench::runProbeDecodeBenchmark(options, cancellation.get_token()), ErrorCode::Cancelled, "cancel before benchmark preflight");
    batch = compact(readText(options.outputDirectory / "batch.json"));
    check(stringField(token(batch, "outcome"), "status") == "cancelled"
        && !std::filesystem::exists(options.outputDirectory / "run-0000.json"),
        "Preflight cancellation was dropped or mislabeled as a successful zero-work measurement.");
    check(fileBytes(fixture.path) == before, "Cancellation changed input bytes.");
}

void outputsNeverOverwriteExistingPaths() {
    TestDirectory directory;
    const auto fixture = writeFixture(directory.path() / "readonly input.mkv");
    const auto sourceBefore = fileBytes(fixture.path);
    const auto existing = directory.path() / "existing results";
    check(std::filesystem::create_directory(existing), "Cannot prepare an existing result directory.");
    const auto sentinel = existing / "batch.json";
    { std::ofstream output{sentinel, std::ios::binary}; output << "preserve existing results\n"; }
    const auto sentinelBefore = fileBytes(sentinel);
    bench::ProbeDecodeOptions options;
    options.input = fixture.path;
    options.outputDirectory = existing;
    options.warmupRuns = 0;
    options.measuredRuns = 1;
    expectFailed(bench::runProbeDecodeBenchmark(options), "An existing output directory was accepted.");
    check(fileBytes(sentinel) == sentinelBefore && !std::filesystem::exists(existing / "run-0000.json"),
        "An existing result directory was changed before being rejected.");
    options.outputDirectory = sentinel;
    expectFailed(bench::runProbeDecodeBenchmark(options), "An existing output file was accepted as a directory.");
    check(fileBytes(sentinel) == sentinelBefore, "An existing result file was overwritten.");
    options.outputDirectory = fixture.path;
    expectFailed(bench::runProbeDecodeBenchmark(options), "The input recording was accepted as the output directory.");
    check(fileBytes(fixture.path) == sourceBefore, "Output path conflict changed the recording itself.");
#ifndef _WIN32
    const auto link = directory.path() / "linked results";
    std::filesystem::create_directory_symlink(existing, link);
    options.outputDirectory = link;
    expectFailed(bench::runProbeDecodeBenchmark(options), "An existing output symlink was followed for result writes.");
    check(std::filesystem::is_symlink(link) && fileBytes(sentinel) == sentinelBefore
        && !std::filesystem::exists(existing / "run-0000.json"), "Output symlink rejection changed its target.");
#endif
}

void serializedPathsAndExactConfiguration() {
    TestDirectory directory;
    auto inputName = std::filesystem::path{u8"\u539f\u59cb \u8def\u5f84.mkv"};
#ifndef _WIN32
    inputName = std::filesystem::path{u8"\u539f\u59cb \"\u8def\\\u5f84\n.mkv"};
#endif
    const auto fixture = writeFixture(directory.path() / inputName);
    bench::ProbeDecodeOptions options;
    options.input = fixture.path;
    options.outputDirectory = directory.path() / "escaped paths report";
    options.warmupRuns = 0;
    options.measuredRuns = 1;
    options.reader.maxFrameBytes = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    take(bench::runProbeDecodeBenchmark(options), "run real source with escaped Unicode path");
    const auto run = compact(readText(options.outputDirectory / "run-0000.json"));
    check(token(token(run, "workload"), "inputPath") == quoteValidUtf8(utf8Path(fixture.path)),
        "Result serialization changed a quote, backslash, control character or valid Unicode source path.");
    check(run.find("\"maxFrameBytes\":\"9223372036854775807\"") != std::string::npos,
        "The requested 64-bit frame budget was omitted or serialized inexactly.");
#ifndef _WIN32
    const auto invalidUtf8Path = directory.path() / std::filesystem::path{std::string{"raw-"} + static_cast<char>(0xff) + ".mkv"};
    std::filesystem::copy_file(fixture.path, invalidUtf8Path);
    options.input = invalidUtf8Path;
    options.outputDirectory = directory.path() / "invalid UTF8 diagnostic report";
    take(bench::runProbeDecodeBenchmark(options), "preserve native POSIX path bytes while reporting safe JSON");
    const auto safe = readText(options.outputDirectory / "run-0000.json");
    check(safe.find(static_cast<char>(0xff)) == std::string::npos && safe.find("\\ufffd") != std::string::npos,
        "A native non-UTF8 filename made the retained JSON invalid or lost its replacement diagnostic.");
    check(stringField(compact(safe), "inputSha256") == referenceSha(fileBytes(fixture.path)),
        "A lossy diagnostic path changed actual source content identity.");
#endif
}

} // namespace

int main() {
    TestRun run;
    run.group("benchmark CLI defaults, Unicode paths and exact integer limits", acceptedCliArguments);
    run.group("invalid, duplicate, incomplete and overflowing CLI arguments", rejectedCliArguments);
    run.group("actual warmup plus five complete decodes with retained CPU/resource windows", completeWarmupAndRepeatedRuns);
    run.group("failed decode workloads remain excluded from successful aggregates", failedRunsRemainReviewable);
    run.group("preflight errors and cancellation retain explicit failed batches", preflightFailuresAndCancellation);
    run.group("existing result files, directories, input aliases and symlinks remain untouched", outputsNeverOverwriteExistingPaths);
    run.group("safe Unicode/escaped path JSON and full-width integer configuration", serializedPathsAndExactConfiguration);
    return run.finish();
}
