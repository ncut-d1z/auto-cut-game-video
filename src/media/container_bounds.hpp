#pragma once

#include "acgv/core/result.hpp"

#include <cstdint>
#include <cstdio>
#include <stop_token>

namespace acgv::media::detail {

enum class ContainerKind { IsoBmff, MatroskaWebM };

// Limits work on files containing large numbers of tiny declared elements.
// This includes MP4 boxes, inspected EBML elements, and Block/SimpleBlock headers.
// Finite Segments are visited twice to resolve Tracks even if they follow Clusters.
// Hitting any of these fixed work/storage limits is ResourceExhausted.
inline constexpr std::uint64_t kMaxContainerHeaderChecks = 1'048'576;
inline constexpr std::uint64_t kMaxContainerLacingHeaderBytes = 1'048'576;
inline constexpr std::uint64_t kMaxContainerTrackNumbers = 4'096;
// Number of stored byte positions compared across recurring Tracks elements;
// each position reads one byte from each copy. No full element is allocated.
inline constexpr std::uint64_t kMaxContainerRecurringCompareBytes = 64ULL * 1024ULL * 1024ULL;

struct ContainerBoundsReport {
    ContainerKind kind;
    std::uint64_t inspectedHeaders;
    bool unknownSizeEncountered;
    // Only the declared-boundary scan reached physical EOF. This is never a
    // claim that payloads/codecs, nested structures, or the timeline are intact.
    bool reachedPhysicalEof;
};

// Internal preflight for an already identified supported container. Borrows a
// read-only, seekable ordinary file; the caller must serialize access and check
// its source identity before/after this call. No AVIO state is accessed.
//
// ISO BMFF: validates top-level box extents (32/64-bit sizes, size 0, UUID header).
// Matroska/WebM: validates EBML header/root extents and the finite Segment,
// Tracks/TrackEntry, Cluster, and BlockGroup boundaries used by this preflight.
// Block/SimpleBlock track VINTs, reserved flags, and lacing length arithmetic are
// checked. Block track references are checked against a complete Tracks element
// when available. Identically recurring Tracks reuse the first inventory after
// bounded byte comparison of their complete stored elements. Codec payloads,
// CRC values, and other nested structures are not interpreted.
// Unknown-size Segment/Cluster or an unknown-size unrecognized Segment child
// stops further EBML scanning and is reported as unknown. Earlier finite Clusters
// are still checked. MP4 size 0 consumes the remaining physical bytes and is also
// marked open-ended. A finite extent beyond its parent/file boundary is DecodeError.
//
// Restores the original stdio logical position on success/error/cancellation;
// restoration failure is IoError. FILE EOF indicators may be cleared by seeking.
[[nodiscard]] Result<ContainerBoundsReport> validateDeclaredContainerBounds(
    std::FILE* borrowedFile, std::uint64_t physicalSize, ContainerKind kind,
    std::stop_token stop = {});

} // namespace acgv::media::detail
