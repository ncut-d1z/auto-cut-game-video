#include "acgv/profile/profile.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <new>
#include <set>
#include <stdexcept>
#include <utility>

namespace acgv::profile {
namespace {

struct Failure { Error error; };

[[noreturn]] void fail(const std::string& path, std::string message,
    ErrorCode code = ErrorCode::InvalidConfig) {
    auto error = makeError(code, std::move(message));
    error.fieldPath = path;
    throw Failure{std::move(error)};
}

std::string child(const std::string& path, std::string_view key) {
    std::string result = path + '/';
    for (const char c : key) {
        if (c == '~') result += "~0";
        else if (c == '/') result += "~1";
        else result += c;
    }
    return result;
}

void object(const Json& value, const std::string& path,
    std::initializer_list<std::string_view> allowed) {
    if (!value.is_object()) fail(path, "Expected an object.");
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end())
            fail(child(path, it.key()), "Unknown schema field; extensions must use the top-level extensions object.");
    }
}

const Json& required(const Json& value, const std::string& path, std::string_view key) {
    const auto it = value.find(key);
    if (it == value.end()) fail(child(path, key), "Missing required field.");
    return *it;
}

const Json* optional(const Json& value, std::string_view key) {
    const auto it = value.find(key);
    return it == value.end() || it->is_null() ? nullptr : &*it;
}

std::string string(const Json& value, const std::string& path, bool nonempty = false) {
    if (!value.is_string()) fail(path, "Expected a UTF-8 string.");
    auto result = value.get<std::string>();
    if (nonempty && result.empty()) fail(path, "String cannot be empty.");
    return result;
}

template<class T> T id(const Json& value, const std::string& path) {
    auto parsed = T::parse(string(value, path, true));
    if (const auto* error = errorIf(parsed)) fail(path, error->message);
    return std::get<T>(std::move(parsed));
}

bool boolean(const Json& value, const std::string& path) {
    if (!value.is_boolean()) fail(path, "Expected a boolean.");
    return value.get<bool>();
}

std::int64_t integer(const Json& value, const std::string& path) {
    if (value.is_number_unsigned()) {
        const auto n = value.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            fail(path, "Integer exceeds int64 range.");
        return static_cast<std::int64_t>(n);
    }
    if (!value.is_number_integer()) fail(path, "Expected an exact integer, not a floating-point or string value.");
    return value.get<std::int64_t>();
}

std::int32_t int32(const Json& value, const std::string& path, bool positive = false) {
    const auto n = integer(value, path);
    if (n < std::numeric_limits<std::int32_t>::min() || n > std::numeric_limits<std::int32_t>::max())
        fail(path, "Integer exceeds int32 range.");
    if (positive && n <= 0) fail(path, "Expected a positive integer.");
    return static_cast<std::int32_t>(n);
}

double number(const Json& value, const std::string& path) {
    if (!value.is_number()) fail(path, "Expected a finite number.");
    const auto n = value.get<double>();
    if (!std::isfinite(n)) fail(path, "Expected a finite number.");
    return n == 0.0 ? 0.0 : n;
}

template<class T> T decimal(const Json& value, const std::string& path) {
    const auto text = string(value, path, true);
    T result{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()
        || std::to_string(result) != text) fail(path, "Expected a canonical decimal string within its 64-bit range.");
    return result;
}

template<class T> T named(const Json& value, const std::string& path,
    std::initializer_list<std::pair<std::string_view, T>> names) {
    const auto text = string(value, path);
    for (const auto& [name, enumeration] : names) if (name == text) return enumeration;
    fail(path, "Unsupported schema enumeration.");
}

template<class T> std::string enumName(T value, const std::string& path,
    std::initializer_list<std::pair<std::string_view, T>> names) {
    for (const auto& [name, enumeration] : names) if (enumeration == value) return std::string(name);
    fail(path, "Invalid in-memory enumeration.");
}

void exactArray(const Json& value, const std::string& path, std::size_t count) {
    if (!value.is_array() || value.size() != count) fail(path, "Array has the wrong type or element count.");
}

PixelSize size(const Json& value, const std::string& path) {
    object(value, path, {"width", "height"});
    return {int32(required(value, path, "width"), child(path, "width"), true),
        int32(required(value, path, "height"), child(path, "height"), true)};
}

Rational rational(const Json& value, const std::string& path) {
    object(value, path, {"num", "den"});
    return {int32(required(value, path, "num"), child(path, "num"), true),
        int32(required(value, path, "den"), child(path, "den"), true)};
}

NormalizedRect normalized(const Json& value, const std::string& path) {
    exactArray(value, path, 4);
    NormalizedRect r{number(value[0], child(path, "0")), number(value[1], child(path, "1")),
        number(value[2], child(path, "2")), number(value[3], child(path, "3"))};
    if (r.x < 0 || r.y < 0 || r.x > 1 || r.y > 1 || r.width <= 0 || r.height <= 0 || r.width > 1 || r.height > 1
        || r.x + r.width > 1 || r.y + r.height > 1)
        fail(path, "Normalized rectangle must have positive size and lie inside [0,1].");
    return r;
}

