#!/usr/bin/env python3
"""Checks the source layout rules of the IPR repository.

Run from the repository root: `python3 Scripts/check-layout.py`. Exits non-zero and lists every
violation of:

- includes are spelled relative to their root (`Scene/Layer.h`, `Metal/RenderContext.h`,
  `Bridge/...`, `include/...`, `PlatformTests/...`, `Support/...`); no `../` segments;
- `Source/Core` includes no Apple framework header and nothing under `Source/Platform`
  (platform-guarded C/C++ vector headers such as `<simd/simd.h>` are allowed);
- `Source/Platform/Metal` includes nothing under `Bridge/` or `include/`;
- no file under `Source/Platform/Metal` carries the basename of a Metal framework header (the
  `Source/Platform` search path would shadow `<Metal/...>`);
- `#import` is used only for Objective-C headers (framework headers, `IPR*.h`, `NSBundle+*.h`);
- every first-party file starts with the Xcode header block.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE_SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp", ".m", ".mm", ".metal", ".swift"}
THIRD_PARTY = {ROOT / "Source/Clipper2", ROOT / "Source/Core/RTree", ROOT / "Source/Core/MaxRects"}
APPLE_HEADER_PREFIXES = ("Foundation/", "XCTest/", "CoreGraphics/", "CoreFoundation/", "Metal/", "MetalPerformanceShaders/",
                         "QuartzCore/", "AppKit/", "UIKit/", "ImageIO/", "os/", "objc/", "dispatch/", "TargetConditionals.h")
HEADER_BLOCK = re.compile(r"\A//\n//  Created by .+ on \d{4}/\d{1,2}/\d{1,2}\.\n//  Copyright \(c\) \d{4} .+\n//\n")
INCLUDE = re.compile(r'^\s*#\s*(import|include)\s+([<"])([^">]+)[">]', re.M)


def first_party_files():
    for base in ("Source", "Tests"):
        for path in sorted((ROOT / base).rglob("*")):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            if any(third in path.parents for third in THIRD_PARTY):
                continue
            yield path


def metal_framework_basenames():
    try:
        sdk = subprocess.run(["xcrun", "--sdk", "macosx", "--show-sdk-path"], capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None
    headers = Path(sdk) / "System/Library/Frameworks/Metal.framework/Headers"
    return {header.name for header in headers.glob("*.h")} if headers.is_dir() else None


def objc_header(name):
    base = name.rsplit("/", 1)[-1]
    return base.startswith("IPR") or base.startswith("NSBundle+")


def main():
    problems = []
    relative = lambda path: path.relative_to(ROOT).as_posix()
    metal_headers = metal_framework_basenames()
    if metal_headers is None:
        print("note: Metal framework headers not found; the basename check is skipped")
    for path in first_party_files():
        text = path.read_text(encoding="utf-8")
        where = relative(path)
        if not HEADER_BLOCK.match(text):
            problems.append(f"{where}: missing or malformed Xcode header block")
        if path.suffix == ".swift":
            continue
        in_core = (ROOT / "Source/Core") in path.parents
        in_metal = (ROOT / "Source/Platform/Metal") in path.parents
        if in_metal and metal_headers and path.suffix == ".h" and path.name in metal_headers:
            problems.append(f"{where}: shares its basename with a Metal framework header")
        for match in INCLUDE.finditer(text):
            directive, bracket, name = match.group(1), match.group(2), match.group(3)
            if "../" in name or name.startswith("./"):
                problems.append(f"{where}: relative include {name!r}; spell it from its root")
            if bracket == "<":
                if in_core and name.startswith(APPLE_HEADER_PREFIXES):
                    problems.append(f"{where}: Core includes the Apple header <{name}>")
                if directive == "import" and not name.startswith(APPLE_HEADER_PREFIXES):
                    problems.append(f"{where}: #import of the non-Objective-C header <{name}>")
                continue
            if in_core and (name.startswith("Platform/") or name.startswith("Metal/") or name.startswith("Bridge/") or name.startswith("include/")):
                problems.append(f"{where}: Core includes the platform header {name!r}")
            if in_metal and (name.startswith("Bridge/") or name.startswith("include/")):
                problems.append(f"{where}: Metal execution includes the bridge header {name!r}")
            if path.suffix == ".metal":
                continue
            if directive == "import" and not objc_header(name):
                problems.append(f"{where}: #import of the C++ header {name!r}; use #include")
            if directive == "include" and objc_header(name) and path.suffix in {".m", ".mm"} and name.rsplit("/", 1)[-1] != "IPRAPIAttributes.h":
                problems.append(f"{where}: #include of the Objective-C header {name!r}; use #import")
    for problem in problems:
        print(problem)
    print(f"{len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
