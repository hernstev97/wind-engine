#!/usr/bin/env python3
"""Check saved Wind views or UI screenshots with NumPy and Pillow. Never start a renderer."""

import argparse
import json
import math
from pathlib import Path
import re
import sys
import time

import numpy as np
from PIL import Image

from editor_layout import inspect_layout
from setup_deps import require


def config(value):
    """Accept an inline JSON box or the path to one."""
    return json.loads(value if value.lstrip().startswith(("[", "{")) else Path(value).read_text())


def region(box, shape):
    require(isinstance(box, list) and len(box) == 4 and all(type(n) is int for n in box),
            "expected integer [left, top, right, bottom]")
    left, top, right, bottom = box
    require(0 <= left < right <= shape[1] and 0 <= top < bottom <= shape[0],
            "empty or out-of-bounds box")
    return np.s_[top:bottom, left:right]


def panel(rgb, spec):
    if isinstance(spec, list):
        spec = {"box": spec}
    require(isinstance(spec, dict) and spec.keys() <=
            {"box", "margin", "min_ink", "min_width", "threshold", "dark"}, "invalid panel settings")
    crop = rgb[region(spec["box"], rgb.shape)]
    margin, threshold = spec.get("margin", 2), spec.get("threshold", 110)
    minimum, width = spec.get("min_ink", 1), spec.get("min_width", 1)
    dark = spec.get("dark", False)
    require(type(dark) is bool and type(threshold) is int and 0 <= threshold <= 255 and
            all(type(n) is int and n > 0 for n in (margin, minimum, width)) and
            margin < crop.shape[1], "invalid panel thresholds")
    ink = crop.max(axis=2) < threshold if dark else crop.min(axis=2) > threshold
    columns = np.nonzero(ink)[1]
    span = int(np.ptp(columns)) + 1 if columns.size else 0
    gap = crop.shape[1] - int(columns.max()) - 1 if columns.size else None
    return {"box": spec["box"], "ink_pixels": int(columns.size), "ink_width": span,
            "right_gap": gap, "passed": bool(columns.size >= minimum and span >= width and gap >= margin)}


def views(root, requested):
    if root.is_file():
        if root.name != "id.u32.bin":
            return {0: (root, {})}
        root = root.parent
    require(root.is_dir(), f"missing capture: {root}")
    path = root / "report.json"
    report = json.loads(path.read_text()) if path.exists() else {}
    require(isinstance(report, dict) and report.get("status", "ok") in ("ok", "PASS") and
            type(report.get("exit_code", 0)) is int and report.get("exit_code", 0) == 0,
            f"invalid or failed report: {root}")
    folders = {int(p.name[5:]): p for p in root.glob("view-*") if re.fullmatch("view-(0|[1-9][0-9]*)", p.name)}
    entries = report.get("views")
    if "views" in report:
        require(isinstance(entries, list) and entries and all(isinstance(v, dict) for v in entries),
                "expected a nonempty views array")
    if not folders:
        require(entries is None or len(entries) == 1, "missing view directories")
        folders = {0: root}
    indexes = set(requested or (range(len(entries)) if entries else folders))
    require(indexes <= folders.keys() and (entries is None or indexes <= set(range(len(entries)))),
            "missing requested view")
    require(requested or set(folders) == indexes == set(range(len(indexes))), "inconsistent view set")
    result = {}
    for i in sorted(indexes):
        entry = entries[i] if entries else report
        if i == 0 and "camera_pose" in report:
            require(entry.get("camera_pose", report["camera_pose"]) == report["camera_pose"],
                    "inconsistent hero camera")
            entry = {**entry, "camera_pose": report["camera_pose"]}
        result[i] = (folders[i] / "rgb.png", entry)
    return result


def plane(path, shape, dtype):
    require(path.is_file() and path.stat().st_size == math.prod(shape) * 4,
            f"missing or wrong byte count: {path}")
    return np.fromfile(path, dtype).reshape(shape)


