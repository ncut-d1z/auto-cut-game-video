#include "ffmpeg_internal.hpp"

#include <new>

namespace acgv::media {

Result<MediaInfo> probeMedia(const SourceSpec& source, ReaderOptions options, std::stop_token stop) {
    try {
        auto opened = detail::InputSession::open(source, options, stop);
        if (const auto* error = errorIf(opened)) {
            return *error;
        }
        auto session = std::get<std::unique_ptr<detail::InputSession>>(std::move(opened));
        auto information = session->metadata();
        if (const auto status = session->checkState(); errorIf(status) != nullptr) {
            return *errorIf(status);
        }
        return information;
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::ResourceExhausted, "Memory allocation failed while collecting stream metadata.");
    } catch (const std::exception&) {
        return makeError(ErrorCode::InternalError, "Unexpected exception while collecting stream metadata.");
    }
}

} // namespace acgv::media
