"""Measure the rigid character, its contact patch and the rendered lake from raw captures."""

import json
import math
from pathlib import Path

import numpy as np

from editor_window import check, decoded, safe_gpu, sha
from grass_evidence import audit_roots, packed, read, words

EXAMPLE = Path("examples/robot")
SCENE = EXAMPLE/"scene.json"
SPEC = Path("docs/agents/default-robot-spec.json")
ASSET = Path("assets/characters/default-robot")
ROBOT = ("--character", "robot")
PLAY = ("--inputs", "examples/bridge/play.json", "--robot-route", EXAMPLE/"route.json")
ACTOR = 7


def load(path):
    return json.loads(path.read_text())


def rig(source, imported):
    spec = load(source/SPEC)
    binding = imported["joints"]
    check(len(spec["pivots"]) == 14 and len(binding) == imported["joint_count"] == 23 and
          (imported["triangles"], imported["parts"], imported["materials"]) == (44482, 210, 14)
          and imported["vertices"] == 43469 and imported["sole_vertices"] == [18, 18]
          and imported["sha256"] == sha(source/ASSET/"unit-07.glb") and
          min(imported["eye_vertices"], imported["signal_vertices"]) > 0 and
          all(imported["map_vertices"][i] for i in (0, 1, 2, 5)), "Incomplete glTF import")
    errors = {}
    for pivot in spec["pivots"]:
        for side in (["L", "R"] if pivot["name"].endswith(".L") else ["L"]):
            name = pivot["name"].replace(".L", "."+side)
            expected = np.array([pivot[k+"_mm"] for k in "xyz"])
            if side == "R":
                expected[0] *= -1
            error = float(np.linalg.norm(expected-binding[name]["mm"]))
            check(error < .001 and binding[name]["parent"] == pivot["parent"].replace(".L", "."+side),
                  f"Broken pivot or parent: {name}")
            errors[name] = error
    return dict(pivots=14, mirrored=9, peak_mm=max(errors.values()), errors_mm=errors,
                triangles=imported["triangles"], vertices=imported["vertices"],
                sole_vertices=imported["sole_vertices"], asset=imported["sha256"])


def supports(trace):
    planted, loads, paths = [], [], []
    for tick, sample in enumerate(trace, 1):
        feet = sample["feet"]
        check(sample["tick"] == tick and len(feet) == 2 and
              abs(sum(f["impulse_ns"] for f in feet)*60-275*9.80665) < .01,
              "Missing tick or wrong total support force")
        for foot in feet:
            gap, impulse = foot["gap_mm"], foot["impulse_ns"]
            check(math.isfinite(gap) and gap >= -5 and impulse >= 0 and
                  foot["planted"] == (impulse > 0) and -1 <= foot["plank"] < 6 and
                  (not foot["on_path"] or foot["terrain"]), "Invalid or submerged foot")
            if foot["planted"]:
                check(gap <= 5, "Unsupported foot")
                planted.append(abs(gap))
                if foot["plank"] >= 0:
                    loads.append(impulse)
                if foot["on_path"]:
                    paths.append(abs(gap))
    return planted, loads, paths


def contact(rows, replay):
    for name in ("flat", "sprint", "hill", "crossing"):
        r = rows[name]
        check(r["contacts"] >= 650 and r["peak_mm"] <= 5 and r["min_clearance_mm"] >= -5 and
              r["rest_drift_mm"] < 1 and r["allocations"] == 0 and
              r["unsupported"] == r["air_ticks"] and r["link_error_mm"] < .01
              and abs(r["weight_n"]-275*9.80665) < .01, f"Bad support on {name}")
    check(rows["sunken"]["min_clearance_mm"] < -45 and rows["floating"]["peak_mm"] > 45
          and rows["floating"]["min_clearance_mm"] > 45, "Bad offsets went undetected")
    check(abs(rows["flat"]["peak_z_m"]-2.45**2/(2*9.80665)) < .001 and
          rows["mechanics"]["landing_ns"] > 600 and rows["mechanics"]["compression_mm"] > 10,
          "Jump or compliant landing is inactive")
    check(all(rows["sprint"][k] > 1.15*rows["flat"][k]
              for k in ("stride_m", "lean_rad", "boom_rad", "elbow_rad")), "Indistinct sprint")
    check(replay["ticks"] == len(replay["trace"]) > 540 and not replay["air_ticks"] and
          replay["plank_contacts"] > 120 and replay["path_contacts"] > 60 and
          replay["terrain_contacts"] > 150 and replay["bridge_ns"] > 5000,
          "Editor never crossed the loaded span")
    planted, loads, paths = supports(replay["trace"])
    check(len(paths) == replay["path_contacts"] and max(paths) == replay["path_mm"] and
          len(loads) == replay["plank_contacts"] and abs(sum(loads)-replay["bridge_ns"]) < .001 and
          max(planted) == replay["peak_mm"] <= 5,
          "Unreconciled contact trace")
    return dict(editor_ticks=replay["ticks"], planted=len(planted), peak_mm=max(planted),
                bridge_ns=sum(loads), flat_mm=rows["flat"]["peak_mm"], hill_mm=replay["hill_mm"],
                path_mm=replay["path_mm"], deck_mm=replay["plank_mm"], airborne=rows["flat"]["air_ticks"],
                walk_stride_m=rows["flat"]["stride_m"], sprint_stride_m=rows["sprint"]["stride_m"])


