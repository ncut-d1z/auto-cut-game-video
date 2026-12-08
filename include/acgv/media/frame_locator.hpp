#pragma once

#include "acgv/core/model.hpp"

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

} // namespace acgv::media
