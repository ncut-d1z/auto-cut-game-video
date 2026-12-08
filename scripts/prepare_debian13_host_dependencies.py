#!/usr/bin/env python3
"""Prepare pinned Debian headers/libs in a user-owned supplemental build prefix.

This is a developer helper, not a product runtime dependency or Windows setup.
It neither invokes apt install nor writes to system directories. Existing Debian
13 FFmpeg 7.1.5 and OpenCV 4.10 runtime libraries are required; see DEPENDENCIES.md.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import ctypes
import hashlib
import json
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import tempfile
import urllib.request


RUNTIME_VERSIONS = {
    "avformat": (61, 7, 103),
    "avcodec": (61, 19, 101),
    "avutil": (59, 39, 100),
    "swscale": (8, 3, 100),
    "swresample": (5, 3, 100),
}


def digest(path: Path) -> str:
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def fetch_package(package: dict, downloads: Path) -> Path:
    filename = package["url"].rsplit("/", 1)[1]
    destination = downloads / filename
    if destination.exists():
        if destination.stat().st_size != package["size"] or digest(destination) != package["sha256"]:
            raise RuntimeError(f"Existing package cache differs from pinned SHA256: {destination}")
        return destination
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=downloads, prefix=filename + ".", suffix=".part", delete=False) as output:
            temporary = Path(output.name)
            with urllib.request.urlopen(package["url"], timeout=60) as response:
                shutil.copyfileobj(response, output)
        if temporary.stat().st_size != package["size"] or digest(temporary) != package["sha256"]:
            raise RuntimeError(f"Downloaded package failed size/SHA256 verification: {filename}")
        temporary.replace(destination)
        return destination
    finally:
        if temporary is not None and temporary.exists():
            temporary.unlink()


def verify_runtime(system_lib: Path) -> list[dict]:
    observed = []
    for component, version in RUNTIME_VERSIONS.items():
        name = f"lib{component}.so.{'.'.join(map(str, version))}"
        path = system_lib / name
        if not path.is_file():
            raise RuntimeError(f"Required existing host runtime is absent: {path}")
        library = ctypes.CDLL(str(path))
        api_version = getattr(library, f"{component}_version")
        api_version.restype = ctypes.c_uint
        actual = api_version()
        expected = (version[0] << 16) | (version[1] << 8) | version[2]
        if actual != expected:
            raise RuntimeError(f"Host runtime API version differs from the pinned headers: {path}")
        observed.append({"path": str(path), "apiVersion": list(version), "sha256": digest(path)})
    return observed


def prepare(destination: Path, manifest_file: Path) -> None:
    if platform.system() != "Linux" or platform.machine() not in {"x86_64", "amd64"}:
        raise RuntimeError("This supplemental helper is restricted to Debian 13 amd64 hosts.")
    os_release = Path("/etc/os-release").read_text()
    if 'ID=debian' not in os_release or 'VERSION_ID="13"' not in os_release:
        raise RuntimeError("This recipe was defined for Debian 13, not the current distribution.")
    if shutil.which("dpkg-deb") is None:
        raise RuntimeError("dpkg-deb is required to extract packages without installing them.")
    system_lib = Path("/usr/lib/x86_64-linux-gnu")
    runtimes = verify_runtime(system_lib)
    manifest = json.loads(manifest_file.read_text())
    if manifest["schemaVersion"] != 1:
        raise RuntimeError("Unsupported host dependency manifest version.")

    downloads = destination / "downloads"
    prefix = destination / "prefix"
    downloads.mkdir(parents=True, exist_ok=True)
    prefix.mkdir(parents=True, exist_ok=True)
    packages = manifest["packages"]
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as executor:
        archives = list(executor.map(lambda package: fetch_package(package, downloads), packages))
    for package, archive in zip(packages, archives):
        subprocess.run(["dpkg-deb", "--extract", str(archive), str(prefix)], check=True)
        print(f"Verified and extracted {package['name']} {package['version']}", flush=True)

    usr = prefix / "usr"
    lib = usr / "lib/x86_64-linux-gnu"
    # Debian pkg-config files use absolute /usr paths. Only relocate these
    # extracted copies; leave system configuration and upstream CMake unchanged.
    for package_config in (lib / "pkgconfig").glob("*.pc"):
        content = package_config.read_text()
        content = content.replace("prefix=/usr", "prefix=" + str(usr))
        content = content.replace("libdir=/usr/", "libdir=${prefix}/")
        content = content.replace("includedir=/usr/", "includedir=${prefix}/")
        package_config.write_text(content)

    # The five development .so links point at the exact checked host runtimes.
    host_links = []
    for component, version in RUNTIME_VERSIONS.items():
        filename = f"lib{component}.so.{'.'.join(map(str, version))}"
        local = lib / filename
        source = system_lib / filename
        if not local.exists():
            local.symlink_to(source)
        if local.resolve() != source.resolve():
            raise RuntimeError(f"Unexpected existing runtime target: {local}")
        host_links.append({"local": str(local.relative_to(destination)), "host": str(source)})

    # Debian's official OpenCV export lists every built module, even when
    # find_package requests only core/imgproc/imgcodecs. Retain the unmodified
    # export by resolving its remaining files to existing host runtime libraries.
    exports = (lib / "cmake/opencv4/OpenCVModules-release.cmake").read_text()
    referenced = sorted(set(re.findall(r'\$\{_IMPORT_PREFIX\}(/lib/[^"\s]+)', exports)))
    for relative in referenced:
        local = usr / relative.lstrip("/")
        if local.exists():
            continue
        source = Path("/usr") / relative.lstrip("/")
        if not source.is_file():
            raise RuntimeError(f"Official OpenCV export needs an absent host file: {source}")
        local.symlink_to(source)
        host_links.append({"local": str(local.relative_to(destination)), "host": str(source)})

    # This file is sourced explicitly by the developer. It preserves any
    # existing search paths without capturing them into the evidence report.
    quoted_prefix = shlex.quote(str(usr))
    pkg_config = shlex.quote(str(lib / "pkgconfig"))
    environment = (
        "# Supplemental Debian development only; not a Windows toolchain.\n"
        f"export ACGV_HOST_DEPENDENCY_PREFIX={quoted_prefix}\n"
        f'export PKG_CONFIG_PATH={pkg_config}${{PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}}\n'
    )
    (destination / "environment.sh").write_text(environment)
    report = {
        "scope": manifest["scope"],
        "manifestSha256": digest(manifest_file),
        "packageCount": len(packages),
        "prefix": str(usr),
        "hostRuntimeLibraries": runtimes,
        "hostLinksCreatedOrRequired": host_links,
        "openCvConfig": str(lib / "cmake/opencv4"),
        "windowsVcpkgValidation": "NOT_RUN",
    }
    (destination / "prepared.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Prepared supplemental prefix: {usr}")
    print(f"Source environment: . {shlex.quote(str(destination / 'environment.sh'))}")
    print(f"CMake option: -DOpenCV_DIR={shlex.quote(str(lib / 'cmake/opencv4'))}")


def main() -> None:
    repo = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--destination", type=Path, default=repo / "artifacts/host-dependencies")
    arguments = parser.parse_args()
    prepare(arguments.destination.resolve(), Path(__file__).with_name("debian13-host-packages.json"))


if __name__ == "__main__":
    main()