def plane(folder, name, dtype, size):
    raw = words(folder/name, dtype)
    check(raw.size == np.prod(size) and np.isfinite(raw).all(), f"Malformed {name}")
    return raw.reshape(size)


def metric_rows(folder, state):
    check(state["meadow"] == dict(rows=256, columns=256, origin_m=[-32, -32],
                                 cell_m=.25, tick=state["motion_tick"]), "Rescaled or stale meadow")
    depth = plane(folder, "meadow-depth.f32.bin", "<f4", (256, 256))
    ids, rows = packed(folder)
    # Reconstruct the complete bilinear upload independently of the 64 m packer.
    uv = np.clip((rows[:, :2].astype(float)+32)*4-.5, 0, 255)
    x, y = np.minimum(uv, 254).astype(int).T
    u, v = uv.T - [x, y]
    expected = ((1-v)*((1-u)*depth[y, x]+u*depth[y, x+1]) + v*((1-u)*depth[y+1, x]+u*depth[y+1, x+1]))
    check(np.allclose(rows[:, 12], expected, atol=1e-7, rtol=0), "Non-metric meadow upload")
    return ids, rows, depth


def project(camera, depth, mask):
    # Reconstruct world positions of sample zero in the *unmarked* control.
    h, w = mask.shape
    y, x = np.where(mask)
    eye = np.array(camera["eye_m"])
    forward = np.array(camera["target_m"])-eye
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, [0, 0, 1])
    right /= np.linalg.norm(right)
    scale = 2/h*math.tan(math.radians(camera["vertical_fov_deg"])*.5)
    rays = forward + scale*((x+.375-w/2)[:, None]*right-(y+.125-h/2)[:, None]*np.cross(right, forward))
    return eye + depth[y, x, None]*rays


