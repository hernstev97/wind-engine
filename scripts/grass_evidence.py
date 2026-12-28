"""Recompute the WIND-6 gates from raw per-root buffers, depth and decoded video."""

import json
import math
import subprocess as sp

import numpy as np

from editor_window import check, decoded, sha


def read(folder):
    return json.loads((folder/"report.json").read_text())


def words(path, dtype="<u4"):
    check(path.stat().st_size % 4 == 0, f"Partial word in {path.name}")
    return np.fromfile(path, dtype)


def packed(folder):
    path = folder/"grass.std430.bin"
    check(path.stat().st_size % 64 == 0, "Partial std430 row")
    raw = words(path).reshape(-1, 16)
    rows = raw.view("<f4")
    ids = raw[:, 14]
    check(len(ids) and ids[0] > 0 and np.all(ids[1:] > ids[:-1]) and not raw[:, 15].any(),
          "Unsorted, duplicate or uninitialized roots")
    check(np.isfinite(rows[:, :13]).all() and (rows[:, :2] >= -32).all() and (rows[:, :2] < 32).all() and
          np.allclose(np.linalg.norm(rows[:, 4:7], axis=1), 1, atol=1e-5, rtol=0) and
          (rows[:, 6] >= .75).all() and (rows[:, 7] == np.float32(.3)).all() and
          ((rows[:, 12] >= 0) & (rows[:, 12] <= rows[:, 7])).all(), "Invalid meadow row")
    return ids, rows


def list_ids(folder, name, maximum):
    reference = words(folder/(name+"-cpu.u32.bin"))
    gpu = words(folder/(name+"-draw.u32.bin"))
    check(len(gpu) <= maximum and np.array_equal(reference, gpu) and
          np.all(gpu[1:] > gpu[:-1]), f"{name}: ID mismatch, duplicate or overflow")
    return gpu


def tips(folder):
    return words(folder/"grass-tips.f32.bin", "<f4").reshape(-1, 4)


def visible(folder):
    return np.unique(words(folder/"grass-id.u32.bin"))


def audit_roots(folder, entry, *, minimum=1, wind=None, direct=False):
    ids, rows = packed(folder)
    primary = list_ids(folder, "grass", len(ids))
    detail = list_ids(folder, "tillers", len(primary))
    check(np.isin(primary, ids).all() and np.isin(detail, primary).all(), "Unknown root")
    pixels = words(folder/"grass-id.u32.bin")
    classes = words(folder/"id.u32.bin")
    z = words(folder/"depth.f32.bin", "<f4")
    check(pixels.size == classes.size == z.size and pixels.size in (960*540, 1280*720, 1920*1080)
          and np.array_equal(classes == 5, pixels != 0) and np.isfinite(z).all() and (z[pixels != 0] > 0).all(),
          "Grass ID and depth mismatch")
    sampled = np.unique(pixels[pixels > 0])
    check(len(sampled) >= minimum and np.isin(sampled, primary).all(), "Insufficient drawn roots")
    ix = np.searchsorted(ids, sampled)
    untouched = rows[ix, 12] == 0
    excursion = np.linalg.norm(rows[ix, 8:10], axis=1)
    if not direct and len(primary):
        xyz = tips(folder)
        check(xyz.shape == (len(primary), 4) and np.isfinite(xyz).all(), "Invalid GPU tip data")
        vertex = xyz[np.searchsorted(primary, sampled)]
        check(np.all(np.linalg.norm(vertex[:, :3] - rows[ix, :3], axis=1) < .75) and
              np.allclose(vertex[untouched, 3], excursion[untouched], rtol=0, atol=1e-5),
              "GPU tip offset disagrees with meadow")
        excursion = vertex[:, 3]
    counts = dict(valid=len(ids), drawn=len(primary), detail=len(detail), sampled=len(sampled),
                  untouched=int(untouched.sum()), pressed=int((~untouched).sum()),
                  deflected_1cm=int(np.count_nonzero(untouched & (excursion >= .01))))
    check(counts == entry["grass"], f"Wrong active counters at {folder}")
    if wind is True:
        check(10*counts["deflected_1cm"] >= 9*counts["untouched"] > 0, "Inactive wind")
    if wind is False:
        check(not rows[:, 8:10].any() and not excursion.any(), "Spurious still-air deflection")
    return counts


def wind_pair(windy, calm):
    moving, zero = read(windy), read(calm)
    active = audit_roots(windy, moving, wind=True)
    audit_roots(calm, zero, wind=False)
    for name in ("motion_tick", "camera_pose", "ball_position_m", "world_hash"):
        check(moving[name] == zero[name], "Mismatched wind control")
    check(sha(windy/"grass-draw.u32.bin") == sha(calm/"grass-draw.u32.bin"),
          "Wind changed the culling volume")
    ids, rows = packed(windy)
    roots = words(windy/"grass-draw.u32.bin")
    ix = np.searchsorted(ids, roots)
    mask = np.isin(roots, visible(windy)) & (rows[ix, 12] == 0)
    tip = tips(windy)[mask]
    movement = tip[:, :3] - tips(calm)[mask, :3]
    delta = np.linalg.norm(movement[:, :2], axis=1)
    count = int((delta >= .01).sum())
    check(count == active["deflected_1cm"] and len(delta) == active["untouched"] and
          np.allclose(delta, tip[:, 3], atol=1e-5, rtol=0) and (movement[:, 2] <= 0).all(),
          "Measured tip motion differs from the active counter")
    return dict(active, percent=100*count/len(delta), median_mm=1000*float(np.median(delta)),
                maximum_drop_mm=-1000*float(movement[:, 2].min()),
                maximum_mm=1000*float(delta.max()))


