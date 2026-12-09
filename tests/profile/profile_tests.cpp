#include "acgv/core/result.hpp"
#include "acgv/profile/json_document.hpp"
#include "acgv/profile/profile.hpp"
#include "acgv/profile/template_asset.hpp"

#include "../media/test_support.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include <array>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace acgv;
using namespace acgv::profile;
using acgv::testmedia::TestDirectory;
using acgv::testmedia::check;
using acgv::testmedia::expectError;
using acgv::testmedia::fileBytes;
using acgv::testmedia::take;

class TestRun {
public:
    template<class Callable>
    void group(const char* name, Callable&& test) {
        try {
            std::forward<Callable>(test)();
            ++passed_;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& error) {
            ++failed_;
            std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
        }
    }

    int finish() const {
        std::cout << "Profile test groups: " << passed_ << " passed, " << failed_
                  << " failed; " << acgv::testmedia::checks << " checks.\n";
        return failed_ == 0 ? 0 : 1;
    }

private:
    std::size_t passed_{0};
    std::size_t failed_{0};
};

struct ShaDeleter {
    void operator()(AVSHA* pointer) const noexcept { av_free(pointer); }
};

std::string encodedSha256(std::span<const std::uint8_t> bytes) {
    const std::unique_ptr<AVSHA, ShaDeleter> context{av_sha_alloc()};
    check(context != nullptr, "Allocate fixture SHA-256 context.");
    check(av_sha_init(context.get(), 256) == 0, "Initialize fixture SHA-256.");
    av_sha_update(context.get(), bytes.data(), bytes.size());
    std::array<std::uint8_t, 32> digest{};
    av_sha_final(context.get(), digest.data());
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2U);
    for (const auto value : digest) {
        result.push_back(digits[value >> 4U]);
        result.push_back(digits[value & 15U]);
    }
    return result;
}

void writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    check(output.is_open(), "Open fixture PNG output.");
    output.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(!output.fail(), "Write fixture PNG completely.");
}

void verifyEncodedFixture(const std::vector<std::uint8_t>& bytes,
    std::int32_t width, std::int32_t height) {
    check(bytes.size() >= 24, "PNG fixture has a complete IHDR dimension prefix.");
    const auto dimension = [&](std::size_t offset) {
        return (static_cast<std::uint32_t>(bytes[offset]) << 24U)
            | (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U)
            | (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U)
            | static_cast<std::uint32_t>(bytes[offset + 3U]);
    };
    check(dimension(16) == static_cast<std::uint32_t>(width) &&
        dimension(20) == static_cast<std::uint32_t>(height),
        "Independent PNG IHDR dimensions match the fixture declaration.");
    const auto decoded = cv::imdecode(bytes, cv::IMREAD_UNCHANGED);
    check(decoded.cols == width && decoded.rows == height && decoded.type() == CV_8UC3,
        "Independent fixture decode confirms the intended RGB raster dimensions and type.");
}

struct AssetFixture {
    TestDirectory directory;
    std::string relativePath{"assets/template.png"};
    std::vector<std::uint8_t> encoded;
    std::vector<std::uint8_t> expectedBgr;
    std::string hash;
    std::int32_t width{4};
    std::int32_t height{3};

    AssetFixture() {
        cv::Mat pixels(height, width, CV_8UC3);
        check(pixels.rows == height && pixels.cols == width && pixels.type() == CV_8UC3,
            "Construct the intended fixture raster before writing any pixels.");
        for (std::int32_t y = 0; y < height; ++y) {
            for (std::int32_t x = 0; x < width; ++x) {
                auto& value = pixels.at<cv::Vec3b>(y, x);
                value[0] = static_cast<std::uint8_t>(17 + x * 41 + y * 7);
                value[1] = static_cast<std::uint8_t>(29 + x * 13 + y * 31);
                value[2] = static_cast<std::uint8_t>(211 - x * 19 - y * 23);
                expectedBgr.insert(expectedBgr.end(), {value[0], value[1], value[2]});
            }
        }
        check(cv::imencode(".png", pixels, encoded), "Encode real fixture PNG.");
        verifyEncodedFixture(encoded, width, height);
        hash = encodedSha256(encoded);
        check(std::filesystem::create_directory(directory.path() / "assets"),
            "Create fixture asset subdirectory.");
        writeBytes(path(), encoded);
    }

    [[nodiscard]] std::filesystem::path path() const {
        return directory.path() / relativePath;
    }
};

Json profileDocument(const AssetFixture& asset, const Json& referenceFrame) {
    const auto pattern = [&](const char* id, const char* eventType) {
        return Json{{"id", id}, {"name", std::string{id} + " 模板"},
            {"eventType", eventType}, {"enabled", true}, {"image", asset.relativePath},
            {"assetHash", asset.hash}, {"referenceFrame", referenceFrame},
            {"sourceRoiPx", Json::array({8, 10, asset.width, asset.height})},
            {"method", "TM_CCOEFF_NORMED"}, {"preprocess", "GRAYSCALE"},
            {"threshold", 0.8}, {"scaleMode", "FIXED"}};
    };
    return Json{{"schemaVersion", 1}, {"profileId", "profile-original"},
        {"revision", "revision-original"}, {"name", "合成游戏配置"},
        {"referenceSize", {{"width", 1920}, {"height", 1080}}},
        {"templates", Json::array({pattern("start-01", "START"), pattern("end-01", "END")})},
        {"analysis", {{"mode", "DENSE"}}},
        {"temporal", {{"minHits", 2}, {"minDurationMs", 0}, {"maxGapMs", 200},
            {"minMatchDurationMs", nullptr}, {"maxMatchDurationMs", nullptr}}},
        {"boundaries", {{"startAnchor", "FIRST_HIT"}, {"endAnchor", "LAST_HIT"},
            {"startOffsetMs", -15}, {"endOffsetMs", 20},
            {"preRollMs", 50}, {"postRollMs", 75}}}};
}

Json referenceDocument() {
    const Json key{{"sourceId", "synthetic-source"}, {"streamIndex", 3},
        {"timelineRevision", "18446744073709551615"},
        {"displayIndex", "9007199254740993"},
        {"originalPts", "-9007199254740993"},
        {"bestEffortPts", "-9007199254740992"},
        {"timeBase", {{"num", 1}, {"den", 1000}}}, {"timestampQuality", "ORIGINAL"}};
    return Json{{"sourceId", "synthetic-source"}, {"streamIndex", 3},
        {"timelineRevision", "18446744073709551615"},
        {"sourceIdentity", {{"kind", "POSIX_DEVICE_INODE"},
            {"volumeOrDevice", "18446744073709551615"},
            {"fileIndexOrInode", "9007199254740995"},
            {"fileSizeBytes", "18446744073709551615"},
            {"lastModified", {{"secondsSince1970", "-9223372036854775808"},
                {"nanoseconds", 999999999}}}}},
        {"frameKey", key}, {"displaySize", {{"width", 1920}, {"height", 1080}}},
        {"displayTransform", {{"status", "IDENTITY"},
            {"matrix", Json::array({65536, 0, 0, 0, 65536, 0, 0, 0, 1073741824})},
            {"matrixSource", "stream"}, {"rotationDegrees", 0.0}}},
        {"sampleAspectRatio", {{"num", 1}, {"den", 1}}}};
}

