#!/usr/bin/env python3
"""Installs the pinned Emscripten SDK the browser build uses into `External/emsdk` (ignored by git).

Run from the repository root: `python3 Scripts/fetch-emsdk.py`. Then build for the browser with
`python3 Scripts/build-browser.py` (Documentation/Backends.md).

The SDK stays inside the project: it is activated without `--permanent` or `--system`, so nothing in the
shell profile, the home directory or the system changes, and its configuration (`External/emsdk/.emscripten`)
is found through `EM_CONFIG`, which `Scripts/build-browser.py` sets. The SDK brings its own Node and, on
macOS, its own Python. emsdk itself needs Python 3.10 or later, which macOS does not ship (Xcode's is
3.9), so on macOS this script first unpacks the SDK's own Python (the archive emsdk installs, pinned by
SHA-256) where emsdk's launcher looks for it, and emsdk runs on that. Elsewhere the script runs emsdk
with the Python 3.10 or later that runs it.

Integrity: the emsdk checkout is verified against its pinned commit, and the bootstrap Python against
its pinned SHA-256. emsdk then downloads the release
pinned by `SDK_VERSION` over HTTPS from Google's Emscripten release storage; it publishes no checksums
for those archives.

To move to a newer SDK, update `EMSDK_TAG`, `EMSDK_COMMIT` (`gh api repos/emscripten-core/emsdk/git/ref/tags/<tag>`)
and `SDK_VERSION`, and check that the Dawn release's emdawnwebgpu port supports it (Scripts/fetch-dawn.py).
"""
import hashlib
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

EMSDK_TAG = "7.0.0"
EMSDK_COMMIT = "1693ce7359fc9694f198694f902a2cc061239b86"
SDK_VERSION = "7.0.0"
# The SDK's Python on macOS (emsdk_manifest.json, `python-3.13.3-64bit`), by machine: the archive emsdk
# installs and its SHA-256, and where emsdk's launcher looks for it.
BOOTSTRAP_PYTHON = {
    "arm64": ("python-3.13.3-0-macos-arm64.tar.gz", "2b0899d7ade9463b0c909ef23aeea27546a4f412637998d817a49718bc2bac19"),
    "x86_64": ("python-3.13.3-0-macos-x86_64.tar.gz", "d3f30e1b78354d6f74fae951175dc2bd22b386aafeab13edd6ac7c9613b0d33c"),
}
BOOTSTRAP_PYTHON_URL = "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/"
BOOTSTRAP_PYTHON_PATH = "python/3.13.3_64bit"
ROOT = Path(__file__).resolve().parent.parent
DESTINATION = ROOT / "External/emsdk"
STAMP = ".ipr-emsdk-release"


def run(arguments, **options):
    print("+ " + " ".join(str(argument) for argument in arguments))
    return subprocess.run([str(argument) for argument in arguments], check=True, **options)


def checked_out_commit():
    result = subprocess.run(["git", "-C", str(DESTINATION), "rev-parse", "HEAD"], capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else None


def extract_within(archive, destination):
    """Extracts `archive`, dropping its top directory, refusing members and links that leave it."""
    destination = destination.resolve()
    with tarfile.open(archive) as tar:
        members = []
        for member in tar.getmembers():
            parts = Path(member.name).parts
            if len(parts) < 2:
                continue
            member.name = str(Path(*parts[1:]))
            target = (destination / member.name).resolve()
            linked = (target.parent / member.linkname).resolve() if member.issym() else target
            if destination not in target.parents or destination not in [linked, *linked.parents] or member.islnk() or member.isdev():
                print(f"refusing archive member {member.name!r}", file=sys.stderr)
                return False
            members.append(member)
        tar.extractall(destination, members=members)
    return True


def bootstrap_python():
    """On macOS, the SDK's own Python, where emsdk's launcher finds it; True when emsdk can run."""
    if platform.system() != "Darwin":
        if sys.version_info < (3, 10):
            print("emsdk needs Python 3.10 or later; run this script with one", file=sys.stderr)
            return False
        return True
    python = DESTINATION / BOOTSTRAP_PYTHON_PATH
    if (python / "bin/python3").exists():
        return True
    name, digest = BOOTSTRAP_PYTHON[platform.machine()]
    with tempfile.TemporaryDirectory() as scratch:
        archive = Path(scratch) / name
        print(f"downloading {BOOTSTRAP_PYTHON_URL}{name}")
        with urllib.request.urlopen(BOOTSTRAP_PYTHON_URL + name) as response, archive.open("wb") as file:
            shutil.copyfileobj(response, file)
        actual = hashlib.sha256(archive.read_bytes()).hexdigest()
        if actual != digest:
            print(f"SHA-256 mismatch for {name}: expected {digest}, got {actual}", file=sys.stderr)
            return False
        python.mkdir(parents=True, exist_ok=True)
        if not extract_within(archive, python):
            shutil.rmtree(python)
            return False
    return True


def main():
    stamp = f"{EMSDK_COMMIT} {SDK_VERSION}\n"
    if (DESTINATION / STAMP).is_file() and (DESTINATION / STAMP).read_text() == stamp:
        print(f"Emscripten SDK {SDK_VERSION} is already in {DESTINATION}")
        return 0
    if checked_out_commit() != EMSDK_COMMIT:
        if DESTINATION.exists():
            shutil.rmtree(DESTINATION)
        DESTINATION.parent.mkdir(parents=True, exist_ok=True)
        run(["git", "clone", "--depth", "1", "--branch", EMSDK_TAG, "https://github.com/emscripten-core/emsdk.git", DESTINATION])
        if checked_out_commit() != EMSDK_COMMIT:
            print(f"emsdk {EMSDK_TAG} is not the pinned commit {EMSDK_COMMIT}", file=sys.stderr)
            return 1
    if not bootstrap_python():
        return 1
    emsdk = DESTINATION / ("emsdk.bat" if sys.platform == "win32" else "emsdk")
    run([emsdk, "install", SDK_VERSION], cwd=DESTINATION)
    # No `--permanent` or `--system`: the activation only writes External/emsdk/.emscripten.
    run([emsdk, "activate", SDK_VERSION], cwd=DESTINATION)
    (DESTINATION / STAMP).write_text(stamp)
    print(f"Emscripten SDK {SDK_VERSION} is in {DESTINATION}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