def front(frames):
    # Find the gust peak along a 1 m strip next to the sphere. The tip
    # displacement is measured by the same vertex function as the draw.
    peaks = []
    for frame in frames:
        state = read(frame)
        ids, rows = packed(frame)
        audit_roots(frame, state, wind=True)
        roots = words(frame/"grass-draw.u32.bin")
        shoots = rows[np.searchsorted(ids, roots)]
        bend = tips(frame)[:, 3]
        mask = (np.abs(shoots[:, 1]+11.65) < .5) & (np.abs(shoots[:, 0]) < 10)
        check(mask.sum() > 200 and not shoots[mask, 12].any(), "Empty or trampled wind strip")
        strong = mask & (bend >= np.quantile(bend[mask], .9))
        peaks.append({"tick": state["motion_tick"], "x_m": float(np.median(shoots[strong, 0])),
                      "peak_mm": 1000*float(bend[mask].max())})
    check(all(b["x_m"] > a["x_m"] + 2 and b["tick"] > a["tick"]
              for a, b in zip(peaks, peaks[1:])) and min(p["peak_mm"] for p in peaks) > 80,
          "No travelling gust front")
    return peaks


def top(folder, camera):
    # The D32 readback stores forward distances in metres. Reconstruct the
    # world points on visible grass, using the 4x MSAA sample-zero location.
    eye = np.array(camera["eye_m"])
    forward = np.array(camera["target_m"]) - eye
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, [0, 0, 1])
    right /= np.linalg.norm(right)
    up = np.cross(right, forward)
    w, h = 1920, 1080
    depth = words(folder/"depth.f32.bin", "<f4").reshape(h, w)
    labels = words(folder/"id.u32.bin").reshape(h, w)
    y, x = np.where(labels == 5)
    scale = math.tan(math.radians(camera["vertical_fov_deg"])*.5)*2/h
    delta = depth[y, x]
    heights = {}
    def axis(k):
        return eye[k] + delta*(forward[k]+scale*((x+.375-w/2)*right[k]-(y+.125-h/2)*up[k]))
    world_x, world_y, z = (axis(k) for k in range(3))
    for label, center in (("lane", -10.43), ("control", -8.65)):
        mask = (np.abs(world_x) < 1.4) & (np.abs(world_y-center) < .18)
        check(mask.sum() >= 500, "Empty visible height probe")
        heights[label+"_median_z_mm"] = 1000*float(np.median(z[mask]))
        heights[label+"_samples"] = int(mask.sum())
    return heights


def depressions(folder):
    state = read(folder)
    counts = audit_roots(folder, state, wind=False)
    grid = state["meadow"]
    check(grid == dict(rows=256, columns=256, origin_m=[-32, -32], cell_m=.25,
                       tick=state["motion_tick"]), "Rescaled or stale meadow")
    m = words(folder/"meadow-depth.f32.bin", "<f4").reshape(256, 256)
    ids, rows = packed(folder)
    # Independently interpolate the exact 64 m footprint, including its outer cells.
    uv = np.clip((rows[:, :2].astype(float)+32)*4-.5, 0, 255)
    x, y = np.minimum(uv, 254).astype(int).T
    u, v = uv.T - [x, y]
    expected = ((1-v)*((1-u)*m[y, x]+u*m[y, x+1]) + v*((1-u)*m[y+1, x]+u*m[y+1, x+1]))
    check(np.allclose(rows[:, 12], expected, atol=1e-7, rtol=0), "Non-metric meadow upload")
    lane = (np.abs(rows[:, 0]) < 2) & (np.abs(rows[:, 1]+10.43) < .2)
    control = (np.abs(rows[:, 0]) < 2) & (np.abs(rows[:, 1]+8.65) < .2)
    check(lane.sum() >= 25 and control.sum() >= 25 and not rows[control, 12].any(),
          "Missing or disturbed control strip")
    return dict(tick=state["motion_tick"], sphere=state["ball_position_m"], valid=len(ids),
                pressed=counts["pressed"], cell_mm=1000*float(m[86, 128]),
                strip_mm=1000*float(rows[lane, 12].mean()), control_mm=1000*float(rows[control, 12].mean()),
                **top(folder, state["camera_pose"]))