PixelRect pixels(const Json& value, const std::string& path, PixelSize bounds) {
    exactArray(value, path, 4);
    PixelRect r{int32(value[0], child(path, "0")), int32(value[1], child(path, "1")),
        int32(value[2], child(path, "2"), true), int32(value[3], child(path, "3"), true)};
    if (r.x < 0 || r.y < 0 || static_cast<std::int64_t>(r.x) + r.width > bounds.width
        || static_cast<std::int64_t>(r.y) + r.height > bounds.height)
        fail(path, "Pixel rectangle exceeds the template reference display raster.");
    return r;
}

SearchAnchor anchor(const Json& value, const std::string& path) {
    object(value, path, {"xAnchor", "yAnchor", "offsetX", "offsetY", "width", "height", "units", "region"});
    SearchAnchor r;
    r.xAnchor = named<XAnchor>(required(value, path, "xAnchor"), child(path, "xAnchor"),
        {{"LEFT", XAnchor::Left}, {"CENTER", XAnchor::Center}, {"RIGHT", XAnchor::Right}});
    r.yAnchor = named<YAnchor>(required(value, path, "yAnchor"), child(path, "yAnchor"),
        {{"TOP", YAnchor::Top}, {"CENTER", YAnchor::Center}, {"BOTTOM", YAnchor::Bottom}});
    r.offsetX = number(required(value, path, "offsetX"), child(path, "offsetX"));
    r.offsetY = number(required(value, path, "offsetY"), child(path, "offsetY"));
    r.width = number(required(value, path, "width"), child(path, "width"));
    r.height = number(required(value, path, "height"), child(path, "height"));
    if (r.width <= 0 || r.height <= 0) fail(path, "Anchor width and height must be positive.");
    r.units = named<AnchorUnits>(required(value, path, "units"), child(path, "units"),
        {{"NORMALIZED", AnchorUnits::Normalized}, {"PIXELS", AnchorUnits::Pixels}});
    r.region = named<AnchorRegion>(required(value, path, "region"), child(path, "region"),
        {{"SOURCE", AnchorRegion::Source}, {"ACTIVE", AnchorRegion::Active}});
    return r;
}

media::DisplayTransformInfo transform(const Json& value, const std::string& path) {
    object(value, path, {"status", "matrix", "matrixSource", "rotationDegrees", "rotationTag", "rotationTagSource", "rotationTagDegrees"});
    media::DisplayTransformInfo r;
    r.status = named<media::DisplayTransformStatus>(required(value, path, "status"), child(path, "status"),
        {{"UNSPECIFIED", media::DisplayTransformStatus::Unspecified}, {"IDENTITY", media::DisplayTransformStatus::Identity},
         {"REQUIRES_NORMALIZATION", media::DisplayTransformStatus::RequiresNormalization}});
    if (const auto* matrix = optional(value, "matrix")) {
        exactArray(*matrix, child(path, "matrix"), 9);
        std::array<std::int32_t, 9> entries{};
        for (std::size_t i = 0; i < entries.size(); ++i)
            entries[i] = int32((*matrix)[i], child(child(path, "matrix"), std::to_string(i)));
        r.matrix = entries;
    }
    if (const auto* v = optional(value, "matrixSource")) r.matrixSource = string(*v, child(path, "matrixSource"));
    if (const auto* v = optional(value, "rotationDegrees")) r.rotationDegrees = number(*v, child(path, "rotationDegrees"));
    if (const auto* v = optional(value, "rotationTag")) r.rotationTag = string(*v, child(path, "rotationTag"));
    if (const auto* v = optional(value, "rotationTagSource")) r.rotationTagSource = string(*v, child(path, "rotationTagSource"));
    if (const auto* v = optional(value, "rotationTagDegrees")) r.rotationTagDegrees = number(*v, child(path, "rotationTagDegrees"));
    return r;
}

FrameKey frame(const Json& value, const std::string& path) {
    object(value, path, {"sourceId", "streamIndex", "timelineRevision", "displayIndex", "originalPts", "bestEffortPts", "timeBase", "timestampQuality"});
    FrameKey key{id<SourceId>(required(value, path, "sourceId"), child(path, "sourceId")),
        int32(required(value, path, "streamIndex"), child(path, "streamIndex")),
        TimelineRevision{decimal<std::uint64_t>(required(value, path, "timelineRevision"), child(path, "timelineRevision"))},
        {}, {}, {}, rational(required(value, path, "timeBase"), child(path, "timeBase")),
        named<TimestampQuality>(required(value, path, "timestampQuality"), child(path, "timestampQuality"),
            {{"ORIGINAL", TimestampQuality::Original}, {"BEST_EFFORT", TimestampQuality::BestEffort},
             {"UNAVAILABLE", TimestampQuality::Unavailable}, {"UNRELIABLE", TimestampQuality::Unreliable}})};
    if (const auto* v = optional(value, "displayIndex")) key.displayIndex = decimal<std::uint64_t>(*v, child(path, "displayIndex"));
    if (const auto* v = optional(value, "originalPts")) key.originalPts = decimal<std::int64_t>(*v, child(path, "originalPts"));
    if (const auto* v = optional(value, "bestEffortPts")) key.bestEffortPts = decimal<std::int64_t>(*v, child(path, "bestEffortPts"));
    if (key.streamIndex < 0) fail(child(path, "streamIndex"), "Stream index must be nonnegative.");
    if (const auto status = validateFrameKey(key); const auto* error = errorIf(status)) fail(path, error->message);
    return key;
}

