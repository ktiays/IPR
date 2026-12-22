#!/usr/bin/env python3
"""Downloads the pinned Dawn release the WebGPU backend builds against (Documentation/Backends.md).

Run from the repository root: `python3 Scripts/fetch-dawn.py`. The native package is verified against
its pinned SHA-256 and unpacked into `External/Dawn` (ignored by git); configure CMake with
`-DIPR_WEBGPU=ON`, which finds it there. A different directory can be given as the only argument and
passed to CMake as `-DDawn_DIR=<directory>/lib/cmake/Dawn`.

The browser build uses the same release's Emscripten port (`emdawnwebgpu`), so both targets compile
against one `webgpu.h`. Its package (headers, JavaScript and the port file, no binaries) is fetched
into `External/emdawnwebgpu/emdawnwebgpu_pkg` and verified the same way. The build uses it as a local
port, so compiling never touches the network.

Dawn publishes a release package per platform (https://github.com/google/dawn/releases). To move to a
newer release, update `RELEASE`, `COMMIT` and the digests from the release's asset list
(`gh api repos/google/dawn/releases/tags/<release> -q '.assets[] | "\\(.name) \\(.digest)"'`).
"""
import hashlib
import platform
import shutil
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

RELEASE = "v20261106.204713"
COMMIT = "66f899221d41dbc6d6257350c4b654a9b375c7f2"
# Release packages, by (system, machine): the package's platform name and its SHA-256.
PACKAGES = {
    ("Darwin", "arm64"): ("macos-latest", "29d072e6559d36cf1419cae60c9cddafdae0e4119e9028cf2495eeeb73898e0f"),
    ("Darwin", "x86_64"): ("macos-15-intel", "be43caf4cfbb02595ec018b2b4b3b05c119376d8ec0ce7e539ebb093b03d62bc"),
    ("Linux", "x86_64"): ("ubuntu-latest", "8469022ea89105c33639b1342c81c9adf593ac0b2436f28348edd169e891e5f6"),
    ("Windows", "AMD64"): ("windows-latest", "d9fef7fa3171feab2680be072aaf099a492fdcb3b4b06b51687a61b79a954b5c"),
}
# The release's Emscripten port package and its SHA-256.
BROWSER_PORT = ("emdawnwebgpu_pkg-v20261106.204713.zip", "aea659c70ac6ab280e2d164b849e6e32671cb0c71a76424654f5d63d0681312d")
ROOT = Path(__file__).resolve().parent.parent
STAMP = ".ipr-dawn-release"


def download(url, path, digest):
    print(f"downloading {url}")
    with urllib.request.urlopen(url) as response, path.open("wb") as file:
        shutil.copyfileobj(response, file)
    actual = hashlib.sha256(path.read_bytes()).hexdigest()
    if actual != digest:
        print(f"SHA-256 mismatch for {path.name}: expected {digest}, got {actual}", file=sys.stderr)
        return False
    return True


def fetch_browser_port():
    name, digest = BROWSER_PORT
    destination = ROOT / "External/emdawnwebgpu"
    stamp = destination / STAMP
    if stamp.is_file() and stamp.read_text() == f"{name}\n":
        print(f"the emdawnwebgpu port of {RELEASE} is already in {destination}")
        return True
    with tempfile.TemporaryDirectory() as scratch:
        archive = Path(scratch) / name
        if not download(f"https://github.com/google/dawn/releases/download/{RELEASE}/{name}", archive, digest):
            return False
        unpacked = Path(scratch) / "unpacked"
        with zipfile.ZipFile(archive) as package:
            for member in package.namelist():
                target = (unpacked / member).resolve()
                if unpacked.resolve() not in target.parents:
                    print(f"refusing archive member {member!r}", file=sys.stderr)
                    return False
            package.extractall(unpacked)
        if destination.exists():
            shutil.rmtree(destination)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(unpacked), str(destination))
    stamp.write_text(f"{name}\n")
    print(f"the emdawnwebgpu port of {RELEASE} is in {destination}")
    return True


def main():
    if not fetch_browser_port():
        return 1
    destination = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "External/Dawn"
    key = (platform.system(), platform.machine())
    if key not in PACKAGES:
        print(f"no pinned Dawn package for {key[0]} {key[1]}", file=sys.stderr)
        return 1
    name, digest = PACKAGES[key]
    stamp = f"{RELEASE} {name}\n"
    if (destination / STAMP).is_file() and (destination / STAMP).read_text() == stamp:
        print(f"Dawn {RELEASE} ({name}) is already in {destination}")
        return 0
    package = f"Dawn-{COMMIT}-{name}-Release"
    url = f"https://github.com/google/dawn/releases/download/{RELEASE}/{package}.tar.gz"
    with tempfile.TemporaryDirectory() as scratch:
        archive = Path(scratch) / f"{package}.tar.gz"
        if not download(url, archive, digest):
            return 1
        unpacked = Path(scratch) / "unpacked"
        with tarfile.open(archive) as tar:
            if hasattr(tarfile, "data_filter"):
                tar.extractall(unpacked, filter="data")
            else:
                # Python before 3.12 without the backported filter: refuse members outside the package.
                for member in tar.getmembers():
                    target = (unpacked / member.name).resolve()
                    if unpacked.resolve() not in target.parents or member.issym() or member.islnk() or member.isdev():
                        print(f"refusing archive member {member.name!r}", file=sys.stderr)
                        return 1
                tar.extractall(unpacked)
        if destination.exists():
            shutil.rmtree(destination)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(unpacked / package), str(destination))
    (destination / STAMP).write_text(stamp)
    print(f"Dawn {RELEASE} ({name}) is in {destination}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
