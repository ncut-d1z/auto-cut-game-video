#include "acgv/vision/matcher.hpp"
#include "score.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

namespace acgv::vision {
namespace {

using profile::MatchingMethod;
using profile::PixelSize;

Error cancelled() {
    return makeError(ErrorCode::Cancelled, "Template matching cancelled.");
}

std::uint64_t area(int w, int h) noexcept {
    return static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h);
}

std::uint64_t positions(const profile::PixelRect& roi, PixelSize pattern) noexcept {
    return area(roi.width - pattern.width + 1, roi.height - pattern.height + 1);
}

Result<MatchStatistics> preflight(const AnalysisInput& input, bool gray, MatchLimits limits) {
    if (!std::isfinite(limits.lowTextureVariance) || limits.lowTextureVariance < 0)
        return makeError(ErrorCode::InvalidArgument, "Invalid texture warning level.");
    const auto roi = input.plan().geometry.analysisSearchRect;
    // Exact sums of 8-bit squares in the CV_64F integral, including their
    // largest prefix. The checked limit also bounds all byte products below.
    constexpr auto maxPixels = (1ULL << 53U) / (255U * 255U);
    const auto pixels = area(roi.width, roi.height);
    if (pixels > maxPixels || roi.width == std::numeric_limits<int>::max() ||
        roi.height == std::numeric_limits<int>::max())
        return makeError(ErrorCode::Unsupported, "Integral image dimensions are not representable.");
    const auto integrals = area(roi.width + 1, roi.height + 1) * 2U * sizeof(double) * (gray ? 1U : 3U);
    const auto base = integrals + (gray ? pixels : 0U);
    MatchStatistics stats;
    for (const auto& candidate : input.plan().candidates) {
        const auto size = candidate.analysisSize;
        const auto count = positions(roi, size);
        const auto bytes = base + (gray ? area(size.width, size.height) : 0U) + count * sizeof(float);
        if (count > limits.maxPositions - stats.positions || bytes > limits.maxWorkspaceBytes)
            return makeError(ErrorCode::ResourceExhausted, "Match positions or matrix budget exceeded.");
        stats.positions += count;
        stats.workspaceBytes = std::max(stats.workspaceBytes, bytes);
    }
    return stats;
}

cv::Mat readOnlyBgr(const BgrRaster& raster) {
    // OpenCV's external-data header requires a mutable pointer. Its sole
    // consumers here are read-only input operations while the owner is alive.
    return cv::Mat(raster.size.height, raster.size.width, CV_8UC3,
        const_cast<std::uint8_t*>(raster.data.get()), static_cast<std::size_t>(raster.stride));
}

cv::Mat preprocess(const cv::Mat& bgr, bool gray) {
    if (!gray) return bgr;
    cv::Mat result;
    cv::cvtColor(bgr, result, cv::COLOR_BGR2GRAY);
    return result;
}

// S and Q are exact integer moments. For a constant 8-bit channel, S/N
// must be an integer m and Q == m*S. This avoids subtracting two nearly
// equal large floating point values to decide whether variance is zero.
bool usableChannel(double sum, double square, double n, bool centered) noexcept {
    if (!centered) return square > 0;
    const auto m = std::floor(sum / n);
    return sum != n * m || square != m * sum;
}

struct TemplateQuality {
    bool usable{};
    double variance{};
};

Result<TemplateQuality> templateQuality(const cv::Mat& image, bool centered, std::stop_token stop) {
    std::array<std::uint64_t, 3> sums{}, squares{};
    const auto channels = static_cast<std::size_t>(image.channels());
    for (int y = 0; y < image.rows; ++y) {
        if (stop.stop_requested()) return cancelled();
        const auto* row = image.ptr<std::uint8_t>(y);
        for (int x = 0; x < image.cols; ++x) {
            for (std::size_t c = 0; c < channels; ++c) {
                const auto v = static_cast<std::uint64_t>(*row++);
                sums[c] += v;
                squares[c] += v * v;
            }
        }
    }
    const auto n = static_cast<double>(image.total());
    TemplateQuality result;
    for (std::size_t c = 0; c < channels; ++c) {
        const auto s = static_cast<double>(sums[c]);
        const auto q = static_cast<double>(squares[c]);
        if (usableChannel(s, q, n, centered)) result.usable = true;
        const auto mean = s / n;
        result.variance += std::max(0.0, q / n - mean * mean);
    }
    result.variance /= static_cast<double>(channels);
    return result;
}

double windowMoment(const cv::Mat& integral, int channel, int x, int y, PixelSize size) {
    const auto* top = integral.ptr<double>(y);
    const auto* bottom = integral.ptr<double>(y + size.height);
    const auto stride = static_cast<std::size_t>(integral.channels());
    const auto left = static_cast<std::size_t>(x) * stride + static_cast<std::size_t>(channel);
    const auto right = left + static_cast<std::size_t>(size.width) * stride;
    return (bottom[right] - top[right]) - (bottom[left] - top[left]);
}

bool usableWindow(const cv::Mat& sums, const cv::Mat& squares, bool centered,
    int x, int y, PixelSize size) {
    const auto count = static_cast<double>(area(size.width, size.height));
    for (int c = 0; c < squares.channels(); ++c) {
        const auto q = windowMoment(squares, c, x, y, size);
        const auto s = centered ? windowMoment(sums, c, x, y, size) : 0.0;
        if (usableChannel(s, q, count, centered)) return true;
    }
    return false;
}

struct Winner {
    double score;
    std::size_t candidate;
    int x;
    int y;
    Interpolation interpolation;
};

Result<FrameDetection> matchCpu(const AnalysisId& id, const AnalysisInput& input,
    MatchLimits limits, std::stop_token stop) {
    if (stop.stop_requested()) return cancelled();
    if (id.value().empty())
        return makeError(ErrorCode::InvalidArgument, "Missing analysis identity.");
    const auto& t = input.definition();
    const auto& plan = input.plan();
    const auto roi = plan.geometry.analysisSearchRect;
    const bool gray = t.preprocess == profile::Preprocess::Grayscale;
    const bool centered = t.method == MatchingMethod::CcoeffNormed;
    const bool minimize = t.method == MatchingMethod::SqdiffNormed;
    const auto method = centered ? cv::TM_CCOEFF_NORMED :
        (minimize ? cv::TM_SQDIFF_NORMED : cv::TM_CCORR_NORMED);
    auto budget = preflight(input, gray, limits);
    if (const auto* error = errorIf(budget)) return *error;
    auto& stats = std::get<MatchStatistics>(budget);

    const cv::Rect crop(roi.x, roi.y, roi.width, roi.height);
    const auto search = preprocess(readOnlyBgr(input.raster())(crop), gray);
    if (stop.stop_requested()) return cancelled();
    cv::Mat sums, squares;
    cv::integral(search, sums, squares, CV_64F, CV_64F);

    std::optional<Winner> winner;
    for (std::size_t k = 0; k < plan.candidates.size(); ++k) {
        auto prepared = input.sampleTemplate(k, stop);
        if (const auto* error = errorIf(prepared)) return *error;
        const auto& sampled = std::get<BgrRaster>(prepared);
        const auto& candidate = plan.candidates[k];
        const auto pattern = preprocess(readOnlyBgr(sampled), gray);
        auto quality = templateQuality(pattern, centered, stop);
        if (const auto* error = errorIf(quality)) return *error;
        const auto& texture = std::get<TemplateQuality>(quality);
        if (texture.variance < limits.lowTextureVariance)
            stats.lowTextureScales.push_back(candidate.scaleIndex);
        if (!texture.usable) {
            stats.degenerateTemplate += positions(roi, sampled.size);
            continue;
        }
        if (stop.stop_requested()) return cancelled();
        cv::Mat response;
        cv::matchTemplate(search, pattern, response, method);
        if (response.type() != CV_32FC1 || response.cols != search.cols - pattern.cols + 1 ||
            response.rows != search.rows - pattern.rows + 1)
            return makeError(ErrorCode::InternalError, "Unexpected OpenCV response layout.");
        for (int y = 0; y < response.rows; ++y) {
            if (stop.stop_requested()) return cancelled();
            const auto* row = response.ptr<float>(y);
            for (int x = 0; x < response.cols; ++x) {
                if (!usableWindow(sums, squares, centered, x, y, sampled.size)) {
                    ++stats.degenerateWindow;
                    continue;
                }
                const auto score = detail::normalizedScore(row[x], t.method);
                if (!score) {
                    ++stats.invalidResponse;
                    continue;
                }
                ++stats.valid;
                // Iteration is in original scale, row, column order. Strict
                // improvement retains the first occurrence of an exact tie.
                if (!winner || (minimize ? *score < winner->score : *score > winner->score))
                    winner = Winner{*score, k, x, y, sampled.interpolation};
            }
        }
    }

    if (stop.stop_requested()) return cancelled();
    if (stats.positions != stats.valid + stats.degenerateTemplate +
        stats.degenerateWindow + stats.invalidResponse)
        return makeError(ErrorCode::InternalError, "Incomplete response coverage.");
    const auto threshold = plan.geometry.phase == Phase::Coarse ?
        t.coarseThreshold.value_or(t.threshold) : t.threshold;
    FrameDetection result{id, input.key(), input.snapshot().contentHash(), input.snapshot().purpose(),
        t.templateId, t.eventType, t.method, t.preprocess, plan.geometry,
        minimize ? ScoreDirection::LowerIsBetter : ScoreDirection::HigherIsBetter,
        threshold, DetectionStatus::InvalidCandidate, {}, std::move(stats), plan.rejected, {}};
    if (!winner) {
        result.diagnostic = "No valid normalized score at any admitted position.";
        return result;
    }
    const auto box = input.mapCandidate(winner->candidate, winner->x, winner->y);
    if (const auto* error = errorIf(box)) return *error;
    result.best = BestMatch{winner->score, plan.candidates[winner->candidate],
        winner->interpolation, std::get<MappedBox>(box)};
    const bool hit = minimize ? winner->score <= threshold : winner->score >= threshold;
    result.status = hit ? DetectionStatus::Hit : DetectionStatus::Miss;
    return result;
}

} // namespace

Result<FrameDetection> OpenCvTemplateMatcher::match(const AnalysisId& id,
    const AnalysisInput& input, MatchLimits limits, std::stop_token stop) const {
    try {
        return matchCpu(id, input, limits, stop);
    } catch (const cv::Exception& e) {
        auto error = makeError(e.code == cv::Error::StsNoMem ?
            ErrorCode::ResourceExhausted : ErrorCode::InternalError, "OpenCV CPU matching failed.");
        error.library = "OpenCV";
        error.libraryCode = e.code;
        return error;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Unable to allocate match workspace.");
    }
}

} // namespace acgv::vision