ReferenceFrame reference(const Json& value, const std::string& path) {
    object(value, path, {"sourceId", "sourceIdentity", "streamIndex", "timelineRevision", "frameKey", "displaySize", "displayTransform", "sampleAspectRatio"});
    auto key = frame(required(value, path, "frameKey"), child(path, "frameKey"));
    if (id<SourceId>(required(value, path, "sourceId"), child(path, "sourceId")) != key.sourceId)
        fail(child(path, "sourceId"), "Source ID differs from FrameKey.");
    if (int32(required(value, path, "streamIndex"), child(path, "streamIndex")) != key.streamIndex)
        fail(child(path, "streamIndex"), "Stream index differs from FrameKey.");
    if (decimal<std::uint64_t>(required(value, path, "timelineRevision"), child(path, "timelineRevision")) != key.timelineRevision.value)
        fail(child(path, "timelineRevision"), "Timeline revision differs from FrameKey.");
    const auto& identity = required(value, path, "sourceIdentity");
    const auto ip = child(path, "sourceIdentity");
    object(identity, ip, {"kind", "volumeOrDevice", "fileIndexOrInode", "fileSizeBytes", "lastModified"});
    media::FileIdentity nativeIdentity{
        named<media::FileIdentityKind>(required(identity, ip, "kind"), child(ip, "kind"),
            {{"POSIX_DEVICE_INODE", media::FileIdentityKind::PosixDeviceInode}, {"WINDOWS_VOLUME_FILE_INDEX", media::FileIdentityKind::WindowsVolumeFileIndex}}),
        decimal<std::uint64_t>(required(identity, ip, "volumeOrDevice"), child(ip, "volumeOrDevice")),
        decimal<std::uint64_t>(required(identity, ip, "fileIndexOrInode"), child(ip, "fileIndexOrInode"))};
    const auto& modified = required(identity, ip, "lastModified");
    const auto mp = child(ip, "lastModified");
    media::FileModificationTime mtime;
    if (nativeIdentity.kind == media::FileIdentityKind::PosixDeviceInode) {
        object(modified, mp, {"secondsSince1970", "nanoseconds"});
        const auto ns = integer(required(modified, mp, "nanoseconds"), child(mp, "nanoseconds"));
        if (ns < 0 || ns >= 1'000'000'000) fail(child(mp, "nanoseconds"), "Nanoseconds must lie in [0,999999999].");
        mtime = media::UnixFileModificationTime{decimal<std::int64_t>(required(modified, mp, "secondsSince1970"), child(mp, "secondsSince1970")), static_cast<std::uint32_t>(ns)};
    } else {
        object(modified, mp, {"ticks100nsSince1601"});
        mtime = media::WindowsFileModificationTime{decimal<std::uint64_t>(required(modified, mp, "ticks100nsSince1601"), child(mp, "ticks100nsSince1601"))};
    }
    ReferenceFrame r{std::move(key), nativeIdentity,
        decimal<std::uint64_t>(required(identity, ip, "fileSizeBytes"), child(ip, "fileSizeBytes")),
        std::move(mtime), size(required(value, path, "displaySize"), child(path, "displaySize")),
        transform(required(value, path, "displayTransform"), child(path, "displayTransform")), {}};
    if (const auto* sar = optional(value, "sampleAspectRatio")) r.sampleAspectRatio = rational(*sar, child(path, "sampleAspectRatio"));
    return r;
}

SpatialSettings spatial(const Json& value, const std::string& path) {
    object(value, path, {"mode", "maxWidth", "maxHeight"});
    SpatialSettings r;
    r.mode = named<SpatialMode>(required(value, path, "mode"), child(path, "mode"),
        {{"NATIVE", SpatialMode::Native}, {"MAX_FIT", SpatialMode::MaxFit}});
    if (const auto* v = optional(value, "maxWidth")) r.maxWidth = int32(*v, child(path, "maxWidth"), true);
    if (const auto* v = optional(value, "maxHeight")) r.maxHeight = int32(*v, child(path, "maxHeight"), true);
    if (r.mode == SpatialMode::Native && (r.maxWidth || r.maxHeight)) fail(path, "NATIVE must not configure spatial bounds.");
    if (r.mode == SpatialMode::MaxFit && !r.maxWidth && !r.maxHeight) fail(path, "MAX_FIT requires at least one positive dimension bound.");
    return r;
}

AnalysisSettings analysis(const Json& value, const std::string& path) {
    object(value, path, {"mode", "coarseHz", "refineMarginMs", "spatial"});
    AnalysisSettings r;
    r.mode = named<AnalysisMode>(required(value, path, "mode"), child(path, "mode"),
        {{"DENSE", AnalysisMode::Dense}, {"COARSE_TO_FINE", AnalysisMode::CoarseToFine}});
    if (const auto* v = optional(value, "coarseHz")) r.coarseHz = number(*v, child(path, "coarseHz"));
    if (const auto* v = optional(value, "refineMarginMs")) r.refineMarginMs = integer(*v, child(path, "refineMarginMs"));
    if (r.mode == AnalysisMode::CoarseToFine) {
        if (!r.coarseHz || *r.coarseHz <= 0) fail(child(path, "coarseHz"), "COARSE_TO_FINE requires a positive finite sampling frequency.");
        if (!r.refineMarginMs || *r.refineMarginMs < 0) fail(child(path, "refineMarginMs"), "COARSE_TO_FINE requires a nonnegative integer refinement margin.");
    }
    if (value.contains("spatial")) {
        const auto& v = value.at("spatial"); const auto p = child(path, "spatial");
        object(v, p, {"dense", "coarse", "refine"});
        if (v.contains("dense")) r.dense = spatial(v.at("dense"), child(p, "dense"));
        if (v.contains("coarse")) r.coarse = spatial(v.at("coarse"), child(p, "coarse"));
        if (v.contains("refine")) r.refine = spatial(v.at("refine"), child(p, "refine"));
    }
    return r;
}

TemporalSettings temporal(const Json& value, const std::string& path) {
    object(value, path, {"minHits", "minDurationMs", "maxGapMs", "minMatchDurationMs", "maxMatchDurationMs"});
    TemporalSettings r{integer(required(value, path, "minHits"), child(path, "minHits")),
        integer(required(value, path, "minDurationMs"), child(path, "minDurationMs")),
        integer(required(value, path, "maxGapMs"), child(path, "maxGapMs")), {}, {}};
    if (r.minHits <= 0) fail(child(path, "minHits"), "minHits must be positive.");
    if (r.minDurationMs < 0) fail(child(path, "minDurationMs"), "Duration must be nonnegative.");
    if (r.maxGapMs < 0) fail(child(path, "maxGapMs"), "Gap must be nonnegative.");
    if (const auto* v = optional(value, "minMatchDurationMs")) r.minMatchDurationMs = integer(*v, child(path, "minMatchDurationMs"));
    if (const auto* v = optional(value, "maxMatchDurationMs")) r.maxMatchDurationMs = integer(*v, child(path, "maxMatchDurationMs"));
    if (r.minMatchDurationMs && *r.minMatchDurationMs < 0) fail(child(path, "minMatchDurationMs"), "Duration must be nonnegative.");
    if (r.maxMatchDurationMs && *r.maxMatchDurationMs < 0) fail(child(path, "maxMatchDurationMs"), "Duration must be nonnegative.");
    if (r.minMatchDurationMs && r.maxMatchDurationMs && *r.minMatchDurationMs > *r.maxMatchDurationMs)
        fail(path, "Minimum match duration exceeds maximum.");
    return r;
}

BoundarySettings boundaries(const Json& value, const std::string& path) {
    object(value, path, {"startAnchor", "endAnchor", "startOffsetMs", "endOffsetMs", "preRollMs", "postRollMs"});
    BoundarySettings r;
    const auto parseAnchor = [&](std::string_view key) {
        return named<BoundaryAnchor>(required(value, path, key), child(path, key),
            {{"FIRST_HIT", BoundaryAnchor::FirstHit}, {"LAST_HIT", BoundaryAnchor::LastHit}});
    };
    r.startAnchor = parseAnchor("startAnchor"); r.endAnchor = parseAnchor("endAnchor");
    r.startOffsetMs = integer(required(value, path, "startOffsetMs"), child(path, "startOffsetMs"));
    r.endOffsetMs = integer(required(value, path, "endOffsetMs"), child(path, "endOffsetMs"));
    r.preRollMs = integer(required(value, path, "preRollMs"), child(path, "preRollMs"));
    r.postRollMs = integer(required(value, path, "postRollMs"), child(path, "postRollMs"));
    if (r.preRollMs < 0) fail(child(path, "preRollMs"), "Pre-roll must be nonnegative.");
    if (r.postRollMs < 0) fail(child(path, "postRollMs"), "Post-roll must be nonnegative.");
    return r;
}

TemplateDefinition definition(const Json& value, const std::string& path, const ProfileLimits& limits) {
    object(value, path, {"id", "name", "eventType", "enabled", "image", "assetHash", "referenceFrame", "sourceRoiPx",
        "searchRoiNormalized", "searchAnchor", "referenceActiveSize", "scaleBasis", "method", "preprocess", "threshold",
        "coarseThreshold", "scaleMode", "scales"});
    auto ref = reference(required(value, path, "referenceFrame"), child(path, "referenceFrame"));
    auto roi = pixels(required(value, path, "sourceRoiPx"), child(path, "sourceRoiPx"), ref.displaySize);
    TemplateDefinition r{id<TemplateId>(required(value, path, "id"), child(path, "id")),
        string(required(value, path, "name"), child(path, "name"), true),
        named<EventType>(required(value, path, "eventType"), child(path, "eventType"), {{"START", EventType::Start}, {"END", EventType::End}}),
        boolean(required(value, path, "enabled"), child(path, "enabled")),
        string(required(value, path, "image"), child(path, "image"), true),
        string(required(value, path, "assetHash"), child(path, "assetHash"), true),
        std::move(ref), roi, {}, {}, {}, ScaleBasis::Source,
        named<MatchingMethod>(required(value, path, "method"), child(path, "method"),
            {{"TM_CCOEFF_NORMED", MatchingMethod::CcoeffNormed}, {"TM_CCORR_NORMED", MatchingMethod::CcorrNormed}, {"TM_SQDIFF_NORMED", MatchingMethod::SqdiffNormed}}),
        named<Preprocess>(required(value, path, "preprocess"), child(path, "preprocess"),
            {{"GRAYSCALE", Preprocess::Grayscale}, {"BGR", Preprocess::Bgr}}),
        number(required(value, path, "threshold"), child(path, "threshold")), {},
        named<ScaleMode>(required(value, path, "scaleMode"), child(path, "scaleMode"),
            {{"FIXED", ScaleMode::Fixed}, {"REFERENCE_SIZE", ScaleMode::ReferenceSize}, {"MULTI_SCALE", ScaleMode::MultiScale}}), {1.0}};
    if (const auto status = validateTemplateAssetPath(r.image); const auto* e = errorIf(status)) fail(child(path, "image"), e->message);
    if (r.assetHash.size() != 64 || !std::all_of(r.assetHash.begin(), r.assetHash.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    })) fail(child(path, "assetHash"), "assetHash must be 64 lowercase hexadecimal SHA-256 digits.");
    if (const auto* v = optional(value, "searchRoiNormalized")) r.searchRoiNormalized = normalized(*v, child(path, "searchRoiNormalized"));
    if (const auto* v = optional(value, "searchAnchor")) r.searchAnchor = anchor(*v, child(path, "searchAnchor"));
    if (r.searchRoiNormalized && r.searchAnchor) fail(child(path, "searchAnchor"), "searchAnchor and searchRoiNormalized are mutually exclusive.");
    r.referenceActiveSize = value.contains("referenceActiveSize")
        ? size(value.at("referenceActiveSize"), child(path, "referenceActiveSize")) : r.referenceFrame.displaySize;
    if (value.contains("scaleBasis")) r.scaleBasis = named<ScaleBasis>(value.at("scaleBasis"), child(path, "scaleBasis"),
        {{"SOURCE", ScaleBasis::Source}, {"ACTIVE", ScaleBasis::Active}});
    if (const auto* v = optional(value, "coarseThreshold")) r.coarseThreshold = number(*v, child(path, "coarseThreshold"));
    const double lower = r.method == MatchingMethod::CcoeffNormed ? -1.0 : 0.0;
    if (r.threshold < lower || r.threshold > 1) fail(child(path, "threshold"), "Threshold lies outside this method's score domain.");
    if (r.coarseThreshold) {
        if (*r.coarseThreshold < lower || *r.coarseThreshold > 1) fail(child(path, "coarseThreshold"), "Coarse threshold lies outside this method's score domain.");
        if ((r.method == MatchingMethod::SqdiffNormed && *r.coarseThreshold < r.threshold)
            || (r.method != MatchingMethod::SqdiffNormed && *r.coarseThreshold > r.threshold))
            fail(child(path, "coarseThreshold"), "Coarse threshold must be at least as permissive as the fine threshold.");
    }
    if (!value.contains("scales") && r.scaleMode == ScaleMode::MultiScale) fail(child(path, "scales"), "MULTI_SCALE requires an explicit finite scale set.");
    if (value.contains("scales")) {
        const auto& scales = value.at("scales"); const auto sp = child(path, "scales");
        if (!scales.is_array() || scales.empty()) fail(sp, "Scales must be a nonempty array.");
        if (scales.size() > limits.maxScalesPerTemplate) fail(sp, "Scale count exceeds the configured budget.", ErrorCode::ResourceExhausted);
        if (r.scaleMode != ScaleMode::MultiScale && scales.size() != 1) fail(sp, "FIXED and REFERENCE_SIZE accept only [1.0].");
        r.scales.clear();
        for (std::size_t i = 0; i < scales.size(); ++i) {
            const auto v = number(scales[i], child(sp, std::to_string(i)));
            if (v <= 0) fail(child(sp, std::to_string(i)), "Scale must be positive.");
            if (r.scaleMode != ScaleMode::MultiScale && v != 1) fail(sp, "FIXED and REFERENCE_SIZE accept only [1.0].");
            if (std::find(r.scales.begin(), r.scales.end(), v) == r.scales.end()) r.scales.push_back(v);
        }
    }
    return r;
}