def tracks(marked, clean, replay, encoded):
    a, b = read(marked), read(clean)
    check(all(a[k] == b[k] for k in ("robot", "robot_inputs", "camera_pose", "motion_tick",
                                     "visible_world_hash", "meadow")), "Mismatched trail control")
    for folder, row in ((marked, a), (clean, b)):
        check(audit_roots(folder, row, wind=True)["valid"] >= 102000, "Missing GPU grass")
    ids, rows, grid = metric_rows(marked, a)
    other, baseline, empty = metric_rows(clean, b)
    check(np.array_equal(ids, other) and np.array_equal(rows[:, :8], baseline[:, :8]) and
          not empty.any() and a["grass"]["pressed"] >= 25 and b["grass"]["pressed"] == 0,
          "Unmatched roots or marked control")
    size = (1080, 1920)
    unmarked = plane(clean, "id.u32.bin", "<u4", size) == 5
    dep = plane(clean, "depth.f32.bin", "<f4", size)
    xyz = project(a["camera_pose"], dep, unmarked)
    delta = (plane(marked, "depth.f32.bin", "<f4", size)-dep)[unmarked]
    rgb = np.abs(decoded(marked/"scene.png").astype(np.int16)-decoded(clean/"scene.png")).max(axis=2)
    visible = rgb[unmarked] > 12
    # Compare the decoded delivery clip with both lossless scenes. Restrict
    # the video test to rows clear of all HUD panels, including their shadows.
    movie = encoded[unmarked].astype(np.int16)
    clear = np.nonzero(unmarked)[0] < 960
    to_marked, to_clean = [np.abs(movie-decoded(p/"scene.png")[unmarked]).mean(axis=1)
                           for p in (marked, clean)]
    origin = a["robot"]["position_m"][0]
    samples = replay["trace"][:a["motion_tick"]]
    hits = np.array([f["point_m"][:2] for r in samples for f in r["feet"]
                     if f["terrain"] and f["impulse_ns"] > 0])
    check(len(hits) > 140, "Missing terrain contacts")
    # Fit the walking centreline to the capsule so alternating steps do not bias it.
    centres = np.array([r["position_m"] for r in samples])
    slope, intercept = np.polyfit(centres[:, 0], centres[:, 1], 1)
    check(.01 < slope < .04 and abs(intercept-.107) < .06, "Wrong lane")
    measurements = {}
    for label, offset in (("trail", 0), ("control", -1.3)):
        def strip(points):
            x, y = points[:, :2].T
            return (x > origin-2.1) & (x < origin-.52) & (np.abs(y-x*slope-intercept-offset) < .17)
        pixels, roots = strip(xyz), strip(rows)
        check(pixels.sum() > 15000 and roots.sum() > 8, "Missing control or trail samples")
        area = pixels & clear
        check(area.sum() > 9000, "Insufficient unobstructed grass in the movie")
        measurements[label] = dict(pixels=int(pixels.sum()), rgb=int((pixels & visible).sum()),
            clip_pixels=int(area.sum()), clip_mae_tracked=float(to_marked[area].mean()),
            clip_mae_clean=float(to_clean[area].mean()),
            rgb_depth=int((pixels & visible & (delta > .02)).sum()),
            median_depth_change_mm=float(np.median(delta[pixels]))*1000,
            mean_press_mm=float(rows[roots, 12].mean())*1000, roots=int(roots.sum()))
    lane, control = measurements.values()
    check(lane["rgb_depth"] > .6*lane["pixels"] and lane["median_depth_change_mm"] > 85 and
          lane["mean_press_mm"] > 120 and control["mean_press_mm"] == 0 and
          control["median_depth_change_mm"] == 0 and control["rgb_depth"] < .001*control["pixels"],
          "No localized RGB and depth response")
    check(lane["clip_mae_tracked"]*2 < lane["clip_mae_clean"] and
          lane["clip_mae_clean"] > 2*control["clip_mae_clean"] and
          abs(control["clip_mae_clean"]-control["clip_mae_tracked"]) < .1,
          "The compressed clip does not resolve the track")
    final = marked.parent/"gaze"
    _, _, persisted = metric_rows(final, read(final))
    y, x = np.where(grid > .15)
    centers = (np.stack((x, y), axis=1)+.5)*.25-32
    distance = np.linalg.norm(centers[:, None]-hits, axis=2).min(axis=1)
    check(len(x) > 25 and distance.max() <= .28 and (persisted[y, x] > .1).all(),
          "Unrelated or transient footprints")
    return dict(**measurements, valid=len(ids), persistent_cells=len(x), tick=a["motion_tick"],
                retained_s=(read(final)["motion_tick"]-a["motion_tick"])/60,
                peak_cell_distance_m=float(distance.max()), rgb_changed=int((rgb > 0).sum()))


def view(folder, index=0):
    return folder/f"view-{index}"


def ids(folder, size=(540, 960)):
    return plane(folder, "id.u32.bin", "<u4", size)


def contrast(a, b, name="rgb"):
    return np.abs(decoded(a/(name+".png")).astype(np.int16)-decoded(b/(name+".png"))).max(axis=-1)


def light_pixels(folder, disabled, actor):
    # Separate the three light sources in linear HDR, before the highlight
    # roll-off can turn a cyan eye into an almost white display pixel.
    check(np.array_equal(ids(disabled), ids(folder)) and
          sha(folder/"depth.f32.bin") == sha(disabled/"depth.f32.bin"), "Mismatched lighting views")
    on, off = [plane(p, "hdr.rgba16f.bin", "<f2", (*actor.shape, 4))[actor, :3].astype(np.float32)
               for p in (folder, disabled)]
    r, g, b = (on-off).T
    return dict(eyes=int(((b > 1) & (g > .8) & (r < .3)).sum()),
                visor=int(((b > .015) & (b < .04) & (g > .01) & (r < .005)).sum()),
                signal=int(((r > .8) & (g > .1) & (b < .03)).sum()))


