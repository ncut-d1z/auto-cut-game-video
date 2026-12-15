#pragma once

#include "acgv/core/model.hpp"
#include "acgv/media/probe.hpp"
#include "acgv/profile/json_document.hpp"
#include "acgv/profile/template_asset.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace acgv::profile {

using ProfileRevision = StableId<struct ProfileRevisionTag>;
using TemplateId = StableId<struct TemplateIdTag>;

struct PixelSize { std::int32_t width{}, height{}; };
struct PixelRect { std::int32_t x{}, y{}, width{}, height{}; };
struct NormalizedRect { double x{}, y{}, width{}, height{}; };
enum class EventType { Start, End };
enum class MatchingMethod { CcoeffNormed, CcorrNormed, SqdiffNormed };
enum class Preprocess { Grayscale, Bgr };
enum class ScaleMode { Fixed, ReferenceSize, MultiScale };
enum class ScaleBasis { Source, Active };
enum class XAnchor { Left, Center, Right };
enum class YAnchor { Top, Center, Bottom };
enum class AnchorUnits { Normalized, Pixels };
enum class AnchorRegion { Source, Active };

struct SearchAnchor {
    XAnchor xAnchor{XAnchor::Left};
    YAnchor yAnchor{YAnchor::Top};
    double offsetX{}, offsetY{}, width{}, height{};
    AnchorUnits units{AnchorUnits::Normalized};
    AnchorRegion region{AnchorRegion::Source};
};

struct ReferenceFrame {
    FrameKey frameKey;
    media::FileIdentity identity;
    std::uint64_t fileSizeBytes{};
    media::FileModificationTime lastModified;
    PixelSize displaySize;
    media::DisplayTransformInfo displayTransform;
    std::optional<Rational> sampleAspectRatio;
};

struct TemplateDefinition {
    TemplateId templateId;
    std::string name;
    EventType eventType{EventType::Start};
    bool enabled{true};
    std::string image;
    std::string assetHash;
    ReferenceFrame referenceFrame;
    PixelRect sourceRoiPx;
    std::optional<NormalizedRect> searchRoiNormalized;
    std::optional<SearchAnchor> searchAnchor;
    PixelSize referenceActiveSize;
    ScaleBasis scaleBasis{ScaleBasis::Source};
    MatchingMethod method{MatchingMethod::CcoeffNormed};
    Preprocess preprocess{Preprocess::Grayscale};
    double threshold{};
    std::optional<double> coarseThreshold;
    ScaleMode scaleMode{ScaleMode::Fixed};
    std::vector<double> scales{1.0};
};

enum class AnalysisMode { Dense, CoarseToFine };
enum class SpatialMode { Native, MaxFit };
struct SpatialSettings {
    SpatialMode mode{SpatialMode::Native};
    std::optional<std::int32_t> maxWidth, maxHeight;
};
struct AnalysisSettings {
    AnalysisMode mode{AnalysisMode::Dense};
    std::optional<double> coarseHz;
    std::optional<std::int64_t> refineMarginMs;
    SpatialSettings dense, coarse, refine;
};
struct TemporalSettings {
    std::int64_t minHits{}, minDurationMs{}, maxGapMs{};
    std::optional<std::int64_t> minMatchDurationMs, maxMatchDurationMs;
};
enum class BoundaryAnchor { FirstHit, LastHit };
struct BoundarySettings {
    BoundaryAnchor startAnchor{BoundaryAnchor::FirstHit};
    std::int64_t startOffsetMs{};
    BoundaryAnchor endAnchor{BoundaryAnchor::FirstHit};
    std::int64_t endOffsetMs{}, preRollMs{}, postRollMs{};
};
struct GameProfile {
    ProfileId profileId;
    ProfileRevision revision;
    std::string name;
    PixelSize referenceSize;
    std::vector<TemplateDefinition> templates;
    std::optional<NormalizedRect> activeRegionNormalized;
    AnalysisSettings analysis;
    TemporalSettings temporal;
    BoundarySettings boundaries;
    Json extensions = Json::object();
};

struct ProfileLimits {
    JsonLimits json;
    std::size_t maxTemplates{256};
    std::size_t maxScalesPerTemplate{256};
};

