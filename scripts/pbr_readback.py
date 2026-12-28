"""Recompute the two-sided calibration and X11 checks from saved pixels, without a display."""
import json

import numpy as np
from PIL import Image, ImageFilter

from setup_deps import require


def matches_scene(frame, target):
    # Exclude only the toolbar, revision badge and play-mode mouse hint. A mid-screen match can hide
    # a torn exposure change at either edge of the mapped X11 client.
    regions = (np.s_[:12], np.s_[12:60, 600:], np.s_[60:475],
               np.s_[475:530, 325:434], np.s_[475:530, 586:], np.s_[475:492, 434:586],
               np.s_[526:530, 434:586], np.s_[530:], np.s_[:, :12])
    return frame.shape == target.shape == (540, 960, 3) and all(
        np.array_equal(frame[region], target[region]) for region in regions)


def dimmed_scene(frame, target):
    # Every scanline includes scene pixels to the right of the toolbar.
    return (frame.shape == target.shape == (540, 960, 3) and
            np.all(frame[:, 600:].mean((1, 2)) + 8 < target[:, 600:].mean((1, 2))))


def gray_card(proof, reference):
    """Measure front and rear independently, excluding mixed MSAA edges."""
    target = json.loads((reference / "cycles.json").read_text())
    rows = []
    for label in ("before", "after", "sun-15", "sun-10"):
        report = json.loads((proof / label / "report.json").read_text())
        faces = []
        for index, key in ((0, "camera"), (2, "rear_camera")):
            folder = proof / label / f"view-{index}"
            pose = report["views"][index]["camera_pose"]
            require(all(np.allclose(pose[k+"_m"], np.array(target[key][k+"_mm"])/1000)
                        for k in ("eye", "target")) and
                    pose["vertical_fov_deg"] == target[key]["vertical_fov_deg"], "card camera mismatch")
            ids = np.fromfile(folder / "id.u32.bin", "<u4").reshape(540, 960)
            mask = Image.fromarray(ids == report["object_ids"]["gray"]).convert("L")
            core = np.asarray(mask.filter(ImageFilter.MinFilter(5))) != 0
            require(core.sum() > 1000, "gray card not visible")

            def pixels(path):
                with Image.open(path) as image:
                    return np.asarray(image.convert("RGB"))[core].astype(np.float64)

            normal = pixels(folder / "normal.png")
            expected = [127.5, 0 if index == 0 else 255, 127.5]
            require(np.max(abs(normal-expected)) <= 1, "wrong gray card normal")
            require(np.max(abs(pixels(folder / "albedo.png")-118)) <= 1, "wrong gray card reflectance")
            shadow = pixels(folder / "shadow.png")
            require(np.median(shadow) > 245 if index == 0 else not shadow.any(),
                    "wrong gray card sun visibility")
            rgb = pixels(folder / "rgb.png")
            light = pixels(folder / "lighting.png")
            result = {"view": index, "pixels": int(core.sum()), "normal_rgb8": normal.mean(0).tolist(),
                      "sun_visibility": float(shadow.mean()/255), "mean_rgb8": rgb.mean(0).tolist(),
                      "lighting_rgb8": light.mean(0).tolist()}
            if label == "before":
                direct = proof / "sky-off" / f"view-{index}" / "hdr.rgba16f.bin"
                # Accumulate half-float samples in double precision for a
                # reproducible comparison against the sealed card report.
                sun = np.fromfile(direct, "<f2").reshape(540, 960, 4)[core, :3].astype(np.float64)
                require(np.min(sun) > 0 if index == 0 else not sun.any(), "gray card direct light leak")
                result["direct_rgb"] = sun.mean(0).tolist()
                path = reference / ("cycles.png" if index == 0 else "cycles-rear.png")
                result["cycles_mae_rgb8"] = float(abs(rgb - pixels(path)).mean())
                require(result["cycles_mae_rgb8"] < 12, "gray card differs from Cycles")
            faces.append(result)
        for field in ("mean_rgb8", "lighting_rgb8"):
            require(0 < np.mean(faces[1][field]) < .6*np.mean(faces[0][field]),
                    "back of gray card must receive only indirect light")
        rows.append({"capture": label, "front": faces[0], "rear": faces[1]})
    return rows
