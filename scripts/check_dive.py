#!/usr/bin/env python3
"""Verify a continuous TAA dive, its no-history control and the full-exposure film."""
import argparse
import hashlib
import json
import math
from pathlib import Path

import numpy as np

from editor_window import safe_gpu
from verify_gpu import check

W, H, N = 1920, 1080, 480
LEVEL = -.96  # Metres, authored level of the connected pond at the dive site.


def load(folder, taa, automatic):
    data = json.loads((folder/"report.json").read_text())
    safe_gpu(data, data["validate_sync"])
    check(data["exit_code"] == 0 and data["render_target"] == "scene" and
          data["render_width"] == W and data["render_height"] == H and data["samples"] == 1 and
          len(data["views"]) == N and data["film_fps"] == 60 and data["taa"] == taa and
          data["taa_frames"] + data["taa_resets"] == N*taa and
          data["auto_exposure"] == automatic and not data["contact_waves"] and
          all(data[k] for k in ("playing", "scan", "water", "wind", "reflections", "refraction",
                                "absorption", "sky", "gi", "fog", "bloom", "pcss", "contact_shadows")),
          f"Incomplete dive or inactive workload in {folder}")
    raw = np.memmap(folder/"frames.rgba", np.uint8, "r").reshape(N, H, W, 4)
    for i, row in enumerate(data["views"]):
        check(row["rgba_sha256"] == hashlib.sha256(raw[i]).hexdigest() and
              row["motion_tick"] == i and abs(row["water_level_m"] - LEVEL) < 1e-6 and
              row["fog_froxels"] > 0 and row["bloom_levels"] == 4 and
              row["exposure_samples"] == 4096*automatic, f"Stale or inactive frame {folder}/{i}")
    return data, raw


def boundary(row):
    # Intersect the actual camera's near plane with the independently authored
    # horizontal water plane. Pixel centres lie half a pixel inside the frame.
    pose = row["camera_pose"]
    eye = np.array(pose["eye_m"])
    ray = np.array(pose["target_m"]) - eye
    ray /= np.linalg.norm(ray)
    half_height = math.tan(math.radians(pose["vertical_fov_deg"])*.5)
    up_z = math.hypot(*ray[:2])
    y = H/2 * (1 + (ray[2] + (eye[2]-LEVEL)/pose["near_m"]) / (up_z*half_height))
    expected = min(H, max(0, y))
    wet = np.array(row["wet_per_row"])
    check(wet.shape == (H,) and ((wet == 0) | (wet == W)).all() and (np.diff(wet) >= 0).all(),
          "Broken or doubled waterline")
    edge = H - int(np.count_nonzero(wet))
    under = eye[2] < row["water_level_m"]
    check(row["submerged_pixels"] == under*W*H, "GPU eye medium disagrees with local level")
    guarded = row["guarded_pixels"] == W*H
    check(row["guarded_pixels"] in (0, W*H) and (guarded or expected in (0, H)) and
          (not guarded or row["accepted_pixels"] == 0), "TAA history reached the split")
    return under, guarded, edge, abs(edge-expected)


def track(data, frames, hold, control=None):
    rows = data["views"]
    underwater, errors, held_errors = [], [], []
    split = guarded = compared = changed = accepted = retained = black = 0
    dry_deltas = []
    for i, row in enumerate(rows):
        under, guard, edge, error = boundary(row)
        underwater.append(under)
        errors.append(error)
        accepted += row["accepted_pixels"]
        if guard:
            retained += row["accepted_pixels"]
        rgb = frames[i, :, :, :3]
        black += int(np.count_nonzero(rgb.max(axis=(1, 2)) <= 12))
        split += 0 < edge < H
        guarded += guard
        if i in hold:
            check(row["camera_pose"] == rows[hold.start]["camera_pose"] and edge == H//2,
                  f"Missing half-immersed hold at frame {i}")
            # Test the displayed edge too. Average across the frame to avoid
            # confusing a local rock or bridge silhouette with the interface.
            band = rgb[edge-5:edge+5].astype(np.int16)
            step = abs(np.diff(band, axis=0)).max(axis=2).mean(axis=1)
            check(step.max() > 8, f"No visible waterline at frame {i}")
            held_errors.append(abs(int(step.argmax())-4))
        if control is not None:
            reference = control[0]["views"][i]
            check(row["camera_pose"] == reference["camera_pose"], "Control camera mismatch")
            same = row["rgba_sha256"] == reference["rgba_sha256"]
            if guard:
                # Require exact agreement on the entire wet region and across
                # the split, including eight rows on the dry side. Record any
                # differences farther into the air, even a single code value.
                start = max(0, edge-8)
                if not same:
                    delta = abs(frames[i].astype(np.int16)-control[1][i])
                    check(not delta[start:].any() and delta.max() <= 1,
                          f"Residual TAA contribution on guarded frame {i}")
                    dry_deltas.append(dict(frame=i, pixels=int(delta.any(axis=2).sum()),
                                           closest_row_distance=int(edge-np.nonzero(delta)[0].max())))
                compared += W*(H-start)
            else:
                changed += not same
    switches = (np.flatnonzero(np.diff(underwater)) + 1).tolist()
    check(len(switches) == 2 and not underwater[0] and split > len(hold),
          f"Invalid crossing or hold: {switches}, {split} split frames")
    check(max(errors + held_errors) <= 1 and black == 0,
          f"Mask/RGB edge errors {max(errors)}/{max(held_errors)} px, {black} empty rows")
    check(accepted > 0 and guarded < N and (control is None or changed > 0),
          "TAA never active away from the split")
    deep = [row for row in rows if row["camera_pose"]["eye_m"][2] < LEVEL-.6]
    check(len({row["rgba_sha256"] for row in deep if row["water_pixels"] > W*H/2}) >= 10,
          "No moving underwater view")
    return dict(frames=N, hold_frames=len(hold), hold_s=len(hold)/60, medium_switches=switches,
                split_frames=split, guarded_frames=guarded, accepted_pixels=accepted,
                max_edge_error_px=max(errors), held_rgb_edge_error_px=max(held_errors),
                black_rows=black, history_pixels_in_guard=retained, matched_no_taa_pixels=compared,
                dry_one_code_deltas=dry_deltas, changed_outside_guard_frames=changed)


def measure(on, off, film):
    test, frames = load(on, True, False)
    control, control_frames = load(off, False, False)
    clip, video = load(film, True, True)
    check(test["validate_sync"] and
          len({(d["hashes"]["binary"], d["world_hash"]) for d in (test, control, clip)}) == 1,
          "Mismatched scene or build, or missing sync validation")
    return dict(binary=test["hashes"]["binary"], world_hash=test["world_hash"],
                paired=track(test, frames, range(60, 300), (control, control_frames)),
                film=track(clip, video, range(102, 138)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("on", "off", "film"):
        parser.add_argument(name, type=Path)
    try:
        print(json.dumps(measure(**vars(parser.parse_args())), indent=2, allow_nan=False))
    except (OSError, KeyError, ValueError, RuntimeError) as error:
        print(error)
        raise SystemExit(3)