GameProfile decode(const Json& value, const ProfileLimits& limits) {
    object(value, "", {"schemaVersion", "profileId", "revision", "name", "referenceSize", "templates", "activeRegionNormalized", "analysis", "temporal", "boundaries", "extensions"});
    if (integer(required(value, "", "schemaVersion"), "/schemaVersion") != 1)
        fail("/schemaVersion", "Only GameProfile schema version 1 is supported.", ErrorCode::Unsupported);
    if (limits.maxTemplates == 0 || limits.maxScalesPerTemplate == 0)
        fail("", "Profile resource limits must be positive.", ErrorCode::InvalidArgument);
    GameProfile p{id<ProfileId>(required(value, "", "profileId"), "/profileId"),
        id<ProfileRevision>(required(value, "", "revision"), "/revision"),
        string(required(value, "", "name"), "/name"),
        size(required(value, "", "referenceSize"), "/referenceSize"), {}, {},
        analysis(required(value, "", "analysis"), "/analysis"),
        temporal(required(value, "", "temporal"), "/temporal"),
        boundaries(required(value, "", "boundaries"), "/boundaries"), Json::object()};
    if (const auto* v = optional(value, "activeRegionNormalized")) p.activeRegionNormalized = normalized(*v, "/activeRegionNormalized");
    if (value.contains("extensions")) {
        if (!value.at("extensions").is_object()) fail("/extensions", "extensions must be an object.");
        p.extensions = value.at("extensions");
    }
    const std::string root;
    const auto& templates = required(value, root, "templates");
    if (!templates.is_array()) fail("/templates", "templates must be an array.");
    if (templates.size() > limits.maxTemplates) fail("/templates", "Template count exceeds the configured budget.", ErrorCode::ResourceExhausted);
    std::set<std::string> ids;
    p.templates.reserve(templates.size());
    for (std::size_t i = 0; i < templates.size(); ++i) {
        const auto path = child("/templates", std::to_string(i));
        auto t = definition(templates[i], path, limits);
        if (!ids.insert(t.templateId.value()).second) fail(child(path, "id"), "Template IDs must be unique within the profile.");
        p.templates.push_back(std::move(t));
    }
    return p;
}