Json profileDocument(const AssetFixture& asset) {
    return profileDocument(asset, referenceDocument());
}

GameProfile parse(const Json& document, ProfileLimits limits = {}) {
    return take(parseGameProfile(document.dump(), limits), "Parse test profile");
}

Json serialized(const GameProfile& profile) {
    return take(parseJsonDocument(take(serializeGameProfile(profile), "Serialize profile")),
        "Read serialized profile");
}

template<class T>
Error rejected(const Result<T>& result, const std::string& operation) {
    const auto* error = errorIf(result);
    check(error != nullptr, operation + " unexpectedly succeeded.");
    check(error->code != ErrorCode::InternalError, operation + " became an internal error.");
    return *error;
}

void rejectDocument(const Json& document, const std::string& operation) {
    const auto result = parseGameProfile(document.dump());
    const auto& error = rejected(result, operation);
    check(error.code == ErrorCode::InvalidConfig || error.code == ErrorCode::Unsupported,
        operation + " must return a configuration/version diagnostic.");
    check(error.fieldPath.has_value(), operation + " must identify the offending field.");
}

void rejectField(const Json& base, const char* pointer, Json value) {
    auto invalid = base;
    invalid[Json::json_pointer{pointer}] = std::move(value);
    rejectDocument(invalid, std::string{"Reject "} + pointer);
}

Json anchorDocument() {
    return Json{{"xAnchor", "RIGHT"}, {"yAnchor", "BOTTOM"}, {"offsetX", -2.5},
        {"offsetY", 3.25}, {"width", 4.5}, {"height", 6.75},
        {"units", "PIXELS"}, {"region", "ACTIVE"}};
}

void normalRoundTripAndReadiness() {
    AssetFixture asset;
    const auto document = profileDocument(asset);
    const auto profile = parse(document);
    check(profile.profileId.value() == "profile-original", "Preserve the stable profile ID.");
    check(profile.revision.value() == "revision-original", "Preserve the opaque revision.");
    check(profile.name == "合成游戏配置", "Preserve Unicode display names.");
    check(profile.templates.size() == 2, "Parse both independent event templates.");
    check(profile.templates[0].templateId.value() == "start-01", "Map frozen JSON id field.");
    check(profile.templates[0].eventType == EventType::Start &&
        profile.templates[1].eventType == EventType::End, "Preserve each event category.");
    const auto readiness = inspectProfileReadiness(profile);
    check(readiness.enabledStarts == 1 && readiness.enabledEnds == 1 &&
        readiness.hasRequiredEvents(), "Count one enabled START and END.");
    const auto canonical = take(serializeGameProfile(profile), "Serialize normal profile");
    const auto reparsed = take(parseGameProfile(canonical), "Parse serialized profile");
    check(take(serializeGameProfile(reparsed), "Serialize again") == canonical,
        "Canonical serialize/parse must reach a stable round trip.");
    const auto output = serialized(profile);
    check(output["templates"][0].contains("id") &&
        !output["templates"][0].contains("templateId"), "Keep the frozen persisted id name.");

    auto emptyDocument = document;
    emptyDocument["templates"] = Json::array();
    const auto empty = parse(emptyDocument);
    check(!inspectProfileReadiness(empty).hasRequiredEvents(), "An empty draft is not ready.");
    rejected(freezeProfile(empty, asset.directory.path()), "Freeze an empty draft");
    auto disabledDocument = document;
    disabledDocument["templates"][1]["enabled"] = false;
    const auto disabled = parse(disabledDocument);
    check(inspectProfileReadiness(disabled).enabledEnds == 0,
        "A disabled END does not satisfy readiness.");
    rejected(freezeProfile(disabled, asset.directory.path()), "Freeze a START-only draft");
    disabledDocument["templates"][1]["threshold"] = 2.0;
    rejectDocument(disabledDocument, "A disabled template still requires valid fields");

    auto duplicate = document;
    duplicate["templates"][1]["id"] = "start-01";
    rejectDocument(duplicate, "Duplicate template IDs");
    auto twoPerKind = document;
    for (std::size_t index = 0; index < 2; ++index) {
        auto additional = document["templates"][index];
        additional["id"] = index == 0 ? "start-02" : "end-02";
        additional["threshold"] = index == 0 ? 0.6 : 0.7;
        additional["searchRoiNormalized"] = Json::array({0.1, 0.2, 0.5, 0.4});
        twoPerKind["templates"].push_back(std::move(additional));
    }
    const auto multiple = parse(twoPerKind);
    check(inspectProfileReadiness(multiple).enabledStarts == 2 &&
        inspectProfileReadiness(multiple).enabledEnds == 2,
        "Do not collapse same-category templates into one template.");
    check(multiple.templates[2].threshold == 0.6 && multiple.templates[3].threshold == 0.7 &&
        multiple.templates[0].threshold == 0.8, "Keep per-template thresholds independent.");
}

