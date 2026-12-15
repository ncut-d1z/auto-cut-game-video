#include "acgv/profile/profile.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <utility>

namespace acgv::profile {
namespace {

Error failure(ErrorCode code, std::string message, std::string field = {}) {
    auto error = makeError(code, std::move(message));
    error.fieldPath = std::move(field);
    return error;
}

std::string templateField(std::size_t index, std::string_view field) {
    return "/templates/" + std::to_string(index) + "/" + std::string{field};
}

Error assetError(Error error, std::size_t index) {
    // Loading limits/root are API arguments, not persisted template fields.
    // Point those failures at the asset reference responsible for the load.
    auto field = error.fieldPath.value_or("image");
    if (field != "assetHash" && field != "sourceRoiPx") field = "image";
    error.fieldPath = templateField(index, field);
    return error;
}

Error cancelled(std::string field = {}) {
    return failure(ErrorCode::Cancelled, "Profile snapshot creation cancelled.", std::move(field));
}

Result<GameProfile> normalizedCopy(const GameProfile& profile, ProfileLimits limits) {
    auto serialized = serializeGameProfile(profile, limits);
    if (const auto* error = errorIf(serialized)) return *error;
    return parseGameProfile(std::get<std::string>(serialized), limits);
}

Status validateEnabledPixels(const TemplateDefinition& definition, const TemplateAsset& asset,
                            std::size_t index, std::stop_token stop) {
    if (!definition.enabled) return success();
    if (stop.stop_requested()) return cancelled(templateField(index, "image"));
    try {
        const auto bytes = asset.bgrPixels();
        const std::uint8_t* pixels = bytes.data();
        auto stride = static_cast<std::size_t>(asset.stride());
        int channels = 3;
        cv::Mat gray;
        if (definition.preprocess == Preprocess::Grayscale) {
            // OpenCV's Mat header needs a non-const data pointer. This scoped
            // input view is never written or exposed; cvtColor owns its output.
            // The loader has already released its native raster. Retained BGR
            // plus this gray output needs four bytes/pixel, covered by the
            // minimum native-plus-BGR admission budget for every accepted PNG.
            const cv::Mat input{asset.height(), asset.width(), CV_8UC3,
                const_cast<std::uint8_t*>(bytes.data()), stride};
            cv::cvtColor(input, gray, cv::COLOR_BGR2GRAY);
            pixels = gray.ptr<std::uint8_t>();
            stride = gray.step[0];
            channels = 1;
        } else if (definition.preprocess != Preprocess::Bgr) {
            return failure(ErrorCode::InvalidConfig, "Unknown template preprocessing mode.", templateField(index, "preprocess"));
        }
        if (stop.stop_requested()) return cancelled(templateField(index, "image"));
        if (definition.method != MatchingMethod::CcoeffNormed
            && definition.method != MatchingMethod::CcorrNormed
            && definition.method != MatchingMethod::SqdiffNormed)
            return failure(ErrorCode::InvalidConfig, "Unknown template matching method.", templateField(index, "method"));

        const bool centered = definition.method == MatchingMethod::CcoeffNormed;
        bool usable = false;
        for (std::int32_t row = 0; row < asset.height() && !usable; ++row) {
            if (stop.stop_requested()) return cancelled(templateField(index, "image"));
            const auto* source = pixels + static_cast<std::size_t>(row) * stride;
            for (std::int32_t column = 0; column < asset.width() && !usable; ++column) {
                for (int channel = 0; channel < channels; ++channel) {
                    const auto value = source[static_cast<std::size_t>(column) * static_cast<std::size_t>(channels)
                        + static_cast<std::size_t>(channel)];
                    // CCOEFF subtracts a separate spatial mean per channel.
                    // CCORR/SQDIFF require nonzero raw template energy.
                    if (centered ? value != pixels[channel] : value != 0) {
                        usable = true;
                        break;
                    }
                }
            }
        }
        if (!usable) return failure(ErrorCode::InvalidConfig,
            centered ? "Enabled template has exactly zero spatial variance after preprocessing."
                     : "Enabled template has exactly zero energy after preprocessing.",
            templateField(index, "image"));
        return success();
    } catch (const cv::Exception& error) {
        return failure(error.code == cv::Error::StsNoMem ? ErrorCode::ResourceExhausted : ErrorCode::DecodeError,
            std::string{"Template preprocessing failed: "} + error.what(), templateField(index, "preprocess"));
    }
}

} // namespace

ProfileReadiness inspectProfileReadiness(const GameProfile& profile) noexcept {
    ProfileReadiness result;
    for (const auto& definition : profile.templates) {
        if (!definition.enabled) continue;
        if (definition.eventType == EventType::Start) ++result.enabledStarts;
        else if (definition.eventType == EventType::End) ++result.enabledEnds;
    }
    return result;
}

ProfileSnapshot::ProfileSnapshot(SnapshotPurpose purpose, GameProfile profile, std::string hash,
    std::vector<std::shared_ptr<const TemplateAsset>> assets)
    : purpose_(purpose), profile_(std::move(profile)), hash_(std::move(hash)), assets_(std::move(assets)) {}

Result<std::shared_ptr<const ProfileSnapshot>> freezeProfile(const GameProfile& profile,
    const std::filesystem::path& assetsRoot, SnapshotLimits limits, std::stop_token stop) {
    return ProfileSnapshot::create(SnapshotPurpose::Automatic, profile, assetsRoot, limits, stop);
}

Result<std::shared_ptr<const ProfileSnapshot>> freezeTrialProfile(const GameProfile& profile,
    const std::filesystem::path& assetsRoot, SnapshotLimits limits, std::stop_token stop) {
    return ProfileSnapshot::create(SnapshotPurpose::Trial, profile, assetsRoot, limits, stop);
}

Result<std::shared_ptr<const ProfileSnapshot>> ProfileSnapshot::create(SnapshotPurpose purpose,
    const GameProfile& profile, const std::filesystem::path& assetsRoot,
    SnapshotLimits limits, std::stop_token stop) {
    try {
        if (stop.stop_requested()) return cancelled();
        // Validation/serialization normalizes such values as duplicate scales
        // and negative zero. Freeze that same canonical model, so callers see
        // the exact effective configuration represented by contentHash().
        auto normalized = normalizedCopy(profile, limits.profile);
        if (const auto* error = errorIf(normalized)) return *error;
        auto frozen = std::get<GameProfile>(std::move(normalized));
        const auto ready = inspectProfileReadiness(frozen);
        if (purpose == SnapshotPurpose::Trial && ready.enabledStarts == 0 && ready.enabledEnds == 0)
            return failure(ErrorCode::InvalidConfig, "Trial matching requires an enabled template.", "/templates");
        if (purpose == SnapshotPurpose::Automatic && !ready.hasRequiredEvents())
            return failure(ErrorCode::InvalidConfig, "Automatic analysis requires at least one enabled START and END template.", "/templates");
        if (limits.maxTotalEncodedBytes == 0)
            return failure(ErrorCode::InvalidArgument, "Total encoded asset budget must be positive.", "/limits/maxTotalEncodedBytes");
        if (limits.maxTotalPixelBytes == 0)
            return failure(ErrorCode::InvalidArgument, "Total controlled raster budget must be positive.", "/limits/maxTotalPixelBytes");
        if (limits.asset.maxEncodedBytes == 0 || limits.asset.maxPixels == 0
            || limits.asset.maxDecodedBytes == 0 || limits.asset.maxPathComponents == 0)
            return failure(ErrorCode::InvalidArgument, "Per-asset loading budgets must be positive.", "/limits/asset");

        auto hashResult = profileContentHash(frozen, limits.profile);
        if (const auto* error = errorIf(hashResult)) return *error;
        auto hash = std::get<std::string>(std::move(hashResult));
        std::vector<std::shared_ptr<const TemplateAsset>> assets;
        assets.reserve(frozen.templates.size());
        std::uint64_t totalEncoded{}, retainedPixels{};
        for (std::size_t index = 0; index < frozen.templates.size(); ++index) {
            if (stop.stop_requested()) return cancelled(templateField(index, "image"));
            const auto& definition = frozen.templates[index];
            const auto remainingEncoded = limits.maxTotalEncodedBytes - totalEncoded;
            const auto remainingPixels = limits.maxTotalPixelBytes - retainedPixels;
            if (remainingEncoded == 0 || remainingPixels == 0)
                return failure(ErrorCode::ResourceExhausted, "Profile assets exhaust the configured aggregate loading budget.", templateField(index, "image"));
            auto assetLimits = limits.asset;
            assetLimits.maxEncodedBytes = std::min(assetLimits.maxEncodedBytes, remainingEncoded);
            assetLimits.maxDecodedBytes = std::min(assetLimits.maxDecodedBytes, remainingPixels);
            const auto declaredPixels = static_cast<std::uint64_t>(definition.sourceRoiPx.width)
                * static_cast<std::uint64_t>(definition.sourceRoiPx.height);
            // All admitted PNGs need at least one native byte and three BGR
            // bytes per pixel. The PNG header supplies the exact native cost.
            if (declaredPixels > assetLimits.maxPixels || declaredPixels > assetLimits.maxDecodedBytes / 4U)
                return failure(ErrorCode::ResourceExhausted, "Template source dimensions exceed the remaining controlled raster budget.", templateField(index, "sourceRoiPx"));
            auto loaded = loadTemplateAsset({assetsRoot, definition.image, definition.assetHash,
                definition.sourceRoiPx.width, definition.sourceRoiPx.height}, assetLimits, stop);
            if (const auto* error = errorIf(loaded)) return assetError(*error, index);
            auto asset = std::get<std::shared_ptr<const TemplateAsset>>(std::move(loaded));
            const auto encodedBytes = asset->encodedBytes();
            const auto pixelBytes = static_cast<std::uint64_t>(asset->bgrPixels().size());
            if (encodedBytes > remainingEncoded || pixelBytes > remainingPixels)
                return failure(ErrorCode::ResourceExhausted, "Profile assets exceed the configured aggregate loading budget.", templateField(index, "image"));
            if (purpose == SnapshotPurpose::Automatic) {
                const auto pixelValidity = validateEnabledPixels(definition, *asset, index, stop);
                if (const auto* error = errorIf(pixelValidity)) return *error;
            }
            // No cache shortcut: each reference independently verifies its
            // dimensions/hash and consumes both declared aggregate budgets.
            totalEncoded += encodedBytes;
            retainedPixels += pixelBytes;
            assets.push_back(std::move(asset));
        }
        if (stop.stop_requested()) return cancelled();
        return std::shared_ptr<const ProfileSnapshot>{new const ProfileSnapshot{
            purpose, std::move(frozen), std::move(hash), std::move(assets)}};
    } catch (const std::bad_alloc&) {
        return failure(ErrorCode::ResourceExhausted, "Profile snapshot allocation failed.");
    } catch (const cv::Exception& error) {
        return failure(error.code == cv::Error::StsNoMem ? ErrorCode::ResourceExhausted : ErrorCode::DecodeError,
            std::string{"Profile snapshot preprocessing failed: "} + error.what(), "/templates");
    }
}

Result<GameProfile> copyProfile(const GameProfile& original, ProfileId newId,
    ProfileRevision newRevision, std::string newName, ProfileLimits limits) {
    try {
        const auto valid = validateGameProfile(original, limits);
        if (const auto* error = errorIf(valid)) return *error;
        if (newId == original.profileId)
            return failure(ErrorCode::InvalidArgument, "A profile copy requires a different stable profile ID.", "/profileId");
        GameProfile result = original;
        result.profileId = std::move(newId);
        result.revision = std::move(newRevision);
        result.name = std::move(newName);
        return normalizedCopy(result, limits);
    } catch (const std::bad_alloc&) {
        return failure(ErrorCode::ResourceExhausted, "Profile copy allocation failed.");
    }
}

Result<GameProfile> reviseProfile(const GameProfile& current, const GameProfile& replacement,
    const ProfileRevision& expectedRevision, ProfileRevision newRevision, ProfileLimits limits) {
    try {
        const auto valid = validateGameProfile(current, limits);
        if (const auto* error = errorIf(valid)) return *error;
        if (replacement.profileId != current.profileId)
            return failure(ErrorCode::Conflict, "A profile revision must retain the current stable profile ID.", "/profileId");
        if (replacement.revision != current.revision || expectedRevision != current.revision || newRevision == current.revision)
            return failure(ErrorCode::Conflict, "Profile revision is stale or does not create a new revision.", "/revision");
        // Validate the replacement's extension DOM before any recursive value
        // copy: callers can construct an over-depth typed JSON object directly.
        auto normalized = normalizedCopy(replacement, limits);
        if (const auto* error = errorIf(normalized)) return *error;
        auto result = std::get<GameProfile>(std::move(normalized));
        result.revision = std::move(newRevision);
        return normalizedCopy(result, limits);
    } catch (const std::bad_alloc&) {
        return failure(ErrorCode::ResourceExhausted, "Profile revision allocation failed.");
    }
}

} // namespace acgv::profile