template<class T> Json nullable(const std::optional<T>& v) { return v ? Json(*v) : Json(nullptr); }
template<class T> Json decimalOrNull(const std::optional<T>& v) { return v ? Json(std::to_string(*v)) : Json(nullptr); }
Json encodeSize(PixelSize v) { return Json{{"width", v.width}, {"height", v.height}}; }
Json encodeRational(Rational v) { return Json{{"num", v.num}, {"den", v.den}}; }
Json encodeRect(const NormalizedRect& v) { return Json::array({v.x, v.y, v.width, v.height}); }

Json encodeFrame(const FrameKey& k, const std::string& path) {
    return Json{{"sourceId", k.sourceId.value()}, {"streamIndex", k.streamIndex}, {"timelineRevision", std::to_string(k.timelineRevision.value)},
        {"displayIndex", decimalOrNull(k.displayIndex)}, {"originalPts", decimalOrNull(k.originalPts)}, {"bestEffortPts", decimalOrNull(k.bestEffortPts)},
        {"timeBase", encodeRational(k.timeBase)}, {"timestampQuality", enumName<TimestampQuality>(k.timestampQuality, child(path, "timestampQuality"),
            {{"ORIGINAL", TimestampQuality::Original}, {"BEST_EFFORT", TimestampQuality::BestEffort}, {"UNAVAILABLE", TimestampQuality::Unavailable}, {"UNRELIABLE", TimestampQuality::Unreliable}})}};
}

