"""Summarize measured timings from capture, rebuild and command reports offline."""

import math
from statistics import median
import sys

PHASES = {"wall": ("wall", "elapsed", "total"), "start": ("start", "startup"),
          "setup": ("setup", "init"), "gpu": ("gpu",), "readback": ("readback",),
          "encode": ("encode", "png_encode"), "fs": ("fs", "io", "write", "file_write"),
          "build": ("build", "rebuild")}


def duration(value):
    if type(value) not in (int, float) or not math.isfinite(value) or value < 0:
        raise ValueError("invalid duration in timing report")
    return value


def phases(row):
    # The hero view is repeated at the top level. frame_ms already contains GPU time.
    result = {}
    views = row.get("views")
    data = {**row, **row.get("timings", {})}
    for key, value in row.get("timings_ms", {}).items():
        data[key.removesuffix("_ms") + "_ms"] = value
    for phase, names in PHASES.items():
        keys = [name + "_ms" for name in names]
        if phase == "gpu" and isinstance(views, list) and views and all("gpu_ms" in v for v in views):
            result[phase] = sum(duration(v["gpu_ms"]) for v in views)
            continue
        for key in keys:
            if key in data:
                value = data[key]
                if phase == "gpu" and isinstance(value, list) and value:
                    value = sum(map(duration, value))
                result[phase] = duration(value)
                break
            if isinstance(views, list) and views and all(key in v for v in views):
                result[phase] = sum(duration(v[key]) for v in views)
                break
    return result


def samples(report):
    rows = report.get("samples")
    if isinstance(rows, list):
        rebuild = "cmake --build" in report.get("command", "") or "source" in report
        result = []
        for row in rows:
            data = phases(row)
            if "ms" in row:
                data.setdefault("build" if rebuild else "wall", duration(row["ms"]))
            result.append(data)
        return result
    if "commands" in report:
        rows = []
        for item in report["commands"]:
            command = item["command"]
            if "cmake --build" in command:
                rows.append({"build": duration(item["ms"])})
            elif "cmake --preset" in command or "setup_deps.py" in command:
                rows.append({"setup": duration(item["ms"])})
        return rows
    return [phases(report)]


def summarize(report):
    rows = samples(report)
    if not rows or not all(rows):
        raise ValueError("no recognized measurements in timing report")
    summary, warnings = {}, []
    print("Phase       n   median ms     P95 ms     max ms    of wall", file=sys.stderr)
    for name in PHASES:
        values = sorted(r[name] for r in rows if name in r)
        if not values:
            summary[name] = None
            print(f"{name:<10}  -   unmeasured", file=sys.stderr)
            continue
        n = len(values)
        mid, p95, peak = median(values), values[math.ceil(.95 * n) - 1], values[-1]
        wall = sum(r.get("wall", 0) for r in rows if name in r)
        share = (100 * sum(values) / wall if wall and
                 all("wall" in r for r in rows if name in r) else None)
        summary[name] = {"n": n, "median_ms": mid, "p95_ms": p95,
                         "max_ms": peak, "wall_pct": share}
        pct = f"{share:.1f}%" if share is not None else "-"
        print(f"{name:<10}{n:3} {mid:11.2f} {p95:10.2f} {peak:10.2f} {pct:>10}", file=sys.stderr)
        if name in ("fs", "readback"):
            for i, row in enumerate(rows, 1):
                ms = row.get(name, 0)
                if (ms >= 100 or ms > max(10, 3 * mid)
                        or (ms >= 25 and ms >= .4 * row.get("wall", math.inf))):
                    warnings.append(f"I/O spike: {name} sample {i} took {ms:.2f} ms")
    for warning in warnings:
        print("WARNING", warning, file=sys.stderr)
    return {"phases": summary, "warnings": warnings}