def lighting(root):
    main = root/"coat"
    report = read(main)
    check(report["samples"] == 4 and report["robot"]["emissive_triangles"] > 0 and
          report["robot"]["map_bytes"] == 349524 and report["character"] == "robot" and
          all(report[k] for k in ("shadows", "gtao", "agx", "reflections", "specular")),
          "Inactive PBR path")
    lights = {}
    for n, label in enumerate(("front", "side", "three-quarter")):
        folder = view(main, n)
        image = ids(folder)
        mask = image == ACTOR
        entry = report["views"][n]
        check(int(mask.sum()) == entry["visible_pixels"][str(ACTOR)] > 30000 and
              (ids(root/"portrait"/label, (1080, 1920)) == ACTOR).sum() > 125000 and
              read(root/"portrait"/label)["camera_pose"] == entry["camera_pose"],
              f"Missing calibrated {label}")
        depth = plane(folder, "depth.f32.bin", "<f4", mask.shape)
        lights[label] = light_pixels(folder, view(root/"no-lights", n), mask)
        for channel in ("albedo", "normal", "roughness", "shadow", "gtao", "lighting"):
            check(np.ptp(decoded(folder/(channel+".png"))[mask]) > 25, f"Empty {channel} pass")
        check(depth[mask].min() > .5 and np.ptp(depth[mask]) > .3, "Missing rigid depth")
    front = view(main)
    mask = ids(front) == ACTOR
    check(lights["front"]["eyes"] > 350 and lights["front"]["visor"] > 4000 and
          min(lights[label]["signal"] for label in ("side", "three-quarter")) > 8,
          "Missing emissive eyes, glass or boom lights")
    counts = {"emissive_pixels": lights}
    for key, alt, channel in (("lights", "no-lights", "rgb"), ("enamel", "no-coat", "albedo"),
                              ("roughness", "no-coat", "roughness"), ("pbr", "no-coat", "rgb"),
                              ("occlusion", "no-ao", "rgb"), ("shadow", "no-shadow", "rgb")):
        other = view(root/alt)
        check(np.array_equal(ids(front), ids(other)) and
              sha(front/"depth.f32.bin") == sha(other/"depth.f32.bin") and
              report["world_hash"] == read(root/alt)["world_hash"], "Geometry changed in light control")
        counts[key] = int((mask & (contrast(front, other, channel) > 8)).sum())
    blank = view(root/"no-actor")
    ground = (ids(front) == 1) & (ids(blank) == 1)
    counts["cast_shadow"] = int((ground & (contrast(front, blank, "shadow") > 8) &
                                 (contrast(front, blank) > 8)).sum())
    check(not (ids(blank) == ACTOR).any() and counts["lights"] > 2000 and counts["enamel"] > 300 and
          counts["roughness"] > 30000 and counts["pbr"] > 8000 and counts["occlusion"] > 1000 and
          min(counts["shadow"], counts["cast_shadow"]) > 3000, "Missing lighting response")
    return counts


def reflection(root):
    paths = [root/name for name in ("lake", "lake-empty", "direct", "direct-empty")]
    checks = [read(p) for p in paths]
    camera = checks[0]["views"][1]["camera_pose"]
    for i, row in enumerate(checks):
        safe_gpu(row)
        check(row["world_hash"] == checks[0]["world_hash"] and row["motion_tick"] == 392 and
              row["robot"]["joints"] == checks[0]["robot"]["joints"] and
              row["robot"]["planks"] == checks[0]["robot"]["planks"] and
              row["views"][1]["camera_pose"] == camera and row["robot"]["visible"] == (i % 2 == 0) and
              row["reflections"] == (i < 2) and row["water"] and row["caustics"] and row["refraction"],
              "Unmatched mirror negative")
    bridge = checks[0]["bridges"][0]["planks"]
    check(len(bridge) == 6 and all(not beam["fracture_tick"] and
          checks[0]["views"][2]["visible_pixels"][str(beam["id"])] > 80 for beam in bridge) and
          10 < checks[0]["bend_mm"] < 65, "No intact loaded bridge in the wide shot")
    a, b, c, d = [view(p, 1) for p in paths]
    common = np.logical_and.reduce([ids(p) == 2 for p in (a, b, c, d)])
    reflected = contrast(a, b) > 8
    direct = contrast(c, d) > 8
    actual = int((common & reflected & ~direct).sum())
    check(common.sum() > 150000 and actual > 1500 and (common & direct).sum() < actual*.05,
          "Robot missing from the planar reflection")
    return dict(mirror_pixels=actual, direct_control=int((common & direct).sum()),
                water_pixels=int(common.sum()), loaded_mm=checks[0]["bend_mm"])