def decode(view, args):
    path, entry = view
    rgb = ids = depth = None
    labels = path.parent / "id.u32.bin"
    if path.exists() or args.before or args.check_panel_clip:
        with Image.open(path, formats=("PNG",)) as image:
            require(image.n_frames == 1, "expected a single PNG frame")
            rgb = np.asarray(image.convert("RGB"))
        shape = rgb.shape[:2]
    elif "width" in entry or "height" in entry:
        shape = (entry["height"], entry["width"])
    else:
        # A standalone ID plane has no row metadata. Counting needs only its length.
        shape = (1, labels.stat().st_size // 4)
    for key, size in zip(("height", "width"), shape):
        require(type(entry.get(key, size)) is int and entry.get(key, size) == size and size > 0,
                f"invalid {key}: {path}")
    if args.require_id or args.before:
        ids = plane(labels, shape, "<u4")
        raw = path.parent / "depth.f32.bin"
        if raw.exists():
            depth = plane(raw, shape, "<f4")
            require(np.isfinite(depth).all() and (depth >= 0).all() and
                    np.array_equal(ids == 0, depth == 0), f"invalid depth or ID/depth disagreement: {raw}")
            pose = entry.get("camera_pose", {})
            if "far_m" in pose or "near_m" in pose:
                near, far = pose["near_m"], pose["far_m"]
                require(all(type(v) in (float, int) and math.isfinite(v) for v in (near, far)) and
                        0 < near < far and (depth <= far).all() and
                        ((ids == 0) | (depth >= near)).all(), f"depth outside camera range: {raw}")
    return rgb, ids, depth


def camera(entry):
    pose = entry.get("camera_pose")
    require(isinstance(pose, dict), "missing camera_pose for change check")
    eye, target, fov = pose.get("eye_m"), pose.get("target_m"), pose.get("vertical_fov_deg")
    require(all(isinstance(v, list) and len(v) == 3 for v in (eye, target)) and
            all(type(n) in (float, int) and math.isfinite(n) for n in [*eye, *target, fov])
            and eye != target and 0 < fov < 180, "invalid camera_pose")
    return pose


def changes(before, after, args):
    a, left, old = before
    b, right, new = after
    require(a.shape == b.shape and (old is None) == (new is None), "unmatched size or depth planes")
    area = region(args.box, a.shape) if args.box is not None else np.s_[:, :]
    left, right = left[area], right[area]
    mask = ((left == args.require_id) | (right == args.require_id)) if args.require_id else True
    rgb = mask & np.any(a[area] != b[area], axis=2)
    ids = mask & (left != right)
    depth = mask & (np.abs(old[area] - new[area]) > 1e-4) if old is not None else False
    motion = rgb & (ids | depth)
    return {"changed_rgb": int(rgb.sum()), "changed_ids": int(ids.sum()),
            "changed_depth": int(depth.sum()) if old is not None else None,
            "changed_motion": int(motion.sum())}


def check(args, report):
    after = views(args.after or args.capture, args.view)
    before = views(args.before, args.view) if args.before else {}
    require(not args.view or set(args.view) == after.keys(), "missing requested view")
    require(not before or before.keys() == after.keys(), "unmatched view sets")
    for i, current in after.items():
        row = {"view": i}
        report["views"].append(row)
        frame = decode(current, args)
        prior = decode(before[i], args) if before else None
        if args.require_id:
            targets = [("after" if before else "visible", current[1], frame[1])]
            if before:
                targets.append(("before", before[i][1], prior[1]))
            for label, entry, ids in targets:
                count = int(np.count_nonzero(ids == args.require_id))
                row[label + "_pixels"] = count
                if count < args.min_pixels:
                    report["failed"].append(f"view-{i} {label}: ID {args.require_id} has {count} pixels")
                if "visible_pixels" in entry:
                    require(entry["visible_pixels"].get(str(args.require_id), 0) == count,
                            f"view-{i}: stale visible_pixels")
        if before:
            require(camera(before[i][1]) == camera(current[1]), f"view-{i}: camera changed")
            row.update(changes(prior, frame, args))
            field = "changed_motion" if args.motion else "changed_rgb"
            if row[field] < args.min_changed:
                report["failed"].append(f"view-{i}: {field} = {row[field]}")
        if args.check_panel_clip:
            row["panels"] = [panel(frame[0], spec) for spec in args.check_panel_clip]
            for result in row["panels"]:
                if not result["passed"]:
                    report["failed"].append(f"view-{i}: missing or clipped text in {result['box']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, nargs="?", help="capture directory or UI screenshot PNG")
    parser.add_argument("--layout", type=Path, help="recompute clipping from a headless layout.json")
    parser.add_argument("--view", action="append", type=int, help="required view index, repeatable (default all)")
    parser.add_argument("--require-id", type=lambda s: int(s, 0), help="nonzero UInt32, decimal or 0x...")
    parser.add_argument("--min-pixels", type=int, default=1, help="minimum target coverage in each view")
    parser.add_argument("--before", type=Path)
    parser.add_argument("--after", type=Path)
    parser.add_argument("--box", help="limit changes to JSON [left,top,right,bottom], exclusive end")
    parser.add_argument("--min-changed", type=int, default=1, help="minimum changed pixels in each view")
    parser.add_argument("--motion", action="store_true", help="require RGB and ID or depth change at the same pixels")
    parser.add_argument("--check-panel-clip", action="append", metavar="BOX",
                        help='label region as JSON or file, e.g. \'{"box":[20,10,180,28],"margin":5}\' (repeatable)')
    args = parser.parse_args()
    start = time.perf_counter()
    report = {"schema": 1, "status": "FAIL", "code": "INVALID_INPUT", "exit_code": 2, "views": [], "failed": []}
    try:
        if args.layout:
            require(not (args.capture or args.before or args.after or args.require_id or args.view or
                         args.check_panel_clip), "--layout is a standalone gate")
        else:
            require((args.capture and not args.before and not args.after) or
                    (not args.capture and args.before and args.after), "use a capture or --before and --after")
        require(args.require_id is None or 0 < args.require_id < 2**32, "invalid object ID")
        require(args.layout or args.require_id or args.before or args.check_panel_clip, "no gate selected")
        require(args.min_pixels > 0 and args.min_changed > 0, "pixel thresholds must be positive")
        require(args.require_id or args.min_pixels == 1, "--min-pixels needs --require-id")
        require(args.before or not (args.motion or args.box is not None or args.min_changed != 1),
                "change settings require a pair")
        if args.box is not None:
            args.box = config(args.box)
        args.check_panel_clip = [config(value) for value in args.check_panel_clip or []]
        if args.layout:
            report["layout"] = inspect_layout(args.layout)
            if report["layout"]["clipped"]:
                report["failed"].append("clipped ImGui controls or text")
        else:
            check(args, report)
        if report["failed"]:
            report.update(code="PREFLIGHT", exit_code=3)
        else:
            report.update(status="PASS", code="OK", exit_code=0)
    except (OSError, ValueError, TypeError, KeyError, AttributeError, OverflowError, Image.DecompressionBombError) as error:
        report["error"] = str(error)
    report["elapsed_ms"] = round((time.perf_counter() - start) * 1000, 2)
    print(json.dumps(report, allow_nan=False))
    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
