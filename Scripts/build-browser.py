#!/usr/bin/env python3
"""Builds IPR and its browser backends (WebGPU and/or WebGL 2) with the project's Emscripten SDK.

Run from the repository root after `python3 Scripts/fetch-emsdk.py` (and `python3 Scripts/fetch-dawn.py`
when building WebGPU):

    python3 Scripts/build-browser.py [--backend {both,webgpu,webgl}] [--debug] [--build-dir build-web] [--tests]

The SDK in `External/emsdk` is used directly: the script puts its tools first on `PATH` and points
`EM_CONFIG` at its configuration for the build's processes only, so no `emsdk_env` script, shell profile
or `~/.emscripten` is involved. Each backend compiles into its own Wasm artifact (`IPRWebGPUDemo` and
`IPRWebGLDemo`) so WebGL 2 clients never download WebGPU bindings; `--backend both` builds both and stages
them alongside the unified `IPRWebDemo.html` loader in `<build-dir>/Example/Web`.
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EMSDK = ROOT / "External/emsdk"


def first(pattern):
    matches = sorted(EMSDK.glob(pattern))
    return matches[-1] if matches else None


def sdk_environment():
    """The environment of the project's SDK, as `emsdk_env` would set it for one process."""
    config = EMSDK / ".emscripten"
    emscripten = EMSDK / "upstream/emscripten"
    if not config.is_file() or not (emscripten / "emcc.py").is_file():
        print("the Emscripten SDK is not installed; run `python3 Scripts/fetch-emsdk.py`", file=sys.stderr)
        return None
    environment = dict(os.environ)
    environment["EMSDK"] = str(EMSDK)
    environment["EM_CONFIG"] = str(config)
    # Never fall back to a user-level cache or configuration.
    environment.pop("EM_CACHE", None)
    paths = [str(EMSDK), str(emscripten)]
    node = first("node/*/bin/node")
    if node:
        environment["EMSDK_NODE"] = str(node)
        paths.append(str(node.parent))
    python = first("python/*/bin/python3")
    if python:
        environment["EMSDK_PYTHON"] = str(python)
        paths.append(str(python.parent))
        certificates = first("python/*/lib/python3*/site-packages/certifi/cacert.pem")
        if certificates:
            environment["SSL_CERT_FILE"] = str(certificates)
    environment["PATH"] = os.pathsep.join(paths + [environment.get("PATH", "")])
    return environment


def run(arguments, environment):
    print("+ " + " ".join(str(argument) for argument in arguments))
    return subprocess.run([str(argument) for argument in arguments], env=environment).returncode


def build_single(backend, build_dir, debug, tests, environment):
    toolchain = EMSDK / "upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake"
    configure = [
        "cmake", "-S", ROOT, "-B", build_dir,
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        f"-DCMAKE_BUILD_TYPE={'Debug' if debug else 'Release'}",
        "-DCMAKE_CXX_FLAGS_RELEASE=-Os -DNDEBUG",
        f"-DIPR_WEBGPU={'ON' if backend == 'webgpu' else 'OFF'}",
        f"-DIPR_WEBGL={'ON' if backend == 'webgl' else 'OFF'}",
        f"-DBUILD_TESTING={'ON' if tests else 'OFF'}",
    ]
    if shutil.which("ninja") and not (build_dir / "CMakeCache.txt").exists():
        configure[5:5] = ["-G", "Ninja"]
    if run(configure, environment) != 0:
        return 1
    build_cmd = ["cmake", "--build", build_dir]
    if tests and backend == "webgl":
        build_cmd += ["--target", "IPRWebGLDemo", "IPRWebGLTests"]
    return run(build_cmd, environment)


def stage_dual_artifacts(webgpu_dir, webgl_dir, output_dir):
    stage = output_dir / "Example/Web"
    stage.mkdir(parents=True, exist_ok=True)
    for name in ("IPRWebGPUDemo.js", "IPRWebGPUDemo.wasm"):
        shutil.copy2(webgpu_dir / "Example/Web" / name, stage / name)
    for name in ("IPRWebGLDemo.js", "IPRWebGLDemo.wasm"):
        shutil.copy2(webgl_dir / "Example/Web" / name, stage / name)
    shell = (ROOT / "Example/Web/shell.html").read_text(encoding="utf-8")
    shell = shell.replace("@IPR_HAS_WEBGPU_ARTIFACT@", "true").replace("@IPR_HAS_WEBGL_ARTIFACT@", "true")
    (stage / "IPRWebDemo.html").write_text(shell, encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--backend",
        choices=("both", "webgpu", "webgl"),
        default="both",
        help="which browser backend artifact(s) to build (default: both)",
    )
    parser.add_argument("--debug", action="store_true", help="a Debug build (IPR_DEBUG) instead of Release")
    parser.add_argument("--build-dir", default="build-web", help="the build directory, relative to the repository root")
    parser.add_argument("--tests", action="store_true", help="also build browser GPU tests (IPRWebGLTests)")
    arguments = parser.parse_args()

    environment = sdk_environment()
    if environment is None:
        return 1
    needs_webgpu = arguments.backend in ("both", "webgpu")
    if needs_webgpu and not (ROOT / "External/emdawnwebgpu/emdawnwebgpu_pkg/emdawnwebgpu.port.py").is_file():
        print("the emdawnwebgpu port is missing; run `python3 Scripts/fetch-dawn.py` or pass `--backend webgl`", file=sys.stderr)
        return 1

    build = ROOT / arguments.build_dir
    if arguments.backend in ("webgpu", "webgl"):
        return build_single(arguments.backend, build, arguments.debug, arguments.tests, environment)

    webgpu_build = build / "webgpu"
    webgl_build = build / "webgl"
    if build_single("webgpu", webgpu_build, arguments.debug, False, environment) != 0:
        return 1
    if build_single("webgl", webgl_build, arguments.debug, arguments.tests, environment) != 0:
        return 1
    stage_dual_artifacts(webgpu_build, webgl_build, build)
    return 0


if __name__ == "__main__":
    sys.exit(main())
