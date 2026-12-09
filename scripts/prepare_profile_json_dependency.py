#!/usr/bin/env python3
"""Prepare the pinned upstream nlohmann/json single header and MIT license.

This is a developer helper, not a product runtime dependency. It only creates
files in the selected output directory, never installs system packages, and
never replaces an existing file with different bytes. For offline preparation,
provide the official header and license with --header-file and --license-file.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys
import urllib.request


VERSION = "3.12.0"
VCPKG_BASELINE = "a06f181f28277b10436c3d239af078d6d0c1bc32"
FILES = (
    {
        "name": "header",
        "path": "include/nlohmann/json.hpp",
        "url": f"https://raw.githubusercontent.com/nlohmann/json/v{VERSION}/single_include/nlohmann/json.hpp",
        "size": 953436,
        "sha256": "aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63",
    },
    {
        "name": "license",
        "path": "LICENSE.MIT",
        "url": f"https://raw.githubusercontent.com/nlohmann/json/v{VERSION}/LICENSE.MIT",
        "size": 1076,
        "sha256": "46a65cffd1ea955132d95a8dd921640714a8d6b537d2e4e482d31145ae95b603",
    },
)


def verify(data: bytes, entry: dict, origin: str) -> bytes:
    if len(data) != entry["size"] or hashlib.sha256(data).hexdigest() != entry["sha256"]:
        raise RuntimeError(f"Pinned size/SHA-256 verification failed: {origin}")
    return data


def read_file(path: Path, entry: dict) -> bytes:
    with path.open("rb") as handle:
        return verify(handle.read(entry["size"] + 1), entry, str(path))


def source_bytes(entry: dict, source: Path | None, destination: Path) -> bytes:
    # Check an existing destination before contacting the network or preparing
    # any other files; a stale or modified dependency must be investigated.
    existing = read_file(destination, entry) if destination.exists() else None
    if source is not None:
        return read_file(source, entry)
    if existing is not None:
        return existing
    with urllib.request.urlopen(entry["url"], timeout=30) as response:
        return verify(response.read(entry["size"] + 1), entry, entry["url"])


def install_file(path: Path, data: bytes) -> None:
    if path.exists():
        if path.read_bytes() != data:
            raise RuntimeError(f"Refusing to overwrite an existing different file: {path}")
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with path.open("xb") as handle:
            handle.write(data)
    except FileExistsError:
        # A concurrent preparer may have created exactly the same pinned file.
        if path.read_bytes() != data:
            raise RuntimeError(f"Refusing to overwrite an existing different file: {path}")


def prepare(output: Path, header: Path | None, license_file: Path | None) -> None:
    sources = (header, license_file)
    payloads = [source_bytes(entry, source, output / entry["path"])
                for entry, source in zip(FILES, sources)]
    manifest = {
        "schemaVersion": 1,
        "name": "nlohmann-json",
        "version": VERSION,
        "license": "MIT",
        "vcpkgBaseline": VCPKG_BASELINE,
        "vcpkgPortVersion": 2,
        "release": f"https://github.com/nlohmann/json/releases/tag/v{VERSION}",
        "vcpkgPortManifest": f"https://github.com/microsoft/vcpkg/blob/{VCPKG_BASELINE}/ports/nlohmann-json/vcpkg.json",
        "files": list(FILES),
    }
    manifest_bytes = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
    manifest_path = output / "prepared.json"
    if manifest_path.exists() and manifest_path.read_bytes() != manifest_bytes:
        raise RuntimeError(f"Refusing to overwrite an existing different manifest: {manifest_path}")
    # Both source hashes and every existing target are checked before writing.
    for entry, data in zip(FILES, payloads):
        install_file(output / entry["path"], data)
    install_file(manifest_path, manifest_bytes)
    print(f"Prepared nlohmann/json {VERSION} (MIT): {output}")
    print(f"Verified header SHA-256: {FILES[0]['sha256']}")
    print(f"CMake option: -DACGV_JSON_INCLUDE_DIR={output / 'include'}")


def main() -> int:
    repo = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path,
                        default=repo / f"artifacts/host-dependencies/nlohmann-json-{VERSION}")
    parser.add_argument("--header-file", type=Path, help="Previously downloaded official v3.12.0 single header.")
    parser.add_argument("--license-file", type=Path, help="Previously downloaded official v3.12.0 MIT license.")
    args = parser.parse_args()
    if (args.header_file is None) != (args.license_file is None):
        parser.error("--header-file and --license-file must be supplied together for offline preparation.")
    try:
        prepare(args.output_dir.resolve(), args.header_file, args.license_file)
    except (OSError, RuntimeError) as error:
        print(f"Unable to prepare pinned JSON dependency: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