def tracks(trampled, unmarked):
    samples = {name: depressions(trampled/name) for name in ("control", "first", "second", "reset")}
    base, first, second, reset = samples.values()
    check(base == reset and base["pressed"] == 0 and base["cell_mm"] == 0 and
          first["tick"] == 240 and second["tick"] == 500 and first["sphere"][0] > 5 and
          second["sphere"][0] < -4, "Missing two clear crossings or reset")
    check(second["cell_mm"] > first["cell_mm"]+20 and first["cell_mm"] > 80 and
          second["strip_mm"] > first["strip_mm"]+20 and first["strip_mm"] > 65 and
          second["pressed"] > 100 and first["pressed"] > 100, "No persistent second load")
    check(base["lane_median_z_mm"] > first["lane_median_z_mm"] + 30 and
          first["lane_median_z_mm"] > second["lane_median_z_mm"] + 10 and
          all(abs(s["control_median_z_mm"] - base["control_median_z_mm"]) < .1 for s in samples.values()),
          "Visible lane did not sink or parallel control moved")
    for name in ("first", "second"):
        left = read(trampled/name)
        right = read(unmarked/name)
        check(left["camera_pose"] == right["camera_pose"] == read(trampled/"control")["camera_pose"] and
              left["motion_tick"] == right["motion_tick"] and
              left["ball_position_m"] == right["ball_position_m"] and
              left["contact_m"] == right["contact_m"] and left["impulse_ns"] == right["impulse_ns"] > 0,
              "Mismatched Jolt control")
        negative = depressions(unmarked/name)
        check(negative["pressed"] == negative["strip_mm"] == negative["cell_mm"] == 0 and
              negative["lane_median_z_mm"] == base["lane_median_z_mm"],
              "Disabled tracks still displaced grass")
        check(sha(trampled/name/"scene.png") != sha(unmarked/name/"scene.png"),
              "Pressure absent in the final display")
    return samples


def cpu_replay(film, observations, log):
    """Bind the independent per-tick run and surface rays to the three editor uploads."""
    roots, roll, checked_roots, rays = (dict(item.split("=") for item in line.split())
                                      for line in log.splitlines())
    valid = int(roots["valid"])
    check(roots == checked_roots == dict(valid=str(valid), water="0", path="0", steep="0", deck="0")
          and valid == observations["control"]["valid"] >= 100000 and
          int(roll["contacts"]) > 350 and roll["control_mm"] == roll["allocations"] == "0" and
          float(rays["max_anchor_error_mm"]) == 0, "Invalid CPU placement or contact evidence")
    for name, mm in zip(("first", "second"), roll["field_mm"].split(","), strict=True):
        state = observations[name]
        check(abs(state["cell_mm"] - float(mm)) < .001 and
              abs(state["strip_mm"] - float(roll[name+"_mm"])) < .001, "CPU track depth differs")
    buffers = {name: film/name/"grass.std430.bin" for name in ("opening", "first", "second")}
    hashes = {name: sha(path) for name, path in buffers.items()}
    check(len(set(hashes.values())) == 3 and all(path.stat().st_size == valid*64 for path in buffers.values()),
          "Incomplete or stale playback buffers")
    return dict(valid=valid, contacts=int(roll["contacts"]), buffer_sha256=hashes,
                max_anchor_error_mm=float(rays["max_anchor_error_mm"]))


def clip(folder, count, commands):
    path = folder/"window.mp4"
    probe = ["ffprobe", "-v", "error", "-count_frames", "-show_streams", "-of", "json", str(path)]
    streams = json.loads(sp.check_output(probe, timeout=60))["streams"]
    commands.append({"command": probe, "exit": 0})
    check(len(streams) == 1 and streams[0]["codec_name"] == "h264" and
          streams[0]["avg_frame_rate"] == "30/1" and int(streams[0]["nb_read_frames"]) == count and
          (streams[0]["width"], streams[0]["height"]) == (1920, 1080), "Incorrect direct MP4 stream")
    cmd = ["ffmpeg", "-v", "error", "-i", str(path), "-vf", "scale=480:270:flags=area",
           "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]
    video = np.frombuffer(sp.check_output(cmd, timeout=60), np.uint8).reshape(-1, 270, 480, 3)
    commands.append({"command": cmd, "exit": 0})
    check(len(video) == count, "Truncated recording")
    matches = {}
    frames = {}
    for name in ("opening", "near", "outward", "first", "turn", "return", "second", "reset"):
        frame = frames[name] = read(folder/name)["frame"]
        image = decoded(folder/name/"rgb.png").reshape(270, 4, 480, 4, 3).mean(axis=(1, 3))
        matches[name] = float(np.abs(image-video[frame]).mean())
    check(max(matches.values()) < 8, "Video frames do not match the recorded editor steps")

    def travel(name):
        center = frames[name]
        track = []
        for image in video[center-12:center+13]:
            red, green, blue = np.moveaxis(image[40:224].astype(float), 2, 0)
            x = np.where((red > 160) & (red > 1.32*green) & (green > blue+8))[1]
            if len(x) > 400:
                track.append(float(np.median(x)))
        check(len(track) >= 16, "Could not track the moving sphere in the clip")
        return track[-1] - track[0]

    outbound, inbound = travel("outward"), travel("return")
    check(outbound > 150 and inbound < -150, "Missing opposite screen-space traversals")
    return dict(frames=count, seconds=count/30, fps=30, sha256=sha(path), frame_mae=matches,
                sample_width=480, outward_px=outbound, return_px=inbound)