void optionalFieldsAndRoiContract() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    const auto profile = parse(base);
    const auto& pattern = profile.templates[0];
    check(!profile.activeRegionNormalized && !pattern.searchRoiNormalized &&
        !pattern.searchAnchor, "Omitted regions preserve the full-source definition.");
    check(pattern.scaleBasis == ScaleBasis::Source, "Omitted scale basis is SOURCE.");
    check(pattern.referenceActiveSize.width == 1920 && pattern.referenceActiveSize.height == 1080,
        "Reference active size defaults to that template's reference display size.");
    check(pattern.scales == std::vector<double>{1.0}, "FIXED defaults to [1.0].");
    check(!pattern.coarseThreshold, "Omitted coarse threshold retains inheritance.");
    check(profile.analysis.dense.mode == SpatialMode::Native &&
        profile.analysis.coarse.mode == SpatialMode::Native &&
        profile.analysis.refine.mode == SpatialMode::Native, "All omitted stages are NATIVE.");

    auto nulls = base;
    nulls["activeRegionNormalized"] = nullptr;
    nulls["templates"][0]["searchRoiNormalized"] = nullptr;
    nulls["templates"][0]["searchAnchor"] = nullptr;
    nulls["templates"][0]["coarseThreshold"] = nullptr;
    nulls["analysis"]["coarseHz"] = nullptr;
    nulls["analysis"]["refineMarginMs"] = nullptr;
    check(take(profileContentHash(parse(nulls)), "Hash explicit nulls") ==
        take(profileContentHash(profile), "Hash omitted optionals"),
        "Supported null/omitted optional values canonicalize identically.");

    auto activeOnly = base;
    activeOnly["activeRegionNormalized"] = Json::array({0.1, 0.2, 0.7, 0.6});
    const auto activeProfile = parse(activeOnly);
    check(activeProfile.activeRegionNormalized.has_value() &&
        !activeProfile.templates[0].searchRoiNormalized &&
        !activeProfile.templates[0].searchAnchor,
        "An active region must not fabricate or shrink a full-source search definition.");
    auto rectangle = activeOnly;
    rectangle["templates"][0]["searchRoiNormalized"] = Json::array({0.25, 0.25, 0.5, 0.5});
    rectangle["templates"][0]["searchAnchor"] = nullptr;
    check(parse(rectangle).templates[0].searchRoiNormalized.has_value(),
        "Explicit normalized ROI with null anchor is valid.");
    auto touchingEdges = base;
    touchingEdges["templates"][0]["searchRoiNormalized"] = Json::array({0.2, 0.3, 0.8, 0.7});
    touchingEdges["activeRegionNormalized"] = Json::array({0.2, 0.3, 0.8, 0.7});
    check(isSuccess(parseGameProfile(touchingEdges.dump())),
        "Normalized rectangles whose computed far edges equal 1 must not be rejected by subtraction rounding.");
    auto anchored = activeOnly;
    anchored["templates"][0]["searchAnchor"] = anchorDocument();
    anchored["templates"][0]["searchRoiNormalized"] = nullptr;
    const auto anchoredProfile = parse(anchored);
    check(anchoredProfile.templates[0].searchAnchor->offsetX == -2.5 &&
        anchoredProfile.templates[0].searchAnchor->width == 4.5,
        "PIXELS anchor values remain finite fractional source coordinates.");
    check(serialized(anchoredProfile)["templates"][0]["searchAnchor"].contains("region"),
        "Serialize the frozen searchAnchor.region field.");
    anchored["templates"][0]["searchAnchor"]["units"] = "NORMALIZED";
    anchored["templates"][0]["searchAnchor"]["width"] = 1.5;
    check(parse(anchored).templates[0].searchAnchor->width == 1.5,
        "Do not silently clip normalized anchor size; mapping eligibility is a later task.");
    anchored["templates"][0]["searchRoiNormalized"] = Json::array({0.0, 0.0, 1.0, 1.0});
    rejectDocument(anchored, "Both non-null ROI forms conflict");

    for (const auto& invalid : std::vector<Json>{Json::array({-0.1, 0.0, 1.0, 1.0}),
        Json::array({0.0, 0.0, 0.0, 1.0}), Json::array({0.5, 0.0, 0.6, 1.0}),
        Json::array({0.0, 0.0, 1.0}), Json::object(), Json{false}}) {
        rejectField(base, "/templates/0/searchRoiNormalized", invalid);
        rejectField(base, "/activeRegionNormalized", invalid);
    }
    rejectField(base, "/templates/0/searchAnchor", false);
    rejectField(base, "/templates/0/referenceActiveSize", nullptr);
    rejectField(base, "/templates/0/scaleBasis", nullptr);
    auto invalidAnchor = anchorDocument();
    invalidAnchor["width"] = 0;
    rejectField(base, "/templates/0/searchAnchor", invalidAnchor);
    invalidAnchor = anchorDocument();
    invalidAnchor["relativeTo"] = "SOURCE";
    rejectField(base, "/templates/0/searchAnchor", invalidAnchor);
    auto activeScale = base;
    activeScale["templates"][0]["scaleBasis"] = "ACTIVE";
    activeScale["templates"][0]["referenceActiveSize"] = {{"width", 1280}, {"height", 720}};
    check(parse(activeScale).templates[0].referenceActiveSize.width == 1280,
        "An explicit ACTIVE reference size is retained.");
}

void thresholdsAndScaleStrategies() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    const std::array<const char*, 3> methods{
        "TM_CCOEFF_NORMED", "TM_CCORR_NORMED", "TM_SQDIFF_NORMED"};
    for (std::size_t index = 0; index < methods.size(); ++index) {
        auto document = base;
        auto& pattern = document["templates"][0];
        pattern["method"] = methods[index];
        pattern["threshold"] = 0.5;
        pattern["coarseThreshold"] = index == 2 ? 0.75 : 0.25;
        const auto profile = parse(document);
        check(profile.templates[0].coarseThreshold == (index == 2 ? 0.75 : 0.25),
            "Preserve a correctly directed per-method coarse threshold.");
        pattern["coarseThreshold"] = 0.5;
        check(isSuccess(parseGameProfile(document.dump())), "Equal coarse/fine thresholds are valid.");
        pattern["coarseThreshold"] = index == 2 ? 0.25 : 0.75;
        rejectDocument(document, "Reject stricter coarse threshold even in DENSE");
        pattern["coarseThreshold"] = nullptr;
        pattern["threshold"] = index == 0 ? -1.0 : 0.0;
        check(isSuccess(parseGameProfile(document.dump())), "Method lower threshold boundary is valid.");
        pattern["threshold"] = 1.0;
        check(isSuccess(parseGameProfile(document.dump())), "Method upper threshold boundary is valid.");
        pattern["threshold"] = index == 0 ? -1.0001 : -0.0001;
        rejectDocument(document, "Reject threshold below the method range");
        pattern["threshold"] = 1.0001;
        rejectDocument(document, "Reject threshold above the method range");
    }
    rejectField(base, "/templates/0/threshold", nullptr);
    rejectField(base, "/templates/0/coarseThreshold", "0.7");
    rejectField(base, "/templates/0/method", "TM_CCOEFF");

    for (const auto* mode : {"FIXED", "REFERENCE_SIZE"}) {
        auto document = base;
        document["templates"][0]["scaleMode"] = mode;
        check(parse(document).templates[0].scales == std::vector<double>{1.0},
            "Fixed/reference scale mode has an explicit unit default.");
        document["templates"][0]["scales"] = Json::array({1.0});
        check(isSuccess(parseGameProfile(document.dump())), "Explicit unit scale is valid.");
        for (const auto& invalid : std::vector<Json>{nullptr, Json::array(), Json::array({2.0}),
            Json::array({1.0, 1.0}), Json::array({1.0, 0.5})}) {
            document["templates"][0]["scales"] = invalid;
            rejectDocument(document, "Fixed/reference mode rejects supplied extra scales");
        }
    }
    auto multi = base;
    multi["templates"][0]["scaleMode"] = "MULTI_SCALE";
    rejectDocument(multi, "MULTI_SCALE must supply scales");
    multi["templates"][0]["scales"] = Json::array({1.25, 0.75, 1.0, 1.25, 0.75});
    const auto scaled = parse(multi);
    check(scaled.templates[0].scales == std::vector<double>({1.25, 0.75, 1.0}),
        "Deduplicate scales while retaining first occurrence order.");
    check(parse(serialized(scaled)).templates[0].scales == scaled.templates[0].scales,
        "Preserve scale tie-break order in a round trip.");
    for (const auto& invalid : std::vector<Json>{nullptr, Json::array(), Json::array({0.0}),
        Json::array({-0.5}), Json::array({true})}) {
        multi["templates"][0]["scales"] = invalid;
        rejectDocument(multi, "Reject invalid multi-scale candidates");
    }
    ProfileLimits limits;
    limits.maxScalesPerTemplate = 2;
    multi["templates"][0]["scales"] = Json::array({0.75, 1.0, 1.25});
    expectError(parseGameProfile(multi.dump(), limits), ErrorCode::ResourceExhausted,
        "Enforce configured scale candidate budget");
}