Json encodeReference(const ReferenceFrame& r, const std::string& path) {
    const auto& t = r.displayTransform;
    Json tr{{"status", enumName<media::DisplayTransformStatus>(t.status, child(child(path, "displayTransform"), "status"),
        {{"UNSPECIFIED", media::DisplayTransformStatus::Unspecified}, {"IDENTITY", media::DisplayTransformStatus::Identity}, {"REQUIRES_NORMALIZATION", media::DisplayTransformStatus::RequiresNormalization}})},
        {"matrix", nullable(t.matrix)}, {"matrixSource", nullable(t.matrixSource)}, {"rotationDegrees", nullable(t.rotationDegrees)},
        {"rotationTag", nullable(t.rotationTag)}, {"rotationTagSource", nullable(t.rotationTagSource)}, {"rotationTagDegrees", nullable(t.rotationTagDegrees)}};
    Json modified;
    if (const auto* unixTime = std::get_if<media::UnixFileModificationTime>(&r.lastModified))
        modified = Json{{"secondsSince1970", std::to_string(unixTime->secondsSince1970)}, {"nanoseconds", unixTime->nanoseconds}};
    else modified = Json{{"ticks100nsSince1601", std::to_string(std::get<media::WindowsFileModificationTime>(r.lastModified).ticks100nsSince1601)}};
    Json identity{{"kind", enumName<media::FileIdentityKind>(r.identity.kind, child(child(path, "sourceIdentity"), "kind"),
        {{"POSIX_DEVICE_INODE", media::FileIdentityKind::PosixDeviceInode}, {"WINDOWS_VOLUME_FILE_INDEX", media::FileIdentityKind::WindowsVolumeFileIndex}})},
        {"volumeOrDevice", std::to_string(r.identity.volumeOrDevice)}, {"fileIndexOrInode", std::to_string(r.identity.fileIndexOrInode)},
        {"fileSizeBytes", std::to_string(r.fileSizeBytes)}, {"lastModified", std::move(modified)}};
    return Json{{"sourceId", r.frameKey.sourceId.value()}, {"streamIndex", r.frameKey.streamIndex},
        {"timelineRevision", std::to_string(r.frameKey.timelineRevision.value)}, {"sourceIdentity", std::move(identity)},
        {"frameKey", encodeFrame(r.frameKey, child(path, "frameKey"))}, {"displaySize", encodeSize(r.displaySize)},
        {"displayTransform", std::move(tr)}, {"sampleAspectRatio", r.sampleAspectRatio ? encodeRational(*r.sampleAspectRatio) : Json(nullptr)}};
}

