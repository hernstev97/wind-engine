#!/usr/bin/env python3
"""Inspect the robot landscape with a fixed, display-free rendercheck camera rig."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageOps

from editor_window import safe_gpu
from headless_window import audit_native_tests, without_display
from inspect_diff import colorize, maximum_xy
from preflight_visual import plane
from setup_deps import require, sha256
from verify_gpu import save

# World-space probes, independent of scene camera hints. Lake level -960 mm,
# robot looking along -Y, default sun azimuth (-0.8, -0.6).
ORBIT = (
    ("Grass macro", (-13700, -1450, 2040), (-12900, -350, 2010), 42),
    ("Backlight", (-11460, 876, 2000), (-12900, -204, 2560), 54),
    ("Underwater / up", (0, -3150, -1640), (0, 0, 650), 86),
    ("Waterline", (0, -5650, -955), (0, 0, -955), 54),
    ("Character / rear", (-12900, 2020, 2510), (-12900, -204, 2340), 34),
    ("Sky silhouette", (-13500, -1640, 1990), (-12900, -204, 2590), 47),
    ("Bird's eye", (0, -2100, 23400), (0, 0, 0), 62),
    ("Oblique overview", (11700, -16900, 9000), (-3200, 0, 1600), 54),
)
RAMP = [(0, "#10257c"), (.5, "#1769da"), (2, "#00cad8"), (4, "#ffe165"), (8, "#ff3225")]
INK, MUTED, ACCENT, PAPER = "#f3f6fa", "#b0c1d6", "#63e6d3", "#101827"


def cameras():
    # 8 probes + 16 samples make eight complete rendercheck triples.
    path = list(ORBIT) + [("Slide", (-14440 + i, -2107, 3001),
                           (-12900 + i, -204, 2341), 31) for i in range(16)]
    return [dict(eye_mm=eye, target_mm=target, vertical_fov_deg=fov) for _, eye, target, fov in path]


def label(image, xy, text, size=17, fill=INK):
    ImageDraw.Draw(image).text(xy, text, font=ImageFont.load_default(size=size), fill=fill)


def sheet(title, subtitle, cells, columns, size):
    w, h = size
    rows = (len(cells) + columns - 1) // columns
    canvas = Image.new("RGB", (columns*(w+12)+12, 72+rows*(h+52)), PAPER)
    label(canvas, (16, 13), title, 25)
    label(canvas, (16, 44), subtitle, 16, MUTED)
    for i, (name, image, note) in enumerate(cells):
        x, y = 12+i%columns*(w+12), 72+i//columns*(h+52)
        label(canvas, (x+2, y+6), f"{i+1:02}", 18, ACCENT)
        label(canvas, (x+35, y+6), name, 18)
        if note:
            ImageDraw.Draw(canvas).text((x+w-4, y+7), note, anchor="ra", fill="#ffac74",
                                        font=ImageFont.load_default(size=16))
        canvas.paste(ImageOps.pad(image, size, color="#080e18"), (x, y+35))
    return canvas


def shimmer(frames):
    """Mean reversal strength per pixel. A single moving step has no reversals."""
    require(len(frames) >= 3, "need at least three frames")
    total = np.zeros(frames[0].shape[:2], np.float32)
    count = np.zeros_like(total, dtype=np.int32)
    previous = delta = None
    for rgb in frames:
        require(rgb.shape == (*total.shape, 3) and rgb.dtype == np.uint8, "expected matching RGB8")
        current = rgb.astype(np.int16)
        if previous is not None:
            step = current - previous
            if delta is not None:
                # Match signs within each channel. Keep isoluminant colour flicker.
                amplitude = np.minimum(abs(delta), abs(step))
                reversal = np.where((delta < 0) != (step < 0), amplitude, 0).max(axis=2)
                total += reversal
                count += reversal >= 4
            delta = step
        previous = current
    score = total / (len(frames)-2)
    return score, dict(schema=1, frames=len(frames), size=list(score.shape[::-1]),
                       mean_rgb8=float(score.mean()), p99_rgb8=float(np.percentile(score, 99)),
                       peak_rgb8=float(score.max()), peak_xy=maximum_xy(score),
                       repeated_fraction=float((count >= 3).mean()), red_fraction=float((score >= 8).mean()),
                       ramp=RAMP)


def heatmap(score, stats):
    width, height = score.shape[::-1]
    result = Image.new("RGB", (width, height+75), PAPER)
    result.paste(colorize(score, RAMP))
    label(result, (16, height+10), f"Shimmer   /   {stats['frames']} frames", 21)
    label(result, (16, height+41), "Mean reversal strength   /   RGB8 per frame", 16, MUTED)
    result.paste(colorize(np.linspace(0, 8, 400)[None, :], RAMP).resize((400, 14)), (width-425, height+16))
    for value, text in [(0, "0   Stable"), (2, "2"), (4, "4"), (6, "6"), (8, "8+")]:
        label(result, (width-425+value*49, height+38), text, 16, MUTED)
    return result


def anomalies(rgb, ids, opaque=None):
    sky = ids == 0
    # From below, the final ID describes the lake surface. A ray through
    # water with no opaque hit behind it still points at the sky.
    if opaque is not None:
        sky |= (ids == 2) & (opaque == 0)
    black = rgb.max(axis=2) <= 12
    sky_fraction = float(black[sky].mean()) if sky.any() else None
    alerts = []
    if sky_fraction is not None and sky.mean() >= .01 and sky_fraction >= .1:
        alerts.append("Black sky")
    if black.mean() >= .5:
        alerts.append("Dark frame")
    return dict(sky_pixels=int(sky.sum()), sky_through_water=opaque is not None, black_sky_fraction=sky_fraction,
                black_fraction=float(black.mean()), alerts=alerts)


def edges(ids, depth, shadow):
    """Score vertical neighbours at the lower silhouette, preferring physical contact."""
    top, below = ids[:-1], ids[1:]
    gap = abs(np.diff(depth, axis=0))
    contact = 1 / (.01 + gap)
    ground = below == 1
    water = ((top == 2) != (below == 2)) & (top > 0) & (below > 0)
    contrast = abs(np.diff(shadow.astype(np.int16), axis=0))
    robot = np.flatnonzero((ids == 7).any(axis=1))
    sole = (top == 7) & (ground | (below == 5))
    if robot.size:
        sole[:robot[-1] - (robot[-1]-robot[0])//12] = False
    return {"Robot / ground": sole * contact,
            "Water / shore": water * contact,
            "Shadow edge": ((top == 1) & ground & (gap < .1) & (contrast >= 12)) * contrast,
            "Grass / ground": ((top == 5) & ground) * contact}


def crop_edge(image, scores):
    # Rank actual boundary pixels with a mild bias towards the frame centre.
    y, x = np.nonzero(scores)
    if not len(x):
        return None
    w, h = image.size
    rank = scores[y, x] / (1 + ((x-w/2)/w)**2 + ((y-h/2)/h)**2)
    best = rank.argmax()
    left = min(max(int(x[best])-72, 0), w-144)
    top = min(max(int(y[best])-48, 0), h-96)
    box = (left, top, left+144, top+96)
    return image.crop(box).resize((576, 384), Image.Resampling.NEAREST), box


def png(path, size=None):
    with Image.open(path, formats=("PNG",)) as image:
        require(image.n_frames == 1 and (not size or image.size == size), f"invalid plane: {path.name}")
        return image.convert("RGB")


def xray(folder, image, depth, reference):
    cells = [("Final RGB", image, "")]
    for name, file in [("Albedo", "albedo"), ("Roughness", "roughness"),
                       ("World Normals", "normal"), ("Object IDs", "id")]:
        cells.append((name, png(folder/f"{file}.png", image.size), ""))
    far = float(depth.max())
    require(far > 0, "empty depth range")
    linear = np.rint(depth * (255 / far)).astype("u1")
    cells.append(("Linear Depth", Image.fromarray(linear).convert("RGB"), f"0 - {far:.2f} m"))
    result = sheet("X-ray   /   Material and geometry", "One camera, one tick   /   White = far, black = clear or near",
                   cells, 3, (512, 288))
    if reference:
        strip = ImageOps.contain(reference, (640, result.height-120))
        extra = ImageOps.expand(result, border=(0, 0, max(180, strip.width)+24, 0), fill=PAPER)
        label(extra, (result.width, 78), "Reference", 18, ACCENT)
        extra.paste(strip, (result.width, 107))
        return extra
    return result


def capture(args, work, poses, *, water_probe):
    views = work/"views.json"
    save(views, {"schema": 1, "views": poses})
    command = [args.bin/"rendercheck", "capture", args.scene, "--views", views, "--tick", "0",
               "--character", args.character, "--out", work/"capture"]
    if water_probe:
        command.append("--water-probe")
    if args.grass:
        command.append("--grass")
    if args.validate:
        command.append("--validate")
    report = invoke(command, args.validate)
    require(report["render_target"] == "scene" and report["tick"] == 0 and
            len(report["views"]) == 3, "missing offscreen triple")
    for requested, view in zip(poses, report["views"]):
        check_pose(requested, view)
    return report


def invoke(command, validate):
    env = without_display(os.environ)
    env.setdefault("VK_LAYER_PATH", str(Path(".cache/deps/validation/share/vulkan/explicit_layer.d").resolve()))
    proc = subprocess.run(command, env=env, stdout=subprocess.PIPE, text=True, timeout=60)
    if proc.returncode:
        if proc.stdout:
            print(proc.stdout, file=sys.stderr)
        raise subprocess.CalledProcessError(proc.returncode, command)
    report = json.loads(proc.stdout)
    safe_gpu(report, validate)
    return report


def check_pose(requested, view):
    pose = view["camera_pose"]
    require(pose["vertical_fov_deg"] == requested["vertical_fov_deg"] and all(
        np.allclose(np.array(pose[key+"_m"])*1000, requested[key+"_mm"], rtol=0, atol=.01)
        for key in ("eye", "target")), "camera mismatch")


def loupe(crops, out):
    details, locations = [], []
    for key, preferred in [("Robot / ground", 8), ("Water / shore", 3), ("Shadow edge", 6), ("Grass / ground", 0)]:
        if key not in crops:
            details.append((key, Image.new("RGB", (576, 384), "#182437"), "No edge detected"))
            continue
        n, crop, box = min(crops[key], key=lambda entry: entry[0] != preferred)
        source = f"Orbit {n+1:02}" if n < 8 else "Slide 01"
        details.append((key, crop, f"{source}   ({box[0]}, {box[1]})"))
        locations.append(dict(label=key, source=source, box_xyxy=box))
    sheet("Loupe   /   400%", "144 x 96 source pixels   /   Nearest neighbour   /   Top-left coordinates",
          details, 2, (576, 384)).save(out/"loupe_sheet.png")
    return locations


def diagnose(args, out):
    reference = png(args.reference) if args.reference else None
    poses = cameras()
    orbit, frames, probes, crops, batches = [], [], [], {}, []
    binary = args.bin/"rendercheck"
    identity = dict(binary_sha256=sha256(binary), scene_sha256=sha256(args.scene))
    for start in range(0, len(poses), 3):
        # Keep at most one triple of raw planes on disk, including on failure.
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            report = capture(args, work, poses[start:start+3], water_probe=start == 0)
            if not start:
                identity.update(world_hash=report["world_hash"], revision=report["revision"],
                                binary=report["hashes"]["binary"])
            require(report["revision"] == identity["revision"] and report["world_hash"] == identity["world_hash"] and
                    report["hashes"]["binary"] == identity["binary"], "capture changed during run")
            batches.append({k: report[k] for k in ("elapsed_ms", "budget_checks", "vram_peak_bytes",
                                                   "vram_used_bytes", "vram_budget_bytes", "validate_sync",
                                                   "sync_errors", "validation_errors", "validation_warnings")})
            for index, view in enumerate(report["views"]):
                n = start + index
                folder = work/"capture"/f"view-{index}"
                image = png(folder/"rgb.png", (960, 540))
                rgb = np.asarray(image)
                if n >= len(ORBIT):
                    frames.append(rgb)
                    if n > len(ORBIT):
                        continue
                ids = plane(folder/"id.u32.bin", rgb.shape[:2], "<u4")
                depth = plane(folder/"depth.f32.bin", ids.shape, "<f4")
                require(np.isfinite(depth).all() and (depth >= 0).all() and
                        np.array_equal(ids == 0, depth == 0), "invalid depth or ID mask")
                if n < len(ORBIT):
                    name = ORBIT[n][0]
                    opaque = None
                    if n == 2 and (ids == 2).any():
                        opaque = plane(folder/"opaque-id.u32.bin", ids.shape, "<u4")
                    stats = anomalies(rgb, ids, opaque)
                    probes.append(dict(name=name, camera=poses[n], **stats, **{k: view[k] for k in
                                       ("gpu_ms", "frame_ms", "visible_pixels", "grass", "shadow_pixels")}))
                    orbit.append((name, image, " + ".join(stats["alerts"])))
                else:
                    xray(folder, image, depth, reference).save(out/"xray_sheet.png")
                shadow = np.asarray(png(folder/"shadow.png", image.size))[:, :, 0]
                for key, scores in edges(ids, depth, shadow).items():
                    if (crop := crop_edge(image, scores)) is not None:
                        crops.setdefault(key, []).append((n, *crop))
    require(identity["scene_sha256"] == sha256(args.scene) and identity["binary_sha256"] == sha256(binary),
            "inputs changed during run")
    require(all(np.any(a != b) for a, b in zip(frames, frames[1:])), "stale slide frame")
    locations = loupe(crops, out)
    sheet("Adversarial orbit   /   8 fixed probes", "Amber flags mark near-black background or dark frames",
          orbit, 4, (480, 270)).save(out/"adversarial_orbit.png")
    save(out/"adversarial.json", dict(schema=1, **identity, tick=0, views=probes, crops=locations,
                                      batches=batches, character=args.character, grass=args.grass))
    score, stats = shimmer(frames)
    heatmap(score, stats).save(out/"shimmer_map.png")
    save(out/"shimmer.json", dict(**stats, tick=0, cameras=poses[8:], **identity))
    return dict(**identity, flags={p["name"]: p["alerts"] for p in probes if p["alerts"]},
                red_fraction=stats["red_fraction"], crops=len(locations))


def sequence(args, folder, poses, taa, tick):
    views = folder.with_suffix(".json")
    save(views, {"schema": 1, "views": [poses[0], poses[-1], poses[0]]})
    command = [args.bin/"rendercheck", "capture", args.scene, "--views", views, "--tick", str(tick),
               "--character", "robot", "--grass", "--sequence", "16", "--out", folder]
    if tick:
        command.extend(["--inputs", "examples/bridge/play.json", "--robot-route", "examples/robot/route.json"])
    if not taa:
        command.append("--no-taa")
    if args.validate:
        command.append("--validate")
    report = invoke(command, args.validate)
    require(report["taa"] == taa and report["taa_frames"] == (15 if taa else 0)
            and report["taa_resets"] == int(taa) and report["shadows"] and report["gtao"]
            and report["render_target"] == "scene" and len(report["views"]) == 16,
            "missing temporal workload")
    frames = []
    for i, (view, requested) in enumerate(zip(report["views"], poses, strict=True)):
        check_pose(requested, view)
        require(view["motion_tick"] == (tick+i if tick else 0) and view["grass"]["drawn"] > 0,
                "inactive sequence")
        frames.append(np.asarray(png(folder/f"view-{i}/rgb.png", (960, 540))))
    require(all(np.any(a != b) for a, b in zip(frames, frames[1:])), "stale sequence")
    return frames, report


def detail(rgb, robot):
    # Mean absolute RGB8 gradient inside the silhouette, excluding the background.
    values = rgb.astype(np.int16)
    vertical = abs(np.diff(values, axis=0))[robot[:-1] & robot[1:]]
    horizontal = abs(np.diff(values, axis=1))[robot[:, :-1] & robot[:, 1:]]
    require(len(vertical) and len(horizontal), "empty robot interior")
    return float(.5*(vertical.mean()+horizontal.mean()))


def trail(before, after, masks):
    # Compare newly exposed background with the current no-TAA reference.
    # Ignore the two-pixel MSAA fringe and count strong residuals which
    # resemble the actor four ticks ago more than the exposed surface.
    tested = ghosts = 0
    for i in range(4, len(masks)):
        clear = ~np.logical_or.reduce([np.roll(masks[i], (y, x), axis=(0, 1))
                                       for y in range(-2, 3) for x in range(-2, 3)])
        region = masks[i-4] & clear
        old, fresh, resolved = (rgb[region].astype(np.int16) for rgb in
                                (before[i-4], before[i], after[i]))
        strong = abs(old-fresh).mean(axis=1) > 40
        tested += int(strong.sum())
        ghosts += int((strong & (abs(old-resolved).mean(axis=1) < abs(fresh-resolved).mean(axis=1))).sum())
    require(tested >= 10000, "insufficient robot disocclusion")
    return dict(pixels=tested, suspect=ghosts, fraction=ghosts/tested)


def passes_gate(before, after, ghost):
    return (before["red"] >= 1000 and after["red"] <= .25*before["red"]
            and before["grass_red"] >= 500 and after["grass_red"] <= .25*before["grass_red"]
            and before["shadow_red"] >= 20 and after["shadow_red"] <= .5*before["shadow_red"]
            and after["shadow_mean"] <= .7*before["shadow_mean"]
            and after["detail"] >= .85*before["detail"] > 0 and ghost["fraction"] <= .02)


def shimmer_gate(args, out):
    require(args.grass and args.character == "robot" and not args.reference,
            "use --shimmer-gate with --grass --character robot and no reference")
    poses = cameras()[8:]
    walk = [dict(eye_mm=[-300, -3550, 1350], target_mm=[-300, 100, 550], vertical_fov_deg=32)]*16
    identity = (sha256(args.scene), sha256(args.bin/"rendercheck"))
    rows, walking = [], []
    for taa, name in enumerate(("before", "after")):
        folder = out/name
        folder.mkdir()
        frames, report = sequence(args, folder/"slide", poses, bool(taa), 0)
        movie, route = sequence(args, folder/"walk", walk, bool(taa), 379)
        walking.append(movie)
        key = (report["world_hash"], route["world_hash"], report["hashes"]["binary"])
        require(route["hashes"]["binary"] == key[-1], "mixed binaries")
        first = folder/"slide/view-0"
        if not taa:
            control = key
            ids = plane(first/"id.u32.bin", (540, 960), "<u4")
            shadow = np.asarray(png(first/"shadow.png"))[:, :, 0].astype(np.int16)
            ground = ids == 1
            edge = np.zeros_like(ground)
            edge[1:] = ground[1:] & ground[:-1] & (abs(np.diff(shadow, axis=0)) >= 12)
            require(edge.sum() > 500 and (ids == 5).sum() > 10000 and (ids == 7).sum() > 10000,
                    "missing grass, robot or shadow edges")
            masks = [plane(folder/f"walk/view-{i}/id.u32.bin", ids.shape, "<u4") == 7 for i in range(16)]
            robot = plane(folder/"slide/view-15/id.u32.bin", ids.shape, "<u4") == 7
            still = frames[0]
        else:
            for i, mask in enumerate(masks):
                active = plane(folder/f"walk/view-{i}/id.u32.bin", ids.shape, "<u4") == 7
                require(np.count_nonzero(mask & active) > .9*np.count_nonzero(mask | active),
                        "robot trajectory mismatch")
        require(key == control and np.array_equal(ids, plane(first/"id.u32.bin", ids.shape, "<u4"))
                and abs(still.astype(np.int16)-frames[0]).max() <= 1, "mismatched reset frame")
        score, stats = shimmer(frames)
        red = score >= 8
        stats.update(red=int(red.sum()), grass_red=int(red[ids == 5].sum()), shadow_red=int(red[edge].sum()),
                     shadow_mean=float(score[edge].mean()), shadow_pixels=int(edge.sum()),
                     grass_pixels=int((ids == 5).sum()), detail=detail(frames[-1], robot))
        rows.append(stats)
        heatmap(score, stats).save(folder/"shimmer_map.png")
        save(folder/"shimmer.json", stats)
        # Identical boxes for both sides. Show accumulated frames, never the seed.
        crops = []
        for label_text, image, x, y in (("Grass", frames[-1], 120, 326),
                                        ("Bridge / shadow", movie[-1], 611, 294),
                                        ("Chest", frames[-1], 432, 210),
                                        ("Moving silhouette", movie[-1], 444, 215)):
            crop = Image.fromarray(image).crop((x, y, x+144, y+96))
            crops.append((label_text, crop.resize((576, 384), Image.Resampling.NEAREST), f"({x}, {y})"))
        sheet("Loupe   /   400%", "Frame 16   /   144 x 96 source pixels   /   Nearest neighbour",
              crops, 2, (576, 384)).save(folder/"loupe_sheet.png")
    ghost = trail(*walking, masks)
    require(identity == (sha256(args.scene), sha256(args.bin/"rendercheck")), "inputs changed during gate")
    result = dict(world_hash=control[0], before=rows[0], after=rows[1], ghost=ghost, passed=passes_gate(*rows, ghost),
                  scene_sha256=identity[0], binary_sha256=identity[1])
    save(out/"shimmer_gate.json", result)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("scene", type=Path)
    parser.add_argument("--out", type=Path, help="fresh directory (default: runs/eyes-<timestamp>)")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--character", choices=("robot", "ball"), default="robot")
    parser.add_argument("--grass", action="store_true")
    parser.add_argument("--validate", action="store_true")
    parser.add_argument("--shimmer-gate", action="store_true", help="paired temporal grass, shadow and robot test")
    parser.add_argument("--reference", type=Path)
    args = parser.parse_args()
    if args.out is None:
        args.out = Path("runs")/f"eyes-{time.time_ns()}"
        sys.argv.extend(["--out", str(args.out)])
    start = time.monotonic()
    result = dict(schema=1, file=str(args.scene), output=str(args.out), tick=0, op_id="", pointer="",
                  world_hash="", status="error", exit_code=2, code="INVALID_INPUT")
    try:
        require(not args.out.exists() and not args.out.is_symlink(), "choose a fresh --out")
        audit_native_tests(args.out)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=args.out.parent) as temp:
            result.update((shimmer_gate if args.shimmer_gate else diagnose)(args, Path(temp)))
            Path(temp).rename(args.out)
        if result.get("passed", True):
            result.update(status="ok", code="OK", exit_code=0)
        else:
            result.update(code="SHIMMER_REGRESSION", exit_code=3)
    except subprocess.CalledProcessError as error:
        result.update(code="CAPTURE_FAILED", exit_code=error.returncode if error.returncode in (2, 3, 4, 5) else 3)
    except (OSError, ImportError, ValueError, RuntimeError, KeyError, subprocess.TimeoutExpired) as error:
        print(error, file=sys.stderr)
        if isinstance(error, (FileNotFoundError, ImportError)):
            result.update(code="MISSING_INPUT", exit_code=5)
        elif isinstance(error, (RuntimeError, subprocess.TimeoutExpired)):
            result.update(code="AUDIT_OR_CAPTURE_FAILED", exit_code=5)
    result["elapsed_ms"] = round((time.monotonic()-start)*1000, 1)
    print(json.dumps(result, allow_nan=False))
    return result["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