void analysisAndSpatialContract() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    auto dense = base;
    dense["analysis"]["coarseHz"] = -0.5;
    dense["analysis"]["refineMarginMs"] = -7;
    const auto ignored = parse(dense);
    check(ignored.analysis.coarseHz == -0.5 && ignored.analysis.refineMarginMs == -7,
        "DENSE retains typed but inactive coarse-only values.");
    check(serialized(ignored)["analysis"]["coarseHz"] == -0.5,
        "Do not discard inactive configuration values on serialization.");
    rejectField(base, "/analysis/coarseHz", true);
    rejectField(base, "/analysis/refineMarginMs", 1.5);
    auto coarse = base;
    coarse["analysis"]["mode"] = "COARSE_TO_FINE";
    rejectDocument(coarse, "Coarse-to-fine requires explicit coarse parameters");
    coarse["analysis"]["coarseHz"] = 2.5;
    coarse["analysis"]["refineMarginMs"] = 0;
    check(parse(coarse).analysis.mode == AnalysisMode::CoarseToFine,
        "Accept explicit finite positive coarse frequency and zero margin.");
    rejectField(coarse, "/analysis/coarseHz", 0);
    rejectField(coarse, "/analysis/coarseHz", -1);
    rejectField(coarse, "/analysis/coarseHz", nullptr);
    rejectField(coarse, "/analysis/refineMarginMs", -1);
    rejectField(coarse, "/analysis/refineMarginMs", nullptr);
    rejectField(base, "/analysis/mode", "AUTO");

    auto spatial = base;
    spatial["analysis"]["spatial"] = Json::object();
    check(parse(spatial).analysis.dense.mode == SpatialMode::Native,
        "Missing stages in a present spatial object remain NATIVE.");
    rejectField(base, "/analysis/spatial", nullptr);
    for (const auto* stage : {"dense", "coarse", "refine"}) {
        const auto pointer = std::string{"/analysis/spatial/"} + stage;
        rejectField(base, pointer.c_str(), nullptr);
        spatial["analysis"]["spatial"][stage] = {{"mode", "MAX_FIT"}, {"maxWidth", 640}};
        check(isSuccess(parseGameProfile(spatial.dump())), "One MAX_FIT dimension is sufficient.");
        spatial["analysis"]["spatial"][stage] = {{"mode", "MAX_FIT"}, {"maxHeight", 480}};
        check(isSuccess(parseGameProfile(spatial.dump())), "Independent height-only MAX_FIT is valid.");
        spatial["analysis"]["spatial"][stage] = {{"mode", "MAX_FIT"}};
        rejectDocument(spatial, "MAX_FIT needs at least one size limit");
        spatial["analysis"]["spatial"][stage] = {{"mode", "MAX_FIT"}, {"maxWidth", 0}};
        rejectDocument(spatial, "MAX_FIT dimensions must be positive");
        spatial["analysis"]["spatial"][stage] = {{"mode", "MAX_FIT"}, {"maxWidth", 1.5}};
        rejectDocument(spatial, "MAX_FIT dimensions must be integers");
        spatial["analysis"]["spatial"][stage] = {{"mode", "NATIVE"}, {"maxWidth", 640}};
        rejectDocument(spatial, "NATIVE may not silently ignore a supplied limit");
        spatial["analysis"]["spatial"][stage] =
            {{"mode", "NATIVE"}, {"maxWidth", nullptr}, {"maxHeight", nullptr}};
        check(isSuccess(parseGameProfile(spatial.dump())), "NATIVE accepts explicit null limits.");
    }
    spatial["analysis"]["spatial"]["coarse"] = {{"mode", "MAX_FIT"}, {"maxWidth", 320}};
    const auto independent = parse(spatial);
    check(independent.analysis.dense.mode == SpatialMode::Native &&
        independent.analysis.coarse.mode == SpatialMode::MaxFit &&
        independent.analysis.refine.mode == SpatialMode::Native,
        "Stage settings remain independent of analysis mode and each other.");
}

void temporalAndBoundaryContract() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    for (const auto* field : {"minHits", "minDurationMs", "maxGapMs"}) {
        auto document = base;
        document["temporal"].erase(field);
        rejectDocument(document, std::string{"Temporal field is required: "} + field);
    }
    auto unbounded = base;
    unbounded["temporal"].erase("minMatchDurationMs");
    unbounded["temporal"].erase("maxMatchDurationMs");
    const auto withoutBounds = parse(unbounded);
    check(!withoutBounds.temporal.minMatchDurationMs && !withoutBounds.temporal.maxMatchDurationMs,
        "Omitted optional match-duration bounds mean unlimited, as do explicit null values.");
    check(take(profileContentHash(withoutBounds), "Hash omitted duration bounds") ==
        take(profileContentHash(parse(base)), "Hash null duration bounds"),
        "Omitted and null optional match-duration bounds have the same canonical meaning.");
    for (const auto* field : {"startAnchor", "endAnchor", "startOffsetMs", "endOffsetMs",
        "preRollMs", "postRollMs"}) {
        auto document = base;
        document["boundaries"].erase(field);
        rejectDocument(document, std::string{"Boundary field is required: "} + field);
    }
    rejectField(base, "/temporal/minHits", 0);
    rejectField(base, "/temporal/minHits", 2.0);
    rejectField(base, "/temporal/minDurationMs", -1);
    rejectField(base, "/temporal/maxGapMs", -1);
    rejectField(base, "/temporal/minMatchDurationMs", -1);
    rejectField(base, "/temporal/maxMatchDurationMs", -1);
    rejectField(base, "/boundaries/preRollMs", -1);
    rejectField(base, "/boundaries/postRollMs", -1);
    rejectField(base, "/boundaries/startAnchor", "MIDDLE");
    rejectField(base, "/boundaries/endAnchor", nullptr);
    auto duration = base;
    duration["temporal"]["minMatchDurationMs"] = 10;
    duration["temporal"]["maxMatchDurationMs"] = 10;
    check(isSuccess(parseGameProfile(duration.dump())), "Equal min/max match duration is valid.");
    duration["temporal"]["maxMatchDurationMs"] = 9;
    rejectDocument(duration, "Minimum duration cannot exceed maximum");
    duration["temporal"]["maxMatchDurationMs"] = nullptr;
    check(parse(duration).temporal.minMatchDurationMs == 10,
        "A finite minimum with unbounded maximum is valid.");

    auto extremes = base;
    const auto minimum = std::numeric_limits<std::int64_t>::min();
    const auto maximum = std::numeric_limits<std::int64_t>::max();
    extremes["boundaries"]["startOffsetMs"] = minimum;
    extremes["boundaries"]["endOffsetMs"] = maximum;
    extremes["temporal"]["minHits"] = maximum;
    extremes["temporal"]["maxGapMs"] = maximum;
    extremes["boundaries"]["preRollMs"] = maximum;
    const auto profile = parse(extremes);
    check(profile.boundaries.startOffsetMs == minimum && profile.boundaries.endOffsetMs == maximum,
        "Signed offsets preserve the full int64 range without arithmetic here.");
    check(serialized(profile)["boundaries"]["startOffsetMs"].get<std::int64_t>() == minimum,
        "Millisecond values round-trip as exact integer JSON tokens.");
    rejectField(base, "/boundaries/endOffsetMs", std::numeric_limits<std::uint64_t>::max());
    rejectField(base, "/boundaries/startOffsetMs", "-15");
}