// Drafts may have no enabled START/END. Invalid fields remain errors.
[[nodiscard]] Result<GameProfile> parseGameProfile(std::string_view document,
    ProfileLimits limits = {});
[[nodiscard]] Status validateGameProfile(const GameProfile&, ProfileLimits limits = {});
[[nodiscard]] Result<std::string> serializeGameProfile(const GameProfile&,
    ProfileLimits limits = {});
// SHA-256 of the UTF-8 bytes returned by serializeGameProfile (canonical v1).
[[nodiscard]] Result<std::string> profileContentHash(const GameProfile&,
    ProfileLimits limits = {});

struct ProfileReadiness {
    std::size_t enabledStarts{}, enabledEnds{};
    [[nodiscard]] bool hasRequiredEvents() const noexcept {
        return enabledStarts != 0 && enabledEnds != 0;
    }
};
[[nodiscard]] ProfileReadiness inspectProfileReadiness(const GameProfile&) noexcept;

struct SnapshotLimits {
    ProfileLimits profile;
    AssetLimits asset;
    std::uint64_t maxTotalEncodedBytes{64ULL * 1024ULL * 1024ULL};
    // Controlled raster peak: prior retained BGR plus the current native/BGR
    // decode or BGR/GRAY preprocessing. Fixed inflate scratch and third-party
    // allocator/library overhead are separate, not a process RSS guarantee.
    std::uint64_t maxTotalPixelBytes{128ULL * 1024ULL * 1024ULL};
};

// Purpose is runtime provenance. It does not change canonical profile bytes.
enum class SnapshotPurpose { Automatic, Trial };

class ProfileSnapshot final {
public:
    [[nodiscard]] SnapshotPurpose purpose() const noexcept { return purpose_; }
    [[nodiscard]] const GameProfile& profile() const noexcept { return profile_; }
    [[nodiscard]] const std::string& contentHash() const noexcept { return hash_; }
    // Same order as profile().templates, including disabled templates.
    [[nodiscard]] std::span<const std::shared_ptr<const TemplateAsset>> assets() const noexcept {
        return assets_;
    }
private:
    ProfileSnapshot(SnapshotPurpose, GameProfile, std::string,
        std::vector<std::shared_ptr<const TemplateAsset>>);
    friend Result<std::shared_ptr<const ProfileSnapshot>> freezeProfile(
        const GameProfile&, const std::filesystem::path&, SnapshotLimits, std::stop_token);
    friend Result<std::shared_ptr<const ProfileSnapshot>> freezeTrialProfile(
        const GameProfile&, const std::filesystem::path&, SnapshotLimits, std::stop_token);
    static Result<std::shared_ptr<const ProfileSnapshot>> create(SnapshotPurpose,
        const GameProfile&, const std::filesystem::path&, SnapshotLimits, std::stop_token);
    SnapshotPurpose purpose_;
    GameProfile profile_;
    std::string hash_;
    std::vector<std::shared_ptr<const TemplateAsset>> assets_;
};

// Freezes a deep configuration copy and verified immutable PNG assets. Requires
// enabled START/END and rejects exact method-dependent zero denominators. This
// does not certify target ROI/scales, matching, or the later analysis pipeline.
[[nodiscard]] Result<std::shared_ptr<const ProfileSnapshot>> freezeProfile(
    const GameProfile&, const std::filesystem::path& assetsRoot,
    SnapshotLimits limits = {}, std::stop_token stop = {});

// A draft needs one enabled template. Check every asset as usual, but let
// the CPU matcher report per-scale degeneracy and low texture to the editor.
// This snapshot cannot be submitted to the automatic frame service.
[[nodiscard]] Result<std::shared_ptr<const ProfileSnapshot>> freezeTrialProfile(
    const GameProfile&, const std::filesystem::path& assetsRoot,
    SnapshotLimits limits = {}, std::stop_token stop = {});

[[nodiscard]] Result<GameProfile> copyProfile(const GameProfile&, ProfileId newId,
    ProfileRevision newRevision, std::string newName, ProfileLimits limits = {});
// Value-level optimistic revision check; persistence transactions belong to P6.
[[nodiscard]] Result<GameProfile> reviseProfile(const GameProfile& current,
    const GameProfile& replacement, const ProfileRevision& expectedRevision,
    ProfileRevision newRevision, ProfileLimits limits = {});

} // namespace acgv::profile
