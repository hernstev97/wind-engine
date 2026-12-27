#!/usr/bin/env python3
"""Check the Linux release toolchain and exercise the real Vulkan validation path."""

import argparse
import fcntl
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
LAYER = ".cache/deps/validation/share/vulkan/explicit_layer.d"
LOCK = "/tmp/wind-engine-gpu.lock"


def gpu_lock():
    # Match platform_pc. Never replace or truncate a shared inode.
    flags = os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW
    try:
        fd = os.open(LOCK, flags)
    except FileNotFoundError:
        fd = os.open(LOCK, flags | os.O_CREAT, 0o644)
    stream = os.fdopen(fd, "rb")
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise OSError("LOCK_ERROR")
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return stream
    except OSError:
        stream.close()
        raise


def run(*command, env=None):
    return subprocess.run(command, env=env, text=True, capture_output=True, timeout=60)


def checked(*command):
    result = run(*command)
    output = (result.stdout or result.stderr).strip()
    if result.returncode or not output:
        raise RuntimeError(f"{command[0]} exit {result.returncode}: {output[:300]}")
    lines = output.splitlines()
    return next((line.strip() for line in lines if "version" in line), lines[0])


def probe_drivers(folder, report):
    probes = report["driver_probes"] = {}
    for name, flags, options in [
        ("loader", ["-fsanitize=address,undefined"],
         {"ASAN_OPTIONS": "detect_leaks=1:halt_on_error=1:fast_unwind_on_malloc=0",
          "UBSAN_OPTIONS": "halt_on_error=1"}),
        ("device", ["-fsanitize=thread", "-DPROBE_DEVICE"], {"TSAN_OPTIONS": "halt_on_error=1"}),
    ]:
        exe = folder / name
        build = run("clang++", "-std=c++20", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                    "-I.cache/deps/vulkan-headers/include", "-g", "-fno-sanitize-recover=all",
                    *flags, "scripts/driver_probe.cpp", "-lvulkan", "-o", exe)
        if build.returncode:
            probes[name] = {"compile_exit": build.returncode, "diagnostic": build.stderr[:300]}
            continue
        with gpu_lock():
            proc = run(exe, env=dict(os.environ, **options))
        lines = [line for line in proc.stderr.splitlines()
                 if line.startswith("vk") or "Sanitizer" in line or "FATAL" in line]
        probes[name] = {"exit": proc.returncode, "diagnostic": lines[:6]}
    if any(probe.get("exit") != 0 for probe in probes.values()):
        raise RuntimeError("standalone driver probes failed, inspect driver_probes")


def graphics(folder, report):
    # rendercheck takes its own lock. Respect explicit overrides for layer fault injection.
    env = os.environ.copy()
    env.setdefault("VK_LAYER_PATH", str(ROOT / LAYER))

    def render(*args, expected=0):
        output = folder / ("hazard" if expected else "capture")
        proc = run("build/release/bin/rendercheck", *args, "--out", output, env=env)
        data = json.loads(proc.stdout)
        if proc.returncode != expected or data["exit_code"] != expected:
            report["code"] = data["code"]
            report["exit_code"] = proc.returncode if proc.returncode in (2, 3, 4, 5) else 3
            hint = "check VK_LAYER_PATH" if data["code"] == "VALIDATION_MISSING" else "rendercheck"
            raise RuntimeError(f"{hint} (exit {proc.returncode})")
        return data

    result = render("--validate", "--verify-motion", "--tick", "0")
    if not (result["code"] == "OK" and result["device"] and result["validate_sync"] is True
            and result["validation_errors"] == result["sync_errors"] == result["validation_warnings"] == 0
            and result["budget_source"] == "VK_EXT_memory_budget" and result["budget_checks"] > 1):
        raise RuntimeError("need Vulkan 1.3, VK_EXT_memory_budget and clean sync validation")
    report["vulkan"] = {"device": result["device"], "required_api": "1.3",
                        "budget_source": result["budget_source"], "layer": "VK_LAYER_KHRONOS_validation",
                        "validate_sync": result["validate_sync"]}
    hazard = render("--test-sync-hazard", expected=3)
    if not (hazard["code"] == "SYNC_HAZARD" and hazard["validate_sync"] is True
            and hazard["device"] == result["device"] and hazard["sync_errors"] == 1
            and hazard["validation_errors"] == 1
            and hazard["validation_message_id"] == "SYNC-HAZARD-WRITE-AFTER-WRITE"):
        raise RuntimeError("sync validation did not catch the omitted barrier")
    report["vulkan"]["negative_test"] = hazard["validation_message_id"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe-driver-sanitizers", action="store_true")
    args = parser.parse_args()
    os.chdir(ROOT)
    report = {"schema": 1, "status": "FAIL", "code": "LOCK_ERROR", "exit_code": 5, "tools": {}}
    try:
        with gpu_lock():
            report["gpu_lock"] = "available"
        report["code"] = "TOOLCHAIN"
        for name in ("clang++", "ninja", "cmake", "sccache", "mold", "clang-format", "clang-tidy",
                     "spirv-val"):
            report["tools"][name] = checked(name, "--version")
        report["tools"]["spirv-cross"] = checked("spirv-cross", "--revision")
        report["code"] = "DEPENDENCIES"
        report["dependencies"] = checked(sys.executable, "scripts/setup_deps.py", "--check-ready")
        report["tools"]["slangc"] = checked(".cache/deps/slang/bin/slangc", "-version")
        with tempfile.TemporaryDirectory() as tmp:
            report["code"] = "VULKAN_CHECK"
            graphics(Path(tmp), report)
            if args.probe_driver_sanitizers:
                report.update(code="DRIVER_SANITIZERS", exit_code=3)
                probe_drivers(Path(tmp), report)
        report.update(status="PASS", code="OK", exit_code=0)
    except BlockingIOError:
        report.update(code="GPU_BUSY", gpu_lock="busy", exit_code=5)
    except (OSError, RuntimeError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as exc:
        report["error"] = str(exc)
    output = json.dumps(report, indent=2).replace(str(Path.home()), "~")
    print(output)
    print("wind_doctor", report["status"], report["code"],
          report.get("error", report.get("vulkan", {}).get("device", "")), file=sys.stderr)
    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
