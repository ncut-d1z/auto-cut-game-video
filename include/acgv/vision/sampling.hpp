#pragma once

#include "acgv/media/reader.hpp"
#include "acgv/vision/geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stop_token>

namespace acgv::vision {

// Area integrates exact integer overlap weights, rounding half up once per
// output component. Linear uses OpenCV INTER_LINEAR for enlargement.
enum class Interpolation { Native, Area, Linear };

// Read-only BGR8. The aliasing pointer pins the original frame, asset or
// resized allocation. Only size.width * 3 bytes per row are image content.
struct BgrRaster {
    profile::PixelSize size;
    std::int32_t stride;
    Interpolation interpolation;
    std::shared_ptr<const std::uint8_t> data;
};

struct SamplingLimits {
    GeometryLimits geometry;
    // One full analysis raster (including row padding) plus one candidate.
    // The caller budgets decoded inputs, snapshots, retained outputs and
    // OpenCV scratch separately. Never shrink or drop a scale to meet this.
    std::uint64_t maxRasterBytes{256ULL * 1024ULL * 1024ULL};
};

struct MappedBox {
    profile::PixelRect analysis; // full raster, not relative to the search crop
    profile::PixelRect source;   // enclosing half-open source display pixels
};

// One decoded frame, frozen template and phase. A fresh call always replans
// from this frame's actual display dimensions and format epoch.
class AnalysisInput final {
public:
    [[nodiscard]] const FrameKey& key() const noexcept { return key_; }
    [[nodiscard]] const TemplateGeometry& plan() const noexcept { return plan_; }
    [[nodiscard]] const BgrRaster& raster() const noexcept { return raster_; }
    [[nodiscard]] const profile::ProfileSnapshot& snapshot() const noexcept { return *snapshot_; }
    [[nodiscard]] const profile::TemplateDefinition& definition() const noexcept {
        return snapshot_->profile().templates[index_];
    }

    // candidate is an index into plan().candidates, not the original scaleIndex.
    // Process one at a time. Never resize from a previously scaled template.
    [[nodiscard]] Result<BgrRaster> sampleTemplate(std::size_t candidate,
        std::stop_token stop = {}) const;
    // x and y are local to the mapped analysis search ROI.
    [[nodiscard]] Result<MappedBox> mapCandidate(std::size_t candidate,
        std::int32_t x, std::int32_t y) const;

private:
    friend Result<AnalysisInput> prepareAnalysisInput(const media::BgrFrame&,
        std::shared_ptr<const profile::ProfileSnapshot>, std::size_t, Phase,
        SamplingLimits, std::stop_token);
    AnalysisInput(FrameKey, std::shared_ptr<const profile::ProfileSnapshot>,
        std::size_t, TemplateGeometry, BgrRaster);

    FrameKey key_;
    std::shared_ptr<const profile::ProfileSnapshot> snapshot_;
    std::size_t index_;
    TemplateGeometry plan_;
    BgrRaster raster_;
};

[[nodiscard]] Result<AnalysisInput> prepareAnalysisInput(const media::BgrFrame& frame,
    std::shared_ptr<const profile::ProfileSnapshot> snapshot, std::size_t templateIndex,
    Phase phase, SamplingLimits limits = {}, std::stop_token stop = {});

} // namespace acgv::vision
