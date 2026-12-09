#pragma once

#include "acgv/core/model.hpp"
#include "acgv/media/timeline.hpp"

#include <variant>

namespace acgv::media {

class FrameIndexStore;

// Resolves the first displayed frame whose reliable start is >= rawMediaTime.
// This is an exact rational ceil lookup, not a containing/nearest-frame query:
// a request before the first start returns that first frame. The request uses
// raw source time; no provisional common origin is added or subtracted.
//
// Requires a complete, nonempty index with no timestamp issues anywhere in its
// accepted sequence. Incomplete/anomalous indices and requests later than the
// last frame start return TimestampUnreliable. A duration hint cannot establish
// a final time or make this lookup return EOF. Invalid time bases and a complete
// empty index return InvalidArgument.
//
// Scans at most the accepted record count, without copying the index or keeping
// a result array. This is a bounded metadata lookup, not accelerated seek; the
// caller keeps the index's single-worker ownership. A returned key still needs
// the normal source-snapshot validation when it is replayed.
[[nodiscard]] Result<FrameKey> frameAtOrAfter(
    const FrameIndexStore& index, Timestamp rawMediaTime);

using FrameBoundary = std::variant<FrameKey, EndOfMedia>;

// Exact ceil among actual frame starts plus the explicitly verified final
// video boundary. Requests in (lastStart, verifiedEnd] return EndOfMedia;
// requests beyond a known end are InvalidArgument, with no silent clamping.
// Unknown final evidence retains TimestampUnreliable. Before-first behavior
// and complete/ordered-index requirements match frameAtOrAfter. Raw source
// time is used without applying any origin. Metadata queries do not reopen
// the source; consuming a saved boundary still requires snapshot/revision
// validation. This is not a frame retrieval or export-eligibility decision.
[[nodiscard]] Result<FrameBoundary> boundaryAtOrAfter(
    const FrameIndexStore& index, Timestamp rawMediaTime);

} // namespace acgv::media