def look(left, right):
    eyes = []
    angles = []
    for path in (left, right):
        shot = read(path/"front")
        head = shot["robot"]["joints"]["Head"]["xyzw"]
        x, y, z, w = head
        angles.append(math.degrees(math.atan2(2*(w*z-x*y), 1-2*(x*x+z*z))))
        mask = ids(path/"front", (1080, 1920)) == ACTOR
        rgb = decoded(path/"front/scene.png").astype(np.int16)
        light = mask & (rgb[:, :, 1]-rgb[:, :, 0] > 18) & (rgb[:, :, 2] > 175)
        check(light.sum() > 900 and .68 < abs(read(path/"orbit")["robot"]["head_rad"]) < 1.09,
              "Missing eye light or mouse follow")
        eyes.append(float(np.nonzero(light)[1].mean()))
    a, b = read(left/"front"), read(right/"front")
    check(a["camera_pose"] == b["camera_pose"] and a["motion_tick"] == b["motion_tick"] and
          a["robot"]["joints"]["Chest"] == b["robot"]["joints"]["Chest"] and
          angles[0] > 20 and angles[1] < -20 and eyes[0]-eyes[1] > 75,
          "Head and eye centroid must move at fixed camera and torso")
    return dict(yaw_deg=angles, eye_x=eyes, eye_shift_px=eyes[0]-eyes[1])


def gait(folder):
    shots = {name: read(folder/name)["robot"] for name in
             ("standing", "walking", "counter", "sprinting", "swing", "rest", "jump", "landing", "settled")}
    walk, run = shots["walking"], shots["sprinting"]
    check(all(run[key] > walk[key]*1.18 for key in ("speed_m_s", "lean_rad", "step_m")) and
          abs(run["boom_rad"]) > 1.4*abs(walk["boom_rad"]) and
          shots["swing"]["boom_rad"] < -.7 and shots["counter"]["boom_rad"] > .4 and
          shots["standing"]["speed_m_s"] == shots["rest"]["speed_m_s"] == 0 and
          not shots["jump"]["grounded"] and shots["landing"]["grounded"] and
          shots["jump"]["position_m"][2]-shots["rest"]["position_m"][2] > .24,
          "Missing animated posture, jump or landing")
    for name in ("walking", "counter", "sprinting", "swing"):
        a = shots[name]
        # During this rightward traverse, check opposite world-space swings
        # of the paired elbows and of the ipsilateral arm and ankle.
        joints = a["joints"]
        def forward(joint):
            return joints[joint]["position_m"][0]
        arm = forward("Elbow.L")-forward("Boom.L")
        other = forward("Elbow.R")-forward("Boom.R")
        foot = forward("Ankle.L")-forward("Ankle.R")
        check(arm*other < 0 and arm*foot < 0, "Broken contralateral gait")
    return {name: {key: a[key] for key in ("tick", "speed_m_s", "step_m", "lean_rad",
                                          "boom_rad", "elbow_rad", "grounded")}
            for name, a in shots.items()}


def resets(folder):
    base = read(folder/"base")
    report = read(folder)
    check(report["preview_cycles"] == 10 and not report["playing"] and
          "grass.std430.bin" in base["hashes"] and "meadow-depth.f32.bin" in base["hashes"] and
          len(base["robot"]["planks"]) == 6, "Missing complete stopped state")
    live = read(folder/"loaded-0")
    for i in range(10):
        loaded, restored = read(folder/f"loaded-{i}"), read(folder/f"reset-{i}")
        check(loaded["playing"] and loaded["robot"]["bend_mm"] > 10 and loaded["motion_tick"] > 300
              and loaded["hashes"]["meadow-depth.f32.bin"] != base["hashes"]["meadow-depth.f32.bin"]
              and loaded["hashes"]["scene.png"] != base["hashes"]["scene.png"] and
              loaded["robot"] == live["robot"] and loaded["hashes"] == live["hashes"],
              f"Inactive or non-repeatable crossing {i}")
        for key in ("robot", "hashes", "revision", "world_hash", "visible_world_hash", "camera_pose",
                    "motion_tick", "grass", "meadow", "playing", "fractures"):
            check(restored[key] == base[key], f"Stop {i} did not restore {key}")
    return dict(cycles=10, world_hash=base["world_hash"], restored=base["hashes"],
                loaded_mm=live["robot"]["bend_mm"], tick=live["motion_tick"])