void exactReferenceProvenance() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    const auto profile = parse(base);
    const auto& reference = profile.templates[0].referenceFrame;
    const auto maximum = std::numeric_limits<std::uint64_t>::max();
    check(reference.frameKey.timelineRevision.value == maximum &&
        reference.identity.volumeOrDevice == maximum && reference.fileSizeBytes == maximum,
        "Provenance preserves uint64 maximum values exactly.");
    check(reference.frameKey.displayIndex == std::uint64_t{9007199254740993ULL},
        "Display index is not rounded through binary64.");
    check(reference.frameKey.originalPts == std::int64_t{-9007199254740993LL} &&
        reference.frameKey.bestEffortPts == std::int64_t{-9007199254740992LL},
        "Keep distinct original and best-effort PTS without inventing equality.");
    check(std::get<media::UnixFileModificationTime>(reference.lastModified).secondsSince1970 ==
        std::numeric_limits<std::int64_t>::min(), "Preserve a signed source-time extreme.");
    const auto output = serialized(profile)["templates"][0]["referenceFrame"];
    check(output["frameKey"] == base["templates"][0]["referenceFrame"]["frameKey"],
        "FrameKey provenance survives serialization exactly.");
    check(output["sourceIdentity"] == base["templates"][0]["referenceFrame"]["sourceIdentity"],
        "Source identity survives serialization exactly.");
    check(reference.displayTransform.matrix.has_value() &&
        (*reference.displayTransform.matrix)[8] == 1073741824 &&
        reference.sampleAspectRatio.has_value(), "Keep display transform and SAR metadata.");

    auto unknown = base;
    auto& unknownKey = unknown["templates"][0]["referenceFrame"]["frameKey"];
    unknownKey["displayIndex"] = nullptr;
    unknownKey["originalPts"] = nullptr;
    unknownKey["bestEffortPts"] = nullptr;
    unknownKey["timestampQuality"] = "UNAVAILABLE";
    const auto unavailable = parse(unknown);
    check(!unavailable.templates[0].referenceFrame.frameKey.displayIndex &&
        !unavailable.templates[0].referenceFrame.frameKey.originalPts,
        "An unavailable timestamp and unknown index remain absent.");
    unknownKey["originalPts"] = "0";
    rejectDocument(unknown, "Unavailable timestamps cannot retain contradictory PTS");
    unknownKey["timestampQuality"] = "BEST_EFFORT";
    rejectDocument(unknown, "BEST_EFFORT requires bestEffortPts");
    unknownKey["bestEffortPts"] = "9223372036854775807";
    check(parse(unknown).templates[0].referenceFrame.frameKey.bestEffortPts ==
        std::numeric_limits<std::int64_t>::max(), "A valid best-effort extreme is preserved.");
    unknownKey["timestampQuality"] = "ORIGINAL";
    unknownKey["originalPts"] = nullptr;
    rejectDocument(unknown, "ORIGINAL requires originalPts");
    unknownKey["timestampQuality"] = "UNRELIABLE";
    unknownKey["bestEffortPts"] = nullptr;
    check(isSuccess(parseGameProfile(unknown.dump())),
        "UNRELIABLE can retain missing evidence without fabricated timestamps.");

    auto windows = base;
    auto& identity = windows["templates"][0]["referenceFrame"]["sourceIdentity"];
    identity["kind"] = "WINDOWS_VOLUME_FILE_INDEX";
    identity["lastModified"] = {{"ticks100nsSince1601", "18446744073709551615"}};
    const auto windowsReference = parse(windows).templates[0].referenceFrame;
    check(windowsReference.identity.kind == media::FileIdentityKind::WindowsVolumeFileIndex &&
        std::get<media::WindowsFileModificationTime>(windowsReference.lastModified).
            ticks100nsSince1601 == maximum,
        "Windows provenance can be preserved on a supplemental host without claiming Win11 execution.");
    rejectField(base, "/templates/0/referenceFrame/sourceId", "different-source");
    rejectField(base, "/templates/0/referenceFrame/streamIndex", 2);
    rejectField(base, "/templates/0/referenceFrame/timelineRevision", "2");
    rejectField(base, "/templates/0/referenceFrame/frameKey/displayIndex", "18446744073709551616");
    rejectField(base, "/templates/0/referenceFrame/frameKey/displayIndex", 1);
    rejectField(base, "/templates/0/referenceFrame/frameKey/originalPts", "9223372036854775808");
    rejectField(base, "/templates/0/referenceFrame/frameKey/originalPts", "-9223372036854775809");
    rejectField(base, "/templates/0/referenceFrame/frameKey/originalPts", -1);
    rejectField(base, "/templates/0/referenceFrame/frameKey/timeBase/den", 0);
    rejectField(base, "/templates/0/referenceFrame/frameKey/timeBase/num", -1);
    rejectField(base, "/templates/0/referenceFrame/sourceIdentity/lastModified/nanoseconds", 1000000000);
    rejectField(base, "/templates/0/referenceFrame/sourceIdentity/lastModified/secondsSince1970", 1);
    rejectField(base, "/templates/0/referenceFrame/sampleAspectRatio/den", 0);
    rejectField(base, "/templates/0/referenceFrame/displaySize/width", 0);
    rejectField(base, "/templates/0/referenceFrame/displayTransform/matrix", Json::array({1, 0}));

    auto overflow = base;
    overflow["templates"][0]["referenceFrame"]["displaySize"]["width"] =
        std::numeric_limits<std::int32_t>::max();
    overflow["templates"][0]["sourceRoiPx"] =
        Json::array({std::numeric_limits<std::int32_t>::max() - 1, 0, 2, 1});
    rejectDocument(overflow, "ROI checked addition must reject an out-of-reference int32 boundary");
    rejectField(base, "/templates/0/sourceRoiPx", Json::array({-1, 0, 4, 3}));
    rejectField(base, "/templates/0/sourceRoiPx", Json::array({0, 0, 0, 3}));
    rejectField(base, "/templates/0/sourceRoiPx", Json::array({1919, 0, 4, 3}));
    rejectField(base, "/templates/0/sourceRoiPx", Json::array({0, 0, 4.0, 3}));
}

