// P1-T02 linkage/API smoke only. This is not a media reader or matcher service.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/mathematics.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <opencv2/core.hpp>
#include <opencv2/core/ocl.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <array>
#include <cmath>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void checkFfmpeg() {
    // Resolve symbols from all five required C API libraries at run time.
    const std::array<unsigned, 5> versions{
        avformat_version(), avcodec_version(), avutil_version(),
        swscale_version(), swresample_version()};
    constexpr std::array<unsigned, 5> headerVersions{
        LIBAVFORMAT_VERSION_INT, LIBAVCODEC_VERSION_INT, LIBAVUTIL_VERSION_INT,
        LIBSWSCALE_VERSION_INT, LIBSWRESAMPLE_VERSION_INT};
    constexpr std::array<const char*, 5> names{
        "libavformat", "libavcodec", "libavutil", "libswscale", "libswresample"};
    for (std::size_t index = 0; index < versions.size(); ++index) {
        const auto version = versions[index];
        require(version == headerVersions[index],
                "FFmpeg headers and linked runtime versions differ");
        std::cout << names[index] << '=' << AV_VERSION_MAJOR(version) << '.'
                  << AV_VERSION_MINOR(version) << '.' << AV_VERSION_MICRO(version)
                  << " (headers match runtime)\n";
    }

    const auto releaseFormat = [](AVFormatContext* context) noexcept {
        avformat_free_context(context);
    };
    const auto releasePacket = [](AVPacket* packet) noexcept { av_packet_free(&packet); };
    const auto releaseFrame = [](AVFrame* frame) noexcept { av_frame_free(&frame); };
    const auto releaseResampler = [](SwrContext* context) noexcept { swr_free(&context); };
    const std::unique_ptr<AVFormatContext, decltype(releaseFormat)> format{
        avformat_alloc_context(), releaseFormat};
    const std::unique_ptr<AVPacket, decltype(releasePacket)> packet{
        av_packet_alloc(), releasePacket};
    const std::unique_ptr<AVFrame, decltype(releaseFrame)> frame{
        av_frame_alloc(), releaseFrame};
    const std::unique_ptr<SwrContext, decltype(releaseResampler)> resampler{
        swr_alloc(), releaseResampler};
    require(format && packet && frame && resampler, "FFmpeg allocation failed");
    require(av_rescale_q(90'000, AVRational{1, 90'000}, AVRational{1, 1'000}) == 1'000,
            "FFmpeg exact time-base rescale failed");
    require(av_compare_ts(90'000, AVRational{1, 90'000},
                          1'000, AVRational{1, 1'000}) == 0,
            "FFmpeg time-base comparison failed");
    std::cout << "FFmpeg " << av_version_info() << ": five C API libraries linked\n";
}

void checkOpenCv() {
    require(cv::getVersionString() == CV_VERSION,
            "OpenCV headers and linked runtime versions differ");
    cv::ocl::setUseOpenCL(false);
    cv::setNumThreads(1);
    cv::Mat source(6, 7, CV_8UC1, cv::Scalar{100});
    const cv::Mat pattern = (cv::Mat_<unsigned char>(2, 3) << 1, 7, 3, 5, 2, 9);
    pattern.copyTo(source(cv::Rect{3, 2, pattern.cols, pattern.rows}));
    cv::Mat response;
    cv::matchTemplate(source, pattern, response, cv::TM_SQDIFF_NORMED);
    double best = 0.0;
    cv::Point location;
    cv::minMaxLoc(response, &best, nullptr, &location, nullptr);
    require(location == cv::Point{3, 2} && std::isfinite(best) && std::abs(best) <= 1e-6,
            "OpenCV CPU template smoke failed");

    std::vector<unsigned char> png;
    require(cv::imencode(".png", source, png), "OpenCV PNG encoding unavailable");
    const auto decoded = cv::imdecode(png, cv::IMREAD_UNCHANGED);
    require(!decoded.empty() && decoded.size() == source.size() &&
                decoded.type() == source.type() && cv::norm(decoded, source, cv::NORM_INF) == 0.0,
            "OpenCV in-memory PNG round trip failed");
    std::cout << "OpenCV " << CV_VERSION << ": CPU match and PNG round trip passed\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        const bool printBuildInformation = argc == 2 &&
            std::string_view{argv[1]} == "--build-information";
        if (argc != 1 && !printBuildInformation) {
            std::cerr << "Usage: acgv_dependency_smoke [--build-information]\n";
            return 2;
        }
        checkFfmpeg();
        checkOpenCv();
        if (printBuildInformation) {
            std::cout << "FFmpeg avcodec configuration:\n" << avcodec_configuration()
                      << "\nOpenCV build information:\n" << cv::getBuildInformation() << '\n';
        }
        std::cout << "Dependency smoke passed; full workflow/platform acceptance pending.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Dependency smoke failed: " << error.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Dependency smoke failed with an unknown exception.\n";
        return 1;
    }
}
