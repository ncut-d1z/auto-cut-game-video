#pragma once

#include "acgv/media/probe.hpp"

#include <stop_token>
#include <string>

namespace acgv::media {

// Hash exactly the bytes of a previously captured native ordinary-file
// snapshot. Reuses the production read-only local-file opening rules and
// checks both the opened handle and the path against identity, size and mtime
// before reading, after each bounded 64 KiB read, and before returning.
// Cancellation and an unverifiable/changed snapshot return an error, never a
// partial digest. The initial fileSize bounds the total read even if a writer
// grows the file. The result is a lowercase 64-character SHA-256 digest.
// Native snapshot checks do not lock out POSIX writers or prove that a writer
// did not change and restore bytes and metadata between the checks.
[[nodiscard]] Result<std::string> sha256SourceSnapshot(const MediaInfo& expected,
    std::stop_token stop = {});

} // namespace acgv::media
