#include "acgv/vision/sampling.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace acgv::vision {
namespace {

using profile::PixelSize;

Error invalid(const char* reason) {
    return makeError(ErrorCode::InvalidArgument, reason);
}

Error cancelled() {
    return makeError(ErrorCode::Cancelled, "Raster preparation cancelled.");
}

bool sameSize(PixelSize a, PixelSize b) noexcept {
    return a.width == b.width && a.height == b.height;
}

// Positive int32 dimensions guarantee width * height * 3 fits uint64.
std::uint64_t packedBytes(PixelSize size) noexcept {
    return static_cast<std::uint64_t>(size.width) * static_cast<std::uint64_t>(size.height) * 3U;
}

// A source pixel spans "output" ticks and a destination pixel "input"
// ticks. Walk the first partial pixel, whole pixels and the final remainder.
// No floating-point coordinates or intermediate rounded scanlines.
template<class Visitor>
void contributors(int position, int input, int output, Visitor visit) {
    const auto start = static_cast<std::int64_t>(position) * input;
    auto pixel = static_cast<int>(start / output);
    int available = output - static_cast<int>(start % output);
    for (int left = input; left > 0; ++pixel) {
        const auto count = std::min(left, available);
        visit(pixel, static_cast<std::uint64_t>(count));
        left -= count;
        available = output;
    }
}

Status reduceArea(const BgrRaster& source, PixelSize size, std::uint8_t* output,
    std::stop_token stop) {
    const auto [width, height] = source.size;
    const auto area = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
    // Each sum is at most 255 * area. Include headroom for half-up rounding.
    if (area > std::numeric_limits<std::uint64_t>::max() / 256U)
        return makeError(ErrorCode::Unsupported, "Raster exceeds exact area accumulator range.");
    for (int y = 0; y < size.height; ++y) {
        if (stop.stop_requested()) return cancelled();
        for (int x = 0; x < size.width; ++x) {
            std::array<std::uint64_t, 3> sum{};
            contributors(y, height, size.height, [&](int j, std::uint64_t dy) {
                const auto* row = source.data.get() +
                    static_cast<std::size_t>(j) * static_cast<std::size_t>(source.stride);
                contributors(x, width, size.width, [&](int i, std::uint64_t dx) {
                    const auto* bgr = row + i * 3;
                    for (std::size_t c = 0; c < sum.size(); ++c)
                        sum[c] += bgr[c] * dx * dy;
                });
            });
            for (const auto channel : sum)
                *output++ = static_cast<std::uint8_t>((channel + area / 2U) / area);
        }
    }
    return success();
}

Result<BgrRaster> sample(BgrRaster original, PixelSize size, std::stop_token stop) {
    if (stop.stop_requested()) return cancelled();
    if (sameSize(original.size, size)) return original;

    const bool grow = size.width > original.size.width || size.height > original.size.height;
    if (size.width > std::numeric_limits<std::int32_t>::max() / 3 ||
        packedBytes(size) > std::vector<std::uint8_t>{}.max_size())
        return makeError(ErrorCode::ResourceExhausted, "Unrepresentable BGR raster.");
    const auto stride = size.width * 3;
    try {
        auto buffer = std::make_shared<std::vector<std::uint8_t>>(
            static_cast<std::size_t>(packedBytes(size)));
        if (grow) {
            // The input-only Mat view never escapes and never aliases the output.
            const cv::Mat source(original.size.height, original.size.width, CV_8UC3,
                const_cast<std::uint8_t*>(original.data.get()), static_cast<std::size_t>(original.stride));
            cv::Mat target(size.height, size.width, CV_8UC3, buffer->data(), static_cast<std::size_t>(stride));
            cv::resize(source, target, target.size(), 0, 0, cv::INTER_LINEAR);
            if (target.data != buffer->data() || target.step[0] != static_cast<std::size_t>(stride))
                return makeError(ErrorCode::InternalError, "Unexpected resize destination layout.");
        } else {
            const auto result = reduceArea(original, size, buffer->data(), stop);
            if (const auto* error = errorIf(result)) return *error;
        }
        if (stop.stop_requested()) return cancelled();
        return BgrRaster{size, stride, grow ? Interpolation::Linear : Interpolation::Area,
            {buffer, buffer->data()}};
    } catch (const cv::Exception& e) {
        auto failure = makeError(e.code == cv::Error::StsNoMem ?
            ErrorCode::ResourceExhausted : ErrorCode::Unsupported, "OpenCV BGR resize failed.");
        failure.library = "OpenCV";
        failure.libraryCode = e.code;
        return failure;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Unable to allocate resized raster.");
    }
}

} // namespace