void strictSchemaAndExtensions() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    for (const auto* field : {"schemaVersion", "profileId", "revision", "name", "referenceSize",
        "templates", "analysis", "temporal", "boundaries"}) {
        auto document = base;
        document.erase(field);
        rejectDocument(document, std::string{"Required root field: "} + field);
    }
    for (const auto* field : {"id", "name", "eventType", "enabled", "image", "assetHash",
        "referenceFrame", "sourceRoiPx", "method", "preprocess", "threshold", "scaleMode"}) {
        auto document = base;
        document["templates"][0].erase(field);
        rejectDocument(document, std::string{"Required template field: "} + field);
    }
    for (const auto* pointer : {"/unknown", "/templates/0/unknown", "/analysis/unknown",
        "/analysis/spatial/unknown", "/temporal/unknown", "/boundaries/unknown",
        "/templates/0/referenceFrame/unknown", "/templates/0/referenceFrame/sourceIdentity/unknown",
        "/templates/0/referenceFrame/frameKey/unknown", "/templates/0/referenceFrame/displayTransform/unknown",
        "/referenceSize/unknown"}) {
        rejectField(base, pointer, Json::object());
    }
    rejectField(base, "/schemaVersion", 0);
    rejectField(base, "/schemaVersion", 2);
    rejectField(base, "/schemaVersion", 1.0);
    rejectField(base, "/schemaVersion", true);
    rejectField(base, "/profileId", "");
    rejectField(base, "/revision", "");
    rejectField(base, "/templates/0/id", "");
    rejectField(base, "/templates/0/name", "");
    rejectField(base, "/templates/0/templateId", "renamed-id");
    rejectField(base, "/templates/0/eventType", "STARTED");
    rejectField(base, "/templates/0/enabled", 1);
    rejectField(base, "/templates/0/preprocess", "RGB");
    rejectField(base, "/templates/0/image", "../template.png");
    rejectField(base, "/templates/0/image", "/template.png");
    rejectField(base, "/templates/0/assetHash", "a-short-hash");
    rejectField(base, "/extensions", Json::array());
    rejectField(base, "/extensions", nullptr);
    rejectDocument(Json::array(), "Root must be a profile object");

    auto extensions = base;
    const std::string embeddedNull{"a\0b", 3};
    extensions["extensions"] = {{"futureVendor", {{"version", 17},
        {"payload", Json::array({nullptr, true, "扩展", 1, 1.0,
            std::numeric_limits<std::uint64_t>::max()})}, {"binarySafeString", embeddedNull}}}};
    const auto output = serialized(parse(extensions));
    check(output["extensions"] == extensions["extensions"],
        "Unknown extension content survives a typed profile round trip.");
    check(output["extensions"]["futureVendor"]["payload"][3].is_number_integer() &&
        output["extensions"]["futureVendor"]["payload"][4].is_number_float(),
        "Preserve integer versus floating extension value types.");
    check(output["extensions"]["futureVendor"]["binarySafeString"].get<std::string>() == embeddedNull,
        "Escaped U+0000 is preserved inside extension data.");
    auto duplicateKey = base.dump();
    duplicateKey.insert(1, "\"profileId\":\"different\",");
    rejected(parseGameProfile(duplicateKey), "Duplicate profile key is not last-wins");
    rejected(parseGameProfile(base.dump() + " trailing"), "Trailing non-JSON input");
    const auto before = fileBytes(asset.path());
    rejectField(base, "/templates/0/threshold", "invalid");
    check(fileBytes(asset.path()) == before, "Parsing never changes referenced asset bytes.");
    ProfileLimits limits;
    limits.maxTemplates = 1;
    expectError(parseGameProfile(base.dump(), limits), ErrorCode::ResourceExhausted,
        "Enforce declared template budget");
}

void canonicalContentHashContract() {
    AssetFixture asset;
    auto document = profileDocument(asset);
    document["extensions"] = {{"z", 4}, {"a", {{"second", 2}, {"first", 1}}}};
    const auto profile = parse(document);
    const auto canonical = take(serializeGameProfile(profile), "Canonical profile serialization");
    const auto hash = take(profileContentHash(profile), "Canonical profile hash");
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(canonical.data()), canonical.size()};
    check(hash == encodedSha256(bytes), "Content hash is independent SHA-256 of canonical UTF-8 bytes.");
    nlohmann::ordered_json reverse = nlohmann::ordered_json::object();
    for (auto item = document.rbegin(); item != document.rend(); ++item) {
        reverse[item.key()] = item.value();
    }
    const auto reordered = take(parseGameProfile(reverse.dump(2)), "Parse different key order and spacing");
    check(take(profileContentHash(reordered), "Hash reordered profile") == hash,
        "Object source order and whitespace cannot change the content hash.");

    auto defaults = document;
    defaults["templates"][0]["scales"] = Json::array({1.0});
    defaults["templates"][0]["scaleBasis"] = "SOURCE";
    defaults["templates"][0]["referenceActiveSize"] = {{"width", 1920}, {"height", 1080}};
    defaults["analysis"]["spatial"] = {{"dense", {{"mode", "NATIVE"}}},
        {"coarse", {{"mode", "NATIVE"}}}, {"refine", {{"mode", "NATIVE"}}}};
    check(take(profileContentHash(parse(defaults)), "Hash explicit defaults") == hash,
        "Typed default values canonicalize identically to omission.");
    auto changed = profile;
    changed.templates[0].threshold = 0.7;
    check(take(profileContentHash(changed), "Hash changed threshold") != hash,
        "Changing matching content changes its fingerprint.");
    changed = profile;
    changed.templates[0].assetHash = std::string(64, '0');
    check(take(profileContentHash(changed), "Hash changed asset declaration") != hash,
        "Asset encoded-content hashes participate in profile identity.");
    changed = profile;
    changed.extensions["a"]["first"] = 1.0;
    check(take(profileContentHash(changed), "Hash extension floating type") != hash,
        "Canonical v1 retains numeric type distinctions in extension values.");
    changed = profile;
    std::swap(changed.templates[0], changed.templates[1]);
    check(take(profileContentHash(changed), "Hash reordered template array") != hash,
        "Meaningful array order is not discarded by canonicalization.");
}

void typedMutationValidation() {
    AssetFixture asset;
    const auto profile = parse(profileDocument(asset));
    const auto rejectTyped = [&](auto mutate) {
        auto invalid = profile;
        mutate(invalid);
        const auto result = validateGameProfile(invalid);
        const auto& error = rejected(result, "Validate directly edited typed profile");
        check(error.code == ErrorCode::InvalidConfig && error.fieldPath.has_value(),
            "Typed validation preserves actionable field diagnostics.");
        rejected(serializeGameProfile(invalid), "Do not serialize an invalid typed profile");
        rejected(profileContentHash(invalid), "Do not hash an invalid typed profile");
    };
    rejectTyped([](GameProfile& value) {
        value.templates[0].threshold = std::numeric_limits<double>::infinity();
    });
    rejectTyped([](GameProfile& value) {
        value.templates[0].coarseThreshold = std::numeric_limits<double>::quiet_NaN();
    });
    rejectTyped([](GameProfile& value) {
        value.templates[0].method = static_cast<MatchingMethod>(999);
    });
    rejectTyped([](GameProfile& value) {
        value.templates[0].scales = {0.0};
    });
    rejectTyped([](GameProfile& value) {
        value.templates[0].sourceRoiPx.width = std::numeric_limits<std::int32_t>::max();
    });
    rejectTyped([](GameProfile& value) {
        value.templates[0].searchRoiNormalized = NormalizedRect{0, 0, 0, 1};
    });
    rejectTyped([](GameProfile& value) {
        value.analysis.coarseHz = std::numeric_limits<double>::infinity();
    });
    rejectTyped([](GameProfile& value) {
        value.analysis.dense.maxWidth = 12;
    });
    rejectTyped([](GameProfile& value) {
        value.temporal.minMatchDurationMs = 5;
        value.temporal.maxMatchDurationMs = 4;
    });
    rejectTyped([](GameProfile& value) {
        value.extensions = Json::array();
    });
    rejectTyped([](GameProfile& value) {
        value.templates[0].referenceFrame.frameKey.timestampQuality = TimestampQuality::Original;
        value.templates[0].referenceFrame.frameKey.originalPts.reset();
    });
    check(isSuccess(validateGameProfile(profile)), "Failed edited values leave the original profile valid.");

    auto deep = profile;
    Json* cursor = &deep.extensions;
    for (std::size_t level = 0; level < 20'000; ++level) {
        (*cursor)["nested"] = Json::object();
        cursor = &(*cursor)["nested"];
    }
    // The hostile DOM is built iteratively and only passed by const reference.
    // A recursive copy before checking the depth budget would exhaust the stack.
    expectError(validateGameProfile(deep), ErrorCode::ResourceExhausted,
        "Depth-budget typed validation before deep DOM copy");
    expectError(serializeGameProfile(deep), ErrorCode::ResourceExhausted,
        "Depth-budget serialization before deep DOM copy");
    expectError(profileContentHash(deep), ErrorCode::ResourceExhausted,
        "Depth-budget content hash before deep DOM copy");
    expectError(freezeProfile(deep, asset.directory.path()), ErrorCode::ResourceExhausted,
        "Depth-budget snapshot before deep DOM copy");
    expectError(copyProfile(deep, take(ProfileId::parse("deep-copy"), "Deep copy ID"),
        take(ProfileRevision::parse("deep-copy-revision"), "Deep copy revision"), "Deep copy"),
        ErrorCode::ResourceExhausted, "Depth-budget profile copy before deep DOM copy");
    const auto originalHash = take(profileContentHash(profile), "Current profile before deep replacement");
    expectError(reviseProfile(profile, deep, profile.revision,
        take(ProfileRevision::parse("deep-next-revision"), "Deep next revision")),
        ErrorCode::ResourceExhausted, "Depth-budget revision before replacement deep DOM copy");
    check(take(profileContentHash(profile), "Current profile after deep replacement") == originalHash,
        "A rejected deep replacement leaves the current configuration unchanged.");
}

