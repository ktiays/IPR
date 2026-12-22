#!/usr/bin/env python3
# Created by ktiays on 2026/10/3.
# Copyright (c) 2026 ktiays. All rights reserved.
"""Run a CMake native suite on an explicitly selected Android device."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--adb", default="adb")
    parser.add_argument("--serial", required=True)
    parser.add_argument("--output", type=Path, help="Save device metadata, binary hashes and test output as JSON")
    parser.add_argument("--timeout", type=int, default=600, help="Maximum seconds per executable")
    args = parser.parse_args()
    if args.timeout < 1:
        parser.error("--timeout must be positive")
    if args.output and args.output.exists():
        parser.error("--output must be a new file")
    build = args.build.resolve()
    tests = json.loads(subprocess.check_output(
        ["ctest", "--test-dir", str(build), "--show-only=json-v1"], timeout=30
    ))["tests"]
    if not tests:
        parser.error("The build does not contain any CTest executables")
    for test in tests:
        command = test.get("command", [])
        if not command or not Path(command[0]).is_file():
            parser.error(f"Missing executable for {test['name']}")
    adb = [args.adb, "-s", args.serial]

    def shell(command, **options):
        return subprocess.run([*adb, "shell", shlex.join(command)], **options)

    report = {
        "startedAt": datetime.now(timezone.utc).isoformat(),
        "build": str(build),
        "serial": args.serial,
        "status": "running",
        "tests": [],
    }
    for key, prop in [("model", "ro.product.model"), ("androidVersion", "ro.build.version.release"),
                      ("apiLevel", "ro.build.version.sdk"), ("abi", "ro.product.cpu.abi")]:
        report[key] = shell(["getprop", prop], check=True, capture_output=True,
                            text=True, timeout=15).stdout.strip()

    def save():
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(json.dumps(report, indent=2) + "\n")

    remote = "/data/local/tmp/ipr-native-tests"
    save()
    try:
        shell(["mkdir", "-p", remote], check=True, timeout=15)
        for test in tests:
            binary = Path(test["command"][0])
            entry = {"name": test["name"], "binary": str(binary),
                     "sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
                     "arguments": test["command"][1:]}
            report["tests"].append(entry)
            subprocess.run([*adb, "push", str(binary), remote + "/"], check=True,
                           stdout=subprocess.DEVNULL, timeout=60)
            started = time.monotonic()
            try:
                result = shell([remote + "/" + binary.name, *entry["arguments"]],
                               text=True, capture_output=True, timeout=args.timeout)
                entry.update(returnCode=result.returncode, stdout=result.stdout,
                             stderr=result.stderr, status="passed" if result.returncode == 0 else "failed")
            except subprocess.TimeoutExpired as failure:
                entry.update(status="timed-out", stdout=(failure.stdout or b"").decode(errors="replace"),
                             stderr=(failure.stderr or b"").decode(errors="replace"))
                # A disconnected timed-out ADB client does not prove that device work ended.
                # Do not start another executable on the same device after this condition.
            entry["elapsedSeconds"] = time.monotonic() - started
            save()
            print(f"{entry['status'].upper()} {test['name']}", flush=True)
            if entry["status"] != "passed":
                print(entry["stdout"] + entry["stderr"], flush=True)
            if entry["status"] == "timed-out":
                break
        passed = sum(entry.get("status") == "passed" for entry in report["tests"])
        report.update(passed=passed, total=len(tests), status="passed" if passed == len(tests) else "failed")
        print(f"{passed}/{len(tests)} passed", flush=True)
    except Exception:
        report["status"] = "interrupted"
        raise
    finally:
        report["finishedAt"] = datetime.now(timezone.utc).isoformat()
        save()
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    raise SystemExit(main())