AnalysisInput::AnalysisInput(FrameKey key, std::shared_ptr<const profile::ProfileSnapshot> snapshot,
    std::size_t index, TemplateGeometry plan, BgrRaster raster)
    : key_(std::move(key)), snapshot_(std::move(snapshot)), index_(index),
      plan_(std::move(plan)), raster_(std::move(raster)) {}

Result<AnalysisInput> prepareAnalysisInput(const media::BgrFrame& frame,
    std::shared_ptr<const profile::ProfileSnapshot> snapshot, std::size_t templateIndex,
    Phase phase, SamplingLimits limits, std::stop_token stop) {
    if (stop.stop_requested()) return cancelled();
    if (!snapshot || templateIndex >= snapshot->profile().templates.size() ||
        templateIndex >= snapshot->assets().size() || !snapshot->assets()[templateIndex])
        return invalid("Missing profile or template.");
    const auto& game = snapshot->profile();
    const auto& definition = game.templates[templateIndex];
    if (!definition.enabled) return invalid("Disabled template.");
    if ((game.analysis.mode == profile::AnalysisMode::Dense) != (phase == Phase::Dense))
        return invalid("Phase conflicts with the frozen analysis mode.");
    if (const auto status = validateFrameKey(frame.key); const auto* error = errorIf(status))
        return *error;
    if (!frame.pixels || frame.width <= 0 || frame.height <= 0 || frame.stride <= 0 ||
        static_cast<std::int64_t>(frame.width) * 3 > frame.stride)
        return invalid("Invalid BGR dimensions, stride or pixel owner.");
    const auto bytes = static_cast<std::uint64_t>(frame.stride) * static_cast<std::uint64_t>(frame.height);
    if (bytes > frame.pixels->size()) return invalid("Truncated BGR frame.");

    try {
        const PixelSize sourceSize{frame.width, frame.height};
        auto planned = planTemplateGeometry(game, definition, sourceSize, phase,
            frame.formatEpoch, limits.geometry);
        if (const auto* error = errorIf(planned)) return *error;
        auto& plan = std::get<TemplateGeometry>(planned);
        const auto size = plan.geometry.analysisSize;
        const auto frameBytes = sameSize(sourceSize, size) ? bytes : packedBytes(size);
        for (const auto& candidate : plan.candidates) {
            if (frameBytes > limits.maxRasterBytes ||
                packedBytes(candidate.analysisSize) > limits.maxRasterBytes - frameBytes)
                return makeError(ErrorCode::ResourceExhausted, "Frame and template exceed raster budget.");
        }
        // Keep the full-frame sampling origin even when the ROI is offset by
        // a fraction of a destination pixel. Crop only after resampling.
        auto target = sample({sourceSize, frame.stride, Interpolation::Native,
            {frame.pixels, frame.pixels->data()}}, size, stop);
        if (const auto* error = errorIf(target)) return *error;
        return AnalysisInput{frame.key, std::move(snapshot), templateIndex,
            std::move(plan), std::get<BgrRaster>(std::move(target))};
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Unable to allocate analysis input.");
    }
}

Result<BgrRaster> AnalysisInput::sampleTemplate(std::size_t candidate, std::stop_token stop) const {
    if (candidate >= plan_.candidates.size()) return invalid("Invalid candidate index.");
    const auto& asset = snapshot_->assets()[index_];
    return sample({{asset->width(), asset->height()}, asset->stride(), Interpolation::Native,
        {asset, asset->bgrPixels().data()}}, plan_.candidates[candidate].analysisSize, stop);
}

Result<MappedBox> AnalysisInput::mapCandidate(std::size_t candidate,
    std::int32_t x, std::int32_t y) const {
    if (candidate >= plan_.candidates.size()) return invalid("Invalid candidate index.");
    const auto roi = plan_.geometry.analysisSearchRect;
    const auto size = plan_.candidates[candidate].analysisSize;
    if (x < 0 || y < 0 || x > roi.width - size.width || y > roi.height - size.height)
        return invalid("Candidate falls outside the analysis search ROI.");
    const profile::PixelRect box{roi.x + x, roi.y + y, size.width, size.height};
    auto mapped = analysisBBoxToSource(plan_.geometry, box);
    if (const auto* error = errorIf(mapped)) return *error;
    return MappedBox{box, std::get<profile::PixelRect>(mapped)};
}

} // namespace acgv::vision