Json encodeAnchor(const SearchAnchor& a, const std::string& path) {
    return Json{{"xAnchor", enumName<XAnchor>(a.xAnchor, child(path, "xAnchor"), {{"LEFT", XAnchor::Left}, {"CENTER", XAnchor::Center}, {"RIGHT", XAnchor::Right}})},
        {"yAnchor", enumName<YAnchor>(a.yAnchor, child(path, "yAnchor"), {{"TOP", YAnchor::Top}, {"CENTER", YAnchor::Center}, {"BOTTOM", YAnchor::Bottom}})},
        {"offsetX", a.offsetX}, {"offsetY", a.offsetY}, {"width", a.width}, {"height", a.height},
        {"units", enumName<AnchorUnits>(a.units, child(path, "units"), {{"NORMALIZED", AnchorUnits::Normalized}, {"PIXELS", AnchorUnits::Pixels}})},
        {"region", enumName<AnchorRegion>(a.region, child(path, "region"), {{"SOURCE", AnchorRegion::Source}, {"ACTIVE", AnchorRegion::Active}})}};
}

Json encodeSpatial(const SpatialSettings& s, const std::string& path) {
    return Json{{"mode", enumName<SpatialMode>(s.mode, child(path, "mode"), {{"NATIVE", SpatialMode::Native}, {"MAX_FIT", SpatialMode::MaxFit}})},
        {"maxWidth", nullable(s.maxWidth)}, {"maxHeight", nullable(s.maxHeight)}};
}

Json encode(const GameProfile& p, const ProfileLimits& limits) {
    if (p.templates.size() > limits.maxTemplates) fail("/templates", "Template count exceeds the configured budget.", ErrorCode::ResourceExhausted);
    Json templates = Json::array();
    for (std::size_t i = 0; i < p.templates.size(); ++i) {
        const auto& t = p.templates[i]; const auto path = child("/templates", std::to_string(i));
        if (t.scales.size() > limits.maxScalesPerTemplate) fail(child(path, "scales"), "Scale count exceeds the configured budget.", ErrorCode::ResourceExhausted);
        templates.push_back(Json{{"id", t.templateId.value()}, {"name", t.name},
            {"eventType", enumName<EventType>(t.eventType, child(path, "eventType"), {{"START", EventType::Start}, {"END", EventType::End}})},
            {"enabled", t.enabled}, {"image", t.image}, {"assetHash", t.assetHash}, {"referenceFrame", encodeReference(t.referenceFrame, child(path, "referenceFrame"))},
            {"sourceRoiPx", Json::array({t.sourceRoiPx.x, t.sourceRoiPx.y, t.sourceRoiPx.width, t.sourceRoiPx.height})},
            {"searchRoiNormalized", t.searchRoiNormalized ? encodeRect(*t.searchRoiNormalized) : Json(nullptr)},
            {"searchAnchor", t.searchAnchor ? encodeAnchor(*t.searchAnchor, child(path, "searchAnchor")) : Json(nullptr)},
            {"referenceActiveSize", encodeSize(t.referenceActiveSize)},
            {"scaleBasis", enumName<ScaleBasis>(t.scaleBasis, child(path, "scaleBasis"), {{"SOURCE", ScaleBasis::Source}, {"ACTIVE", ScaleBasis::Active}})},
            {"method", enumName<MatchingMethod>(t.method, child(path, "method"), {{"TM_CCOEFF_NORMED", MatchingMethod::CcoeffNormed}, {"TM_CCORR_NORMED", MatchingMethod::CcorrNormed}, {"TM_SQDIFF_NORMED", MatchingMethod::SqdiffNormed}})},
            {"preprocess", enumName<Preprocess>(t.preprocess, child(path, "preprocess"), {{"GRAYSCALE", Preprocess::Grayscale}, {"BGR", Preprocess::Bgr}})},
            {"threshold", t.threshold}, {"coarseThreshold", nullable(t.coarseThreshold)},
            {"scaleMode", enumName<ScaleMode>(t.scaleMode, child(path, "scaleMode"), {{"FIXED", ScaleMode::Fixed}, {"REFERENCE_SIZE", ScaleMode::ReferenceSize}, {"MULTI_SCALE", ScaleMode::MultiScale}})}, {"scales", t.scales}});
    }
    const auto& a = p.analysis; const auto& t = p.temporal; const auto& b = p.boundaries;
    return Json{{"schemaVersion", 1}, {"profileId", p.profileId.value()}, {"revision", p.revision.value()}, {"name", p.name},
        {"referenceSize", encodeSize(p.referenceSize)}, {"templates", std::move(templates)},
        {"activeRegionNormalized", p.activeRegionNormalized ? encodeRect(*p.activeRegionNormalized) : Json(nullptr)},
        {"analysis", Json{{"mode", enumName<AnalysisMode>(a.mode, "/analysis/mode", {{"DENSE", AnalysisMode::Dense}, {"COARSE_TO_FINE", AnalysisMode::CoarseToFine}})},
            {"coarseHz", nullable(a.coarseHz)}, {"refineMarginMs", nullable(a.refineMarginMs)},
            {"spatial", Json{{"dense", encodeSpatial(a.dense, "/analysis/spatial/dense")}, {"coarse", encodeSpatial(a.coarse, "/analysis/spatial/coarse")}, {"refine", encodeSpatial(a.refine, "/analysis/spatial/refine")}}}}},
        {"temporal", Json{{"minHits", t.minHits}, {"minDurationMs", t.minDurationMs}, {"maxGapMs", t.maxGapMs},
            {"minMatchDurationMs", nullable(t.minMatchDurationMs)}, {"maxMatchDurationMs", nullable(t.maxMatchDurationMs)}}},
        {"boundaries", Json{{"startAnchor", enumName<BoundaryAnchor>(b.startAnchor, "/boundaries/startAnchor", {{"FIRST_HIT", BoundaryAnchor::FirstHit}, {"LAST_HIT", BoundaryAnchor::LastHit}})},
            {"endAnchor", enumName<BoundaryAnchor>(b.endAnchor, "/boundaries/endAnchor", {{"FIRST_HIT", BoundaryAnchor::FirstHit}, {"LAST_HIT", BoundaryAnchor::LastHit}})},
            {"startOffsetMs", b.startOffsetMs}, {"endOffsetMs", b.endOffsetMs}, {"preRollMs", b.preRollMs}, {"postRollMs", b.postRollMs}}},
        {"extensions", p.extensions}};
}