void snapshotsCopiesAndRevisionIsolation() {
    AssetFixture asset;
    auto document = profileDocument(asset);
    document["extensions"] = {{"editor", {{"nested", Json::array({1, 2, 3})}}}};
    auto original = parse(document);
    const std::vector<double> inputScales{1.25, 0.75, 1.25, 1.0, 0.75};
    const std::vector<double> normalizedScales{1.25, 0.75, 1.0};
    original.templates[0].scaleMode = ScaleMode::MultiScale;
    original.templates[0].scales = inputScales;
    const auto originalJson = take(serializeGameProfile(original), "Original configuration");
    const auto originalHash = take(profileContentHash(original), "Original content hash");
    const auto sourceBytes = fileBytes(asset.path());
    auto snapshot = take(freezeProfile(original, asset.directory.path()), "Freeze real template PNGs");
    check(snapshot->contentHash() == originalHash && snapshot->assets().size() == 2,
        "Snapshot binds the exact configuration hash to every verified asset.");
    check(snapshot->profile().templates[0].scales == normalizedScales &&
        original.templates[0].scales == inputScales,
        "Snapshot normalizes a typed scale list without altering its caller-owned value.");
    for (const auto& entry : snapshot->assets()) {
        check(entry->sha256() == asset.hash && entry->width() == 4 && entry->height() == 3,
            "Each template retains encoded hash and source crop dimensions.");
        check(std::equal(entry->bgrPixels().begin(), entry->bgrPixels().end(), asset.expectedBgr.begin()),
            "Snapshot pixels match independently generated BGR values.");
    }
    auto copied = take(copyProfile(original, take(ProfileId::parse("profile-copy"), "Copy ID"),
        take(ProfileRevision::parse("revision-copy"), "Copy revision"), "副本"), "Copy profile");
    check(copied.profileId.value() == "profile-copy" && copied.revision.value() == "revision-copy" &&
        copied.name == "副本", "Copy has independent explicit identity, revision and name.");
    check(copied.templates[0].image == original.templates[0].image &&
        copied.templates[0].assetHash == original.templates[0].assetHash,
        "Copies share immutable asset references without duplicating files.");
    check(copied.templates[0].scales == normalizedScales,
        "A copied typed profile returns the same normalized scale order as its canonical content.");
    copied.templates[0].threshold = 0.6;
    copied.extensions["editor"]["nested"][0] = 9;
    check(take(serializeGameProfile(original), "Original after copy edits") == originalJson,
        "Editing copied nested fields does not mutate the source configuration.");
    auto copiedSnapshot = take(freezeProfile(copied, asset.directory.path()), "Freeze copied profile");
    check(copiedSnapshot->contentHash() != snapshot->contentHash() &&
        copiedSnapshot->assets()[0]->sha256() == snapshot->assets()[0]->sha256(),
        "Independent configuration snapshots may refer to the same immutable encoded asset.");
    check(fileBytes(asset.path()) == sourceBytes, "Copy and freeze operations are read-only for assets.");

    auto replacement = original;
    replacement.templates[1].threshold = 0.65;
    replacement.name = "编辑后配置";
    const auto edited = take(reviseProfile(original, replacement, original.revision,
        take(ProfileRevision::parse("revision-edited"), "Edited revision")), "Revise profile");
    check(edited.profileId == original.profileId && edited.revision.value() == "revision-edited" &&
        edited.templates[1].threshold == 0.65, "An edit creates a new revision with the replacement values.");
    check(edited.templates[0].scales == normalizedScales && original.templates[0].scales == inputScales,
        "Revision replacement normalizes its new value and leaves prior typed scales untouched.");
    check(take(serializeGameProfile(original), "Original after revision") == originalJson,
        "Revision replacement does not mutate the prior value.");
    expectError(reviseProfile(original, replacement,
        take(ProfileRevision::parse("stale-revision"), "Stale revision"),
        take(ProfileRevision::parse("next-revision"), "Next revision")),
        ErrorCode::Conflict, "Reject stale optimistic revision");
    rejected(copyProfile(original, original.profileId,
        take(ProfileRevision::parse("different-revision"), "Different revision"), "Invalid copy"),
        "Copy requires a new profile ID");
    rejected(reviseProfile(original, copied, original.revision,
        take(ProfileRevision::parse("revision-invalid"), "Invalid revision")),
        "Revision replacement must belong to the same profile");

    original.name = "GUI 后续编辑";
    original.templates[0].threshold = 0.55;
    original.extensions["editor"]["nested"][0] = 99;
    check(snapshot->contentHash() == originalHash &&
        take(serializeGameProfile(snapshot->profile()), "Frozen configuration") == originalJson,
        "Frozen configuration is independent of later mutable GUI edits.");
    auto sharedSnapshot = snapshot;
    auto retainedAsset = snapshot->assets()[0];
    snapshot.reset();
    copiedSnapshot.reset();
    check(sharedSnapshot->contentHash() == originalHash &&
        retainedAsset->bgrPixels().size() == asset.expectedBgr.size(),
        "Shared immutable ownership remains valid after other snapshot owners are destroyed.");
    auto damaged = sourceBytes;
    damaged.back() ^= 1U;
    writeBytes(asset.path(), damaged);
    check(std::equal(retainedAsset->bgrPixels().begin(), retainedAsset->bgrPixels().end(),
        asset.expectedBgr.begin()), "Later on-disk changes cannot mutate already loaded pixels.");
    rejected(freezeProfile(sharedSnapshot->profile(), asset.directory.path()),
        "A subsequent freeze must independently detect changed asset bytes");
    check(sharedSnapshot->contentHash() == originalHash,
        "A failed replacement load leaves the running snapshot intact.");
}