Error allocationFailure() { return makeError(ErrorCode::ResourceExhausted, "Could not allocate GameProfile validation storage."); }

} // namespace

Result<GameProfile> parseGameProfile(std::string_view document, ProfileLimits limits) {
    try {
        auto parsed = parseJsonDocument(document, limits.json);
        if (const auto* error = errorIf(parsed)) return *error;
        return decode(std::get<Json>(parsed), limits);
    } catch (const Failure& error) { return error.error; }
    catch (const std::bad_alloc&) { return allocationFailure(); }
    catch (const Json::exception& e) { return makeError(ErrorCode::InvalidConfig, std::string("Invalid profile JSON: ") + e.what()); }
    catch (const std::length_error&) { return allocationFailure(); }
}

Result<std::string> serializeGameProfile(const GameProfile& profile, ProfileLimits limits) {
    try {
        // extensions is caller-owned DOM and may be arbitrarily deep after a
        // direct typed edit. Inspect it iteratively before encode deep-copies
        // it, otherwise even a rejected document can exhaust the call stack.
        if (!profile.extensions.is_object()) fail("/extensions", "extensions must be an object.");
        auto extensionCheck = canonicalJsonDocument(profile.extensions, limits.json);
        if (const auto* error = errorIf(extensionCheck)) {
            auto located = *error;
            located.fieldPath = "/extensions" + error->fieldPath.value_or("");
            return located;
        }
        auto document = encode(profile, limits);
        // Validate raw DOM first: dump() would silently turn NaN into null.
        auto checked = canonicalJsonDocument(document, limits.json);
        if (const auto* error = errorIf(checked)) return *error;
        const auto normalizedProfile = decode(document, limits);
        return canonicalJsonDocument(encode(normalizedProfile, limits), limits.json);
    } catch (const Failure& error) { return error.error; }
    catch (const std::bad_alloc&) { return allocationFailure(); }
    catch (const Json::exception& e) { return makeError(ErrorCode::InvalidConfig, std::string("Invalid profile value: ") + e.what()); }
    catch (const std::length_error&) { return allocationFailure(); }
}

Status validateGameProfile(const GameProfile& profile, ProfileLimits limits) {
    const auto serialized = serializeGameProfile(profile, limits);
    if (const auto* error = errorIf(serialized)) return *error;
    return success();
}

Result<std::string> profileContentHash(const GameProfile& profile, ProfileLimits limits) {
    try {
        const auto serialized = serializeGameProfile(profile, limits);
        if (const auto* error = errorIf(serialized)) return *error;
        std::unique_ptr<AVSHA, decltype(&av_free)> hash(av_sha_alloc(), &av_free);
        if (!hash) return allocationFailure();
        if (av_sha_init(hash.get(), 256) < 0) return makeError(ErrorCode::InternalError, "SHA-256 initialization failed.");
        const auto& bytes = std::get<std::string>(serialized);
        av_sha_update(hash.get(), reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
        std::array<std::uint8_t, 32> digest{};
        av_sha_final(hash.get(), digest.data());
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        result.reserve(64);
        for (const auto byte : digest) { result += hex[byte >> 4U]; result += hex[byte & 0x0fU]; }
        return result;
    } catch (const std::bad_alloc&) { return allocationFailure(); }
}

} // namespace acgv::profile