void snapshotAssociationBudgetsAndCancellation() {
    AssetFixture asset;
    const auto base = profileDocument(asset);
    const auto profile = parse(base);
    const auto before = fileBytes(asset.path());
    auto wrongDimensions = base;
    wrongDimensions["templates"][1]["sourceRoiPx"] = Json::array({8, 10, 5, 3});
    const auto independentlyValid = parse(wrongDimensions);
    rejected(freezeProfile(independentlyValid, asset.directory.path()),
        "Each shared asset reference must satisfy its own crop dimensions");
    auto missing = base;
    missing["templates"][1]["image"] = "assets/missing.png";
    rejected(freezeProfile(parse(missing), asset.directory.path()),
        "Every declared path must be loaded even when another reference has the same hash");
    auto wrongHash = base;
    wrongHash["templates"][1]["assetHash"] = std::string(64, '0');
    rejected(freezeProfile(parse(wrongHash), asset.directory.path()),
        "Every declared asset hash must match encoded file bytes");

    SnapshotLimits limits;
    limits.maxTotalEncodedBytes = static_cast<std::uint64_t>(asset.encoded.size()) * 2U;
    // At the second RGB image: retained first BGR (36) + native decode (36)
    // + newly owned BGR (36), with the first native image already released.
    limits.maxTotalPixelBytes = 108;
    check(isSuccess(freezeProfile(profile, asset.directory.path(), limits)),
        "Exact cumulative encoded and raster peak budgets admit both templates.");
    --limits.maxTotalEncodedBytes;
    expectError(freezeProfile(profile, asset.directory.path(), limits), ErrorCode::ResourceExhausted,
        "Aggregate encoded budget one byte short");
    ++limits.maxTotalEncodedBytes;
    --limits.maxTotalPixelBytes;
    expectError(freezeProfile(profile, asset.directory.path(), limits), ErrorCode::ResourceExhausted,
        "Aggregate retained plus decode raster budget one byte short");
    std::stop_source cancellation;
    cancellation.request_stop();
    expectError(freezeProfile(profile, asset.directory.path(), {}, cancellation.get_token()),
        ErrorCode::Cancelled, "Cancelled snapshot cannot be published");
    check(fileBytes(asset.path()) == before, "All failed/cancelled snapshot attempts leave PNG bytes intact.");
    check(take(serializeGameProfile(profile), "Original after failed snapshot attempts") ==
        take(serializeGameProfile(parse(base)), "Fresh profile comparison"),
        "Failed/cancelled attempts do not change the supplied configuration.");

    auto disabled = base;
    auto extra = base["templates"][0];
    extra["id"] = "disabled-third";
    extra["enabled"] = false;
    disabled["templates"].push_back(extra);
    const auto allAssets = take(freezeProfile(parse(disabled), asset.directory.path()),
        "Freeze with a valid disabled template");
    check(allAssets->assets().size() == 3 && !allAssets->profile().templates[2].enabled,
        "Snapshot asset order includes disabled declarations without enabling them.");
}

void writePattern(AssetFixture& asset, const cv::Mat& pixels) {
    asset.encoded.clear();
    check(cv::imencode(".png", pixels, asset.encoded), "Encode a method-validity fixture.");
    verifyEncodedFixture(asset.encoded, asset.width, asset.height);
    asset.hash = encodedSha256(asset.encoded);
    writeBytes(asset.path(), asset.encoded);
}

void exactStaticTemplateDegeneracy() {
    AssetFixture asset;
    const std::array<const char*, 3> methods{
        "TM_CCOEFF_NORMED", "TM_CCORR_NORMED", "TM_SQDIFF_NORMED"};
    const cv::Mat nonzeroConstant(asset.height, asset.width, CV_8UC3, cv::Scalar{32, 64, 96});
    writePattern(asset, nonzeroConstant);
    for (std::size_t index = 0; index < methods.size(); ++index) {
        auto document = profileDocument(asset);
        for (auto& pattern : document["templates"]) {
            pattern["method"] = methods[index];
        }
        const auto profile = parse(document);
        const auto result = freezeProfile(profile, asset.directory.path());
        if (index == 0) {
            rejected(result, "A constant CCOEFF template has zero centered variance");
        } else {
            check(isSuccess(result), "A nonzero constant template retains CCORR/SQDIFF energy.");
        }
    }
    const cv::Mat zero(asset.height, asset.width, CV_8UC3, cv::Scalar{0, 0, 0});
    writePattern(asset, zero);
    for (const auto* method : methods) {
        auto document = profileDocument(asset);
        for (auto& pattern : document["templates"]) {
            pattern["method"] = method;
        }
        rejected(freezeProfile(parse(document), asset.directory.path()),
            "All-zero pixels have no valid normalized template denominator");
    }

    cv::Mat chromatic(asset.height, asset.width, CV_8UC3);
    check(chromatic.rows == asset.height && chromatic.cols == asset.width && chromatic.type() == CV_8UC3,
        "Construct the chromatic fixture raster before writing pixels.");
    for (std::int32_t y = 0; y < asset.height; ++y) {
        for (std::int32_t x = 0; x < asset.width; ++x) {
            // Both are 30 in OpenCV's 8-bit BGR-to-gray conversion, while
            // their BGR channel values vary. No target matching is performed.
            chromatic.at<cv::Vec3b>(y, x) = (x + y) % 2 == 0 ?
                cv::Vec3b{0, 0, 100} : cv::Vec3b{0, 51, 0};
        }
    }
    writePattern(asset, chromatic);
    auto document = profileDocument(asset);
    rejected(freezeProfile(parse(document), asset.directory.path()),
        "CCOEFF validity must use the selected grayscale preprocessing");
    for (auto& pattern : document["templates"]) {
        pattern["preprocess"] = "BGR";
    }
    check(isSuccess(freezeProfile(parse(document), asset.directory.path())),
        "The same chromatic pixels have nonzero centered variance in BGR.");
}

} // namespace

int main() {
    TestRun tests;
    tests.group("normal round trip and draft readiness", normalRoundTripAndReadiness);
    tests.group("optional fields and ROI contract", optionalFieldsAndRoiContract);
    tests.group("per-method thresholds and scale strategies", thresholdsAndScaleStrategies);
    tests.group("analysis and independent spatial settings", analysisAndSpatialContract);
    tests.group("temporal and boundary fields", temporalAndBoundaryContract);
    tests.group("exact reference frame provenance", exactReferenceProvenance);
    tests.group("strict schema and preserved extensions", strictSchemaAndExtensions);
    tests.group("canonical content hash", canonicalContentHashContract);
    tests.group("direct typed mutation validation", typedMutationValidation);
    tests.group("snapshots copies and revision isolation", snapshotsCopiesAndRevisionIsolation);
    tests.group("asset association budgets and cancellation", snapshotAssociationBudgetsAndCancellation);
    tests.group("method-specific exact template degeneracy", exactStaticTemplateDegeneracy);
    return tests.finish();
}
