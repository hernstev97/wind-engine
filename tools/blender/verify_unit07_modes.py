"""Verify equipped unit-07 GLBs in engine coordinates, including motion and tool alignment."""

import argparse
import json
import sys
from itertools import pairwise
from pathlib import Path

import numpy as np
from unit07_deployment import (
    MOUNTS,
    SWAP,
    TOOL_MOUNTS,
    shell_forms,
    shell_pairs,
    switched_finish,
)
from unit07_shots import HERO
from verify_unit07 import (
    DEFAULT,
    GLB,
    SPEC,
    check_axes,
    floor_bound,
    free_radius,
    jaw_sign,
    journal_fit,
    khronos,
    pivots,
    require,
    rotations,
    sha,
    verification_report,
    xyz,
)

MODES = ("combat", "flight", "terraforming")
DIRECTORY = DEFAULT.parent / "modes"
EXTRA_JOINTS = {
    "combat": {
        "Emitter": "Palm.R",
        "Barrier": "Palm.L",
        **{k: v[0] for k, v in (MOUNTS | TOOL_MOUNTS).items()},
    },
    "flight": {},
    "terraforming": {
        "Applicator": "Palm.L",
        "Rotor": "Applicator",
        "Supply": "Applicator",
        "Discharge": "Pelvis",
        "Deposit": "Discharge",
    },
}
HANDLES = {
    "combat": {"emitter_grip": "R", "barrier_grip": "L"},
    "flight": {},
    "terraforming": {"applicator_front_grip": "R", "applicator_rear_grip": "L"},
}
CLODS = tuple(f"clod_{i:02}" for i in range(120))
PLUMES = ("halo", "exhaust", "jet", "hot_core", "corona", "arc")
DUST = tuple(f"dust_{i:02}" for i in range(12))
LIMBS = {f"{joint}.{side}" for side in "LR" for joint in ("Hip", "Knee", "Ankle", "Boom", "Elbow", "Palm")}
TRACKS = {
    "combat": {"Root", "Chest", *LIMBS, *MOUNTS, *TOOL_MOUNTS},
    "flight": {"Root", "Pelvis", "Chest", *LIMBS},
    "terraforming": {"Chest", "Discharge", "Rotor", "Supply", *CLODS, *DUST},
}
BLINKS = {"combat": [9], "flight": [13, 63], "terraforming": [17, 47, 78]}
POINTERS = {
    "baseColorFactor": ("pbrMetallicRoughness/baseColorFactor", "VEC4"),
    "emissiveFactor": ("emissiveFactor", "VEC3"),
    "emissiveStrength": ("extensions/KHR_materials_emissive_strength/emissiveStrength", "SCALAR"),
}
TRANSLATED = {"Root", "Supply", *CLODS, *DUST, *MOUNTS, *TOOL_MOUNTS}


def orientation(name, q):
    norm = np.linalg.norm(q, axis=1, keepdims=True)
    require(q.shape[1] == 4 and np.allclose(norm, 1, atol=1e-5), f"{name}: quaternion")
    unit = q / norm
    return rotations(*xyz(unit).T, unit[:, 3])


class ModeGLB(GLB):
    """The rig has its original joint offsets but starts in a non-neutral pose."""

    def __init__(self, path):
        self.rotation = {}
        self.translation = {}
        self.pointers = {}
        super().__init__(path)
        self.nodes = dict(zip(self.names, self.doc["nodes"]))

    def check_transform(self, name, node):
        require(node.get("scale", [1] * 3) == [1] * 3, f"{name}: scaling")
        q = np.array([node.get("rotation", [0, 0, 0, 1])])
        self.rotation[name] = np.broadcast_to(orientation(name, q), (96, 3, 3))

    def pointer(self, target, output, default, interpolation):
        path = target["extensions"]["KHR_animation_pointer"]["pointer"].split("/")
        prop = path[-1]
        require(prop in POINTERS and path[1] == "materials", "unexpected material track")
        suffix, shape = POINTERS[prop]
        require("/".join(path[3:]) == suffix and "node" not in target, "malformed material pointer")
        materials = self.doc["materials"]
        index = int(path[2])
        require(0 <= index < len(materials), "material index")
        name = materials[index]["name"]
        step = prop == "baseColorFactor" and switched_finish(name)
        require(interpolation == ("STEP" if step else "LINEAR"), f"{name}: wrong material interpolation")
        data = self.read(output, shape)
        key = (name, prop)
        require(
            key not in self.pointers and len(data) == 96 and np.ptp(data, axis=0).max() > 1e-5,
            f"{name}: duplicate, truncated or static {prop}",
        )
        require(
            data.min() >= 0 and data.max() <= (32 if prop == "emissiveStrength" else 1), f"{name}: {prop} range"
        )
        owner = materials[index]
        for field in path[3:]:
            owner = owner[field]
        require(np.allclose(data[default], owner, atol=1e-5), f"{name}: {prop} fallback")
        self.pointers[key] = data

    def alpha(self, name):
        key = (name, "baseColorFactor")
        require(key in self.pointers, f"{name}: missing opacity control")
        mat = next(m for m in self.doc["materials"] if m["name"] == name)
        require(mat.get("alphaMode") == "BLEND", f"{name}: opacity disabled")
        return self.pointers[key][:, 3]

    def optics(self, mode):
        for side in "LR":
            require(self.slots["eye." + side] == {"Cyan", "Iris near", "Iris middle", "Iris tips"}, "eye banks")
        for stage, name in enumerate(("Iris tips", "Iris middle", "Iris near")):
            alpha = self.alpha(name)
            for frame in BLINKS[mode]:
                require(
                    alpha[frame - 1] < 0.002 and alpha[frame - 4] > 0.99 and alpha[frame + 3] > 0.99,
                    "missing blink",
                )
            if mode == "combat":
                require(alpha[30 + stage] > 0.99 and np.all(alpha[31 + stage :] < 0.001), "visor shutdown")
        if mode == "combat":
            require(
                np.all(self.alpha("Cyan")[:34] > 0.99) and np.all(self.alpha("Cyan")[34:] < 0.001), "alert slit"
            )
            for side in "LR":
                require(
                    self.slots["focus." + side] == {"Focus"} and self.parent["focus." + side] == "Head",
                    "focus display",
                )
            require(
                np.all(self.alpha("Focus")[:35] < 0.001) and np.all(self.alpha("Focus")[35:] > 0.99),
                "late focus",
            )
            power = self.pointers["Focus", "emissiveStrength"][:, 0]
            require(power[36] > 5 and power[56] > 3 and power[70] > 3, "missing visor response")

    def read_motion(self, mode):
        require(len(self.doc["animations"]) == 1, "expected one clip")
        clip = self.doc["animations"][0]
        require(clip["name"] == "unit-07", "wrong animation")
        seen = set()
        default = 50 if mode == "combat" else 0
        for channel in clip["channels"]:
            target = channel["target"]
            j = channel["sampler"]
            require(0 <= j < len(clip["samplers"]), "animation index")
            data = clip["samplers"][j]
            t = self.read(data["input"], "SCALAR").ravel()
            require(
                len(t) == 96 and np.allclose(t, np.arange(96) / 24),
                f"{mode}: timebase",
            )
            if target["path"] == "pointer":
                self.pointer(target, data["output"], default, data["interpolation"])
                continue
            require(data["interpolation"] == "LINEAR", f"{mode}: wrong transform interpolation")
            i = target["node"]
            require(0 <= i < len(self.names), "animation target")
            name = self.names[i]
            require(name not in seen, f"{name}: duplicate track")
            seen.add(name)
            translation = name in TRANSLATED
            require(target["path"] == ("translation" if translation else "rotation"), f"{name}: wrong track")
            values = self.read(data["output"], "VEC3" if translation else "VEC4")
            require(
                len(values) == 96 and np.ptp(values, axis=0).max() > 0.001, f"{name}: static or missing samples"
            )
            if translation:
                self.translation[name] = xyz(values) * 1000
                require(
                    np.allclose(self.translation[name][default], self.offset[name], atol=0.001),
                    f"{name}: default offset",
                )
            else:
                r = orientation(name, values)
                require(np.allclose(self.rotation[name][0], r[default], atol=1e-5), f"{name}: default rotation")
                self.rotation[name] = r
        require(seen == TRACKS[mode] | {"Head", "Antenna"}, f"{mode}: animation targets")
        self.optics(mode)
        # GLB.visit inserts parents before their children.
        self.world = {"World": np.broadcast_to(np.eye(4), (96, 4, 4))}
        for name, parent in self.parent.items():
            local = np.tile(np.eye(4), (96, 1, 1))
            local[:, :3, :3] = self.rotation[name]
            local[:, :3, 3] = self.translation.get(name, self.offset[name])
            self.world[name] = self.world[parent] @ local

    def rig(self, mode, base, joints):
        require(self.nodes["Root"]["extras"]["loadout"] == mode, "mode tag")
        require(
            set(self.parent) - set(self.points) == set(joints) | set(EXTRA_JOINTS[mode]), "unrecognized socket"
        )
        for part, parent in base["parts"].items():
            require(part in self.points and self.parent[part] == parent, f"{part}: changed rig")
        for name, parent in EXTRA_JOINTS[mode].items():
            require(self.parent[name] == parent, f"{name}: wrong equipment socket")
        errors = []
        for name, (parent, position, axes) in joints.items():
            require(
                self.parent[name] == parent and self.nodes[name]["extras"]["rotation_axes"] == axes,
                f"{name}: hierarchy or axes",
            )
            # Undo the pose by summing unrotated offsets, excluding Root locomotion.
            errors.append(np.linalg.norm(self.position[name] - self.position["Root"] - position))
            require(errors[-1] < 0.001, f"{name}: pivot drift")
            r = self.rotation[name]
            if name.startswith("Jaw"):
                angle = np.deg2rad(jaw_sign(name) * (147 if mode == "flight" else 0))
                c, s = np.cos(angle), np.sin(angle)
                require(np.allclose(r, [[c, 0, s], [0, 1, 0], [-s, 0, c]], atol=1e-5), f"{name}: jaw angle")
            else:
                check_axes(name, r, axes)
        return round(float(max(errors)), 7)

    def vertices(self, name, relative_to=None):
        mat = self.world[name]
        if relative_to:
            mat = np.linalg.inv(self.world[relative_to]) @ mat
        return self.points[name] @ mat[:, :3, :3].transpose(0, 2, 1) + mat[:, None, :3, 3]

    def bounds(self, mode):
        low, high = np.full(3, np.inf), np.full(3, -np.inf)
        for name in self.points:
            p = self.vertices(name)
            low = np.minimum(low, p.min(axis=(0, 1)))
            high = np.maximum(high, p.max(axis=(0, 1)))
            require(p[:, :, 2].min() > -0.001, f"{name}: below ground")
            if name.startswith(("sole_fore.", "sole_heel.")):
                if mode == "flight":
                    require(p[:, :, 2].min() > 180, f"{name}: insufficient lift")
                else:
                    # In combat a tiny vertical correction (under 40 microns)
                    # keeps the interpolated SLERP chords above the floor.
                    require(
                        np.all((np.abs(p[:, :, 2]) < (0.04 if mode == "combat" else 0.01)).sum(axis=1) >= 4),
                        f"{name}: planted sole",
                    )
                    require(np.ptp(p[:, :, :2], axis=0).max() < 0.002, f"{name}: sliding sole")
        root = self.world["Root"][:, :3, 3]
        if mode == "flight":
            require(
                np.allclose(root[[0, 23, 47, 71, 95], 2], [220, 246, 220, 202, 220], atol=0.001), "hover cycle"
            )
            require(
                abs(root[:, 0]).max() < 0.001
                and np.allclose(root[[0, 24, 63, 95], 1], [0, -188, 73, 0], atol=0.001),
                "flight path",
            )
            for k in self.world:
                require(np.allclose(self.world[k][0], self.world[k][-1], atol=0.001), f"{k}: flight loop")
        elif mode == "combat":
            require(
                np.allclose(root[[6, 35], 2], [-92, -124], atol=0.04)
                and np.allclose(np.ptp(root, axis=0), [23, 12, 32], atol=0.04),
                "weight transfer",
            )
        else:
            require(np.allclose(root, [0, 0, -60], atol=0.001), "stance")
        return {"min": low.round(3).tolist(), "max": high.round(3).tolist()}

    def grips(self, mode):
        gaps = []
        for bar, side in HANDLES[mode].items():
            hand = "Palm." + side
            center = (np.linalg.inv(self.world[hand]) @ self.world[bar])[:, :3, 3]
            require(np.allclose(center, [0, -71, -129.5], atol=0.002), f"{bar}: off-center grip")
            rail = self.vertices(bar, hand)
            require(np.allclose(np.ptp(rail[:, :, 1], axis=1), 130, atol=0.01), f"{bar}: grip alignment")
            for kind in ("outer", "inner"):
                pad = self.vertices(f"grip_pad_{kind}.{side}", hand)
                sign = pad[:, :, 0].mean().item()
                distance = (np.sign(sign) * pad[:, :, 0]).min(axis=1) - (np.sign(sign) * rail[:, :, 0]).max(
                    axis=1
                )
                require(np.all((distance > 0.1) & (distance < 0.46)), f"{bar}: grip pad gap")
                gaps.extend(distance.tolist())
        return [round(min(gaps), 4), round(max(gaps), 4)] if gaps else None

    def equipment(self, mode):
        mats = {m["name"]: m for m in self.doc["materials"]}

        def finish(name, material, owner):
            require(self.slots[name] == {material} and self.parent[name] == owner, f"{name}: mount or finish")

        def transparent(material):
            mat = mats[material]
            require(
                mat["alphaMode"] == "BLEND" and "baseColorTexture" in mat["pbrMetallicRoughness"],
                f"{material}: missing alpha map",
            )

        if mode == "combat":
            finish("shield", "Field / Hex field", "Projector")
            transparent("Field / Hex field")
            finish("shield_lattice", "Field / Hex light", "Projector")
            transparent("Field / Hex light")
            require(self.pointers["Field / Hex light", "emissiveStrength"][50, 0] > 1.0, "unlit lattice")
            for suffix, side in (("1", "L"), ("-1", "R")):
                require(
                    self.parent.get("mantle_bearing_" + suffix) == "Armor.Breast." + side, "incomplete breast"
                )
                ridge = "collar_ridge_" + suffix
                require(
                    self.parent.get(ridge) == "Armor.Breast." + side
                    and np.ptp(self.points[ridge][:, 0]) >= 85
                    and np.ptp(self.points[ridge][:, 2]) >= 80,
                    "short collar ridge",
                )
                spar = "crest_spar." + side
                finish(spar, f"Crest.{side} / Graphite", "Armor.Crest." + side)
                require(np.ptp(self.points[spar][:, 2]) > 165, "short inner shoulder guard")
                stripe = "helm_band_" + suffix
                require(
                    self.parent.get(stripe) == "Armor.Helmet"
                    and "Helmet / Safety orange" in self.slots[stripe]
                    and np.ptp(self.points[stripe][:, 1]) > 80,
                    "incomplete helmet stripe",
                )
            for glyph in ("0", "7"):
                finish("plastron_" + glyph, "Plastron / Combat / Inlay", "Armor.Plastron")
            slots = []
            for i in range(3):
                key = f"charge_{i}"
                finish(key, "Emitter / Vent blue", "Emitter")
                slots.append(-self.vertices(key, "Emitter")[50, :, 1])
            require(all(b.min() - a.max() > 12 for a, b in pairwise(slots)), "charge spacing")
            shield = self.vertices("shield", "Barrier")
            width, depth, height = np.ptp(shield, axis=1).min(axis=0)
            require(width > 375 and height > 620 and depth > 34, "short or flat shield")
            stagger = self.world["Ankle.L"][:, 1, 3] - self.world["Ankle.R"][:, 1, 3]
            require(stagger.min() > 180, "guard foot stagger")
            for tool in ("Emitter", "Barrier"):
                for side in range(2):
                    for suffix in ("cheek", "skirt"):
                        key = f"{tool.lower()}_{suffix}_{side}"
                        require(self.parent.get(key) == tool, f"{key}: incomplete hand socket")
            finish("emitter_center", "Emitter / Arc white", "Optic")
            require(mats["Emitter / Arc white"]["emissiveFactor"][2] > 0.9, "emitter not lit")
            r = self.rotation["Elbow.R"]
            pitch = np.rad2deg(np.arctan2(r[:, 2, 1], r[:, 2, 2]))
            require(pitch[55] < pitch[54] - 5 and pitch[69] < pitch[68] - 5, "missing recoil strokes")
            return {
                **self.armor(),
                "guard_height_ratios": {k: round(float(v), 4) for k, v in self.guard_shape().items()},
                "shield_depth_mm": round(float(depth), 3),
                "stance_stagger_mm": round(float(stagger.min()), 3),
            }
        elif mode == "flight":
            for name, length in zip(PLUMES, (589, 581, 527, 362, 555, 132)):
                transparent(name)
                for side in "LR":
                    key = name + "." + side
                    finish(key, name, "Palm." + side)
                    require(self.nodes[key]["extras"]["effect"] == "exhaust", f"{key}: effect flag")
                    p = self.vertices(key, "Palm." + side)
                    require(
                        np.allclose(self.offset[key], [0, -18, -60.7], atol=0.001)
                        and np.allclose(p[:, :, 2].min(axis=1), -length - 60.7, atol=0.001),
                        f"{key}: nozzle alignment",
                    )
                    require(self.world[key][:, 2, 2].min() > 0.89, f"{key}: jet direction")
            for side in "LR":
                require("Ion core" in self.slots["nozzle." + side], "inactive nozzle rim")
                require("Ion core" in self.slots["bell." + side], "inactive flight bell")
                mouth = self.vertices("bell." + side, "Palm." + side)
                require(np.ptp(mouth[:, :, 0], axis=1).min() > 100, "missing flight flare")
            axis = sum(self.world["Palm." + side][:, :3, 2] for side in "LR")
            lateral = np.abs(axis[:, 0])
            require(lateral.max() < 1e-5, "unbalanced hover")
            # Sum thrust along the two exported palm axes. Normalize only
            # after adding the two equal-magnitude force vectors.
            path = self.translation["Root"]
            required = np.diff(np.vstack((path[-2], path, path[1])), n=2, axis=0) * 24**2
            required[:, 2] += 9810
            error = (
                axis / np.linalg.norm(axis, axis=1)[:, None]
                - required / np.linalg.norm(required, axis=1)[:, None]
            )
            deviation = np.rad2deg(2 * np.arcsin(np.linalg.norm(error, axis=1) / 2))
            require(deviation.max() < 0.001, "thrust disagrees with flight path")
            tilt = np.rad2deg(np.arctan2(np.linalg.norm(axis[:, :2], axis=1), axis[:, 2]))
            return {
                "max_net_tilt_deg": round(float(tilt.max()), 5),
                "max_thrust_error_deg": round(float(deviation.max()), 6),
            }
        else:
            finish("hopper", "Hopper glass", "Applicator")
            require(self.parent.get("return_handle") == "Applicator", "missing return handle")
            transparent("Hopper glass")
            for i in range(8):
                finish(f"feed_arc_{i}", "Cyan", "Rotor")
            r = self.rotation["Rotor"]
            angle = np.unwrap(np.arctan2(r[:, 2, 1], r[:, 2, 2]))
            require(
                np.allclose(r[:, 0], [1, 0, 0], atol=1e-5)
                and np.allclose(angle, np.arange(96) * 2 * np.pi / 38, atol=1e-5),
                "feed rotation",
            )
            # A complete revolution preserves the YZ distance to the local X
            # axis. Include the raised markers on the rotating ring in the bore.
            require(np.allclose(self.offset["Rotor"], [-155, 0, 0], atol=0.001), "eccentric rotor")
            throat = min(
                free_radius(self.vertices(key, "Rotor")[0, :, 1:][self.faces[key]])
                for key in ["metering", *(f"feed_arc_{i}" for i in range(8))]
            )
            require(throat > 65, "blocked feed bore")
            angle = np.degrees(np.arcsin(self.world["Applicator"][:, 2, 0]))
            require(np.allclose(angle[24:46], 25, atol=0.001) and np.ptp(angle) > 4, "applicator inclination")
            require(
                np.allclose(self.world["Deposit"][:46], self.world["Applicator"][:46], atol=0.001),
                "supply tracking",
            )
            require(
                np.allclose(self.world["Deposit"][24:], self.world["Deposit"][24], atol=0.001), "moving deposit"
            )
            rise = np.ptp(self.world["Applicator"][45:, 2, 3])
            require(rise > 15, "missing tool recovery")
            front = self.vertices("applicator_front_grip", "Applicator").mean(axis=1)
            rear = self.vertices("applicator_rear_grip", "Applicator").mean(axis=1)
            cap = self.vertices("hopper_lid", "Applicator")
            gap = front[:, 2] - cap[:, :, 2].max(axis=1)
            require(
                np.all((gap > 35) & (gap < 56))
                and np.all(abs(front[:, 0] - 131) < 25)
                and np.all(rear[:, 0] < 530),
                "handle reach",
            )
            feed = self.translation["Supply"]
            level = np.clip((np.arange(96) - 26) / 12, 0, 1) * -20
            require(
                np.allclose(feed[:, :2], 0, atol=0.001) and np.allclose(feed[:, 2], level, atol=0.001),
                "hopper level",
            )
            window = self.vertices("hopper", "Applicator")
            for name in ("hopper_bed", "hopper_fill"):
                q = self.vertices(name, "Applicator")
                require(
                    self.parent[name] == "Supply"
                    and np.all(q.min(axis=1) > window.min(axis=1))
                    and np.all(q.max(axis=1) < window.max(axis=1)),
                    f"{name}: outside hopper",
                )
            return {
                "free_bore_mm": round(throat, 4),
                "inclination_deg": round(float(angle[26]), 3),
                "tool_recovery_mm": round(float(rise), 3),
                "dust_shells": self.airborne(),
                "hopper_drop_mm": round(float(np.ptp(feed[:, 2])), 3),
                **self.soil(),
            }

    def airborne(self):
        for i, k in enumerate(DUST):
            mat = f"Fines {i:02}"
            require(
                self.parent[k] == "Deposit"
                and self.nodes[k]["extras"]["effect"] == "dust"
                and self.slots[k] == {mat},
                f"{k}: fine dust",
            )
            alpha = self.alpha(mat)
            require(
                alpha[:29].max() < 0.001 and alpha[60:].max() < 0.001 and 0.4 < alpha.max() < 0.6, "dust timing"
            )
            require(np.ptp(self.translation[k], axis=0).max() > 45, "static dust")
        return len(DUST)

    def guard_shape(self):
        """Check the assembled kit from the published combat camera in units of visible height."""
        frame, (center, azimuth, elevation, _, _, distance, roll, *_) = HERO["combat"]
        require(frame == 51, "combat study must show the static guard")
        az, el, tilt = np.radians([azimuth, elevation, roll])
        eye = np.array([np.sin(az) * np.cos(el), -np.cos(az) * np.cos(el), np.sin(el)])
        right = np.array([np.cos(az), np.sin(az), 0])
        up = np.cross(eye, right)
        lens = np.column_stack(
            (right * np.cos(tilt) + up * np.sin(tilt), up * np.cos(tilt) - right * np.sin(tilt), eye)
        )
        projected = {}
        for name, points in self.points.items():
            if self.nodes[name].get("extras", {}).get("shell") == "Transit":
                continue
            basis = self.world[name][frame - 1]
            pos = points @ basis[:3, :3].T + basis[:3, 3]
            coords = (pos / 1000 - center) @ lens
            projected[name] = coords[:, :2] / (distance - coords[:, 2:])
        body = np.vstack(list(projected.values()))
        height = np.ptp(body[:, 1])

        def foot(side):
            return np.vstack(
                [
                    p
                    for k, p in projected.items()
                    if k.endswith(side) and k.startswith(("sole_", "toe_", "heel_", "instep.", "spat_", "hub_"))
                ]
            )

        left, right = foot(".R"), foot(".L")
        stance = (right[:, 0].max() - left[:, 0].min()) / height
        interior = (right[:, 0].min() - left[:, 0].max()) / height
        drop = abs(left[:, 1].min() - right[:, 1].min()) / height
        require(0.78 <= stance <= 0.88 and 0.22 <= interior <= 0.28 and drop <= 0.055, "narrow or uneven guard")
        shield = projected["shield_edge"]
        width, length = np.ptp(shield, axis=0) / height
        tip = (body[:, 1].max() - shield[:, 1].min()) / height
        require(0.28 <= width <= 0.32 and 0.65 <= length <= 0.68 and tip <= 0.88, "shield projection")
        rim = self.vertices("shield", "Barrier")[frame - 1]
        lower = rim[rim[:, 2] <= rim[:, 2].min() + 1]
        require(np.ptp(lower[:, 0]) < 30, "blunt shield tip")
        core = np.ptp(projected["emitter_glass"], axis=0).max() / height
        require(0.055 < core <= 0.10, "emitter core diameter")
        for side in (".L", ".R"):
            require(np.ptp(projected["crest" + side][:, 0]) / height >= 0.19, "narrow shoulder crest")
        return {
            "stance": stance,
            "foot_gap": interior,
            "foot_depth": drop,
            "shield_height": length,
            "shield_width": width,
            "shield_tip": tip,
            "emitter_core": core,
        }

    def blue_switch(self):
        """Check replacement coverage on the mesh and the actual PBR property tracks."""
        expected = shell_forms()
        found = {k: obj["extras"]["shell"] for k, obj in self.nodes.items() if "shell" in obj.get("extras", {})}
        require(found == expected, "missing or unexpected combat shell")
        for travel, replacement in shell_pairs():
            rail = self.parent[travel]
            require(
                rail in MOUNTS and all(self.parent[part] == rail for part in replacement),
                f"{travel}: mismatched mounting rail",
            )
        require(
            {self.parent[travel] for travel, _ in shell_pairs()}
            == {
                "Armor." + name
                for name in (
                    "Helmet",
                    "Plastron",
                    "Wing.L",
                    "Wing.R",
                    "Kneecap.L",
                    "Kneecap.R",
                    "Thigh.L",
                    "Thigh.R",
                    "Shin.L",
                    "Shin.R",
                )
            },
            "incomplete shell replacement",
        )
        for part in self.points:
            for mat in self.slots[part]:
                require(switched_finish(mat) == found.get(part), f"{part}: wrong shell material")
        # Sample F35 and F36, including the dark joints and the lacquered
        # visor. The shuttered eye banks and the unlit field have separate gates.
        count = 0
        for mat in self.doc["materials"]:
            key = mat["name"]
            if key.startswith(("Iris ", "Focus", "Cyan", "Field / ")):
                continue
            albedo = self.pointers.get((key, "baseColorFactor"))
            light = self.pointers.get((key, "emissiveFactor"))
            require(albedo is not None and light is not None, f"{key}: incomplete blue flash")
            power = self.pointers.get((key, "emissiveStrength"), 1)
            radiance = light * power
            span = slice(SWAP - 2, SWAP)
            require(
                np.all(albedo[span, 0] < 0.01)
                and np.all(albedo[span, 2] > albedo[span, 1] + 0.05)
                and np.all(radiance[span, 2] > 0.11)
                and np.all(radiance[span, 0] < 0.01)
                and np.all(radiance[span, 1] > 0.15 * radiance[span, 2])
                and np.all(radiance[span, 1] < 0.35 * radiance[span, 2]),
                f"{key}: missing full-body blue flash",
            )
            steady = albedo[50, :3]
            require(
                np.allclose(albedo[:30, :3], albedo[0, :3], atol=1e-5)
                and np.allclose(albedo[42:, :3], steady, atol=1e-5),
                f"{key}: blue spill beyond transition",
            )
            # All finishes return to their starting color except the inner
            # plates, which become graphite beneath the incoming ceramic.
            expected_color = [0.052, 0.047, 0.044] if key.startswith("Liner ") else albedo[0, :3]
            require(np.allclose(steady, expected_color, atol=1e-5), f"{key}: wrong finish after switch")
            if " / " not in key:
                # The pulse must build and decay, including on the visor.
                glow = radiance[:, 2]
                peak = glow[SWAP - 1]
                require(
                    0.1 < glow[32] / peak < 0.96
                    and 0.1 < glow[38] / peak < 0.96
                    and np.all(np.diff(glow[29:35]) > 0)
                    and np.all(np.diff(glow[35:43]) < 0),
                    f"{key}: abrupt or missing discharge",
                )
                require(
                    np.allclose(radiance[:30], 0, atol=1e-5) and np.allclose(radiance[42:], 0, atol=1e-5),
                    f"{key}: residual emission",
                )
            count += 1
        return {
            "combat_shell_meshes": sum(v == "Combat" for v in expected.values()),
            "transit_shell_meshes": sum(v == "Transit" for v in expected.values()),
            "blue_materials": count,
            "shell_switch_frame": SWAP,
        }

    def approach(self, key, owner, vector, birth, latch):
        extra = self.nodes[key]["extras"]
        require(
            (extra["appear"], extra["latch"]) == (birth, latch) and self.parent[key] == owner,
            f"{key}: mounting schedule",
        )
        path = self.translation[key]
        travel = np.linalg.norm(path, axis=1)
        require(
            np.allclose(path[:birth], vector, atol=0.001) and travel[birth - 1] > 100, f"{key}: launch offset"
        )
        axis = np.array(vector) / travel[0]
        along = path @ axis
        bend = np.linalg.norm(path - np.outer(along, axis), axis=1)
        require(
            1.06 < travel[birth - 1 : latch].max() / travel[0] < 1.23
            and 0.53 < along[latch - 6] / travel[0] < 0.65
            and np.allclose(travel[latch - 4], travel[0] * 0.29, atol=0.002)
            and np.allclose(travel[latch - 2], travel[0] * 0.09, atol=0.002)
            and travel[latch - 1] < 0.002
            and 2 < travel[latch] < 5
            and travel[latch + 2 :].max() < 0.002,
            f"{key}: latch or rebound",
        )
        require(
            bend.max() < 30 and bend[latch - 4 :].max() < 0.002 and along.min() > -0.002,
            f"{key}: approach axis",
        )
        if key.startswith(("Armor.Wing", "Armor.Crest", "Armor.Plastron")):
            require(bend.max() > 14, f"{key}: missing arced approach")
        return travel[0]

    def armor(self):
        shells = {"Belt": "chin_shield", "Helmet": "helm_casque", "Plastron": "plastron"}
        for side in "LR":
            for key, part in (
                ("Boot", "toe_cap_0"),
                ("Shin", "greave_field"),
                ("Hub", "hub_joint"),
                ("Spat", "spat_drum"),
                ("Kneecap", "knee_pad"),
                ("Thigh", "cuirass"),
                ("Wing", "guard_plate"),
                ("Crest", "crest"),
            ):
                shells[f"{key}.{side}"] = f"{part}.{side}"
            suffix = "1" if side == "L" else "-1"
            shells[f"Breast.{side}"] = "bib_" + suffix
            shells[f"Collar.{side}"] = "helm_rail_" + suffix
        require(set(MOUNTS) == {"Armor." + k for k in shells}, "combat kit inventory")
        distances = []
        panels = 0
        for key, (owner, vector, birth, latch) in MOUNTS.items():
            label = key.removeprefix("Armor.")
            require(self.parent.get(shells[label]) == key, f"{key}: missing shell")
            distances.append(self.approach(key, owner, vector, birth, latch))
            finishes = set()
            for part in self.points:
                if self.parent.get(part) != key:
                    continue
                panels += 1
                finishes.update(self.slots[part])
            for mat in finishes:
                require(mat.startswith(label + " / "), f"{key}: unswitched panel")
                alpha = self.alpha(mat)
                form = switched_finish(mat)
                if form == "Combat":
                    require(
                        alpha[: SWAP - 1].max() < 0.001 and alpha[SWAP - 1 :].min() > 0.99,
                        f"{key}: combat shell timing",
                    )
                else:
                    until = SWAP - 1 if form == "Transit" else 96
                    require(
                        alpha[:birth].max() < 0.001
                        and 0.34 < alpha[birth + 1] < 0.42
                        and alpha[birth + 7 : until].min() > 0.99,
                        f"{key}: materialization",
                    )
                    if form == "Transit":
                        require(alpha[SWAP - 1 :].max() < 0.001, f"{key}: old shell overlaps")
                rgb = self.pointers[mat, "emissiveFactor"]
                power = self.pointers[mat, "emissiveStrength"]
                blue = rgb * power
                require(
                    blue[birth + 1, 2] > 2
                    and blue[birth + 1, 0] < 0.14
                    and blue[latch - 1, 2] > (1 if latch <= 30 else 0.11)
                    and np.all(blue[latch + 2 : 30] < 0.001)
                    and blue[42:].max() < 0.001,
                    f"{key}: missing blue flash",
                )
        for key, mount in TOOL_MOUNTS.items():
            self.approach(key, *mount)
        require(
            self.parent.get("muzzle") == "Optic" and self.parent.get("shield_edge") == "Projector",
            "tool approach",
        )
        for part in self.points:
            if self.parent[part] not in ("Emitter", "Barrier", *TOOL_MOUNTS):
                continue
            for mat in self.slots[part]:
                alpha = self.alpha(mat)
                require(
                    np.all(alpha[:29] < 0.001) and alpha[45:].min() > 0.99, f"{part}: visible before equipment"
                )
        arc = self.pointers["Emitter / Arc white", "emissiveStrength"][:, 0]
        require(np.array_equal(np.flatnonzero(arc > 25), [55, 69]), "emitter flash timing")
        return {
            **self.blue_switch(),
            "tool_groups": len(TOOL_MOUNTS),
            "armor_groups": len(distances),
            "armor_meshes": panels,
            "spawn_distance_mm": [round(float(f(distances)), 3) for f in (min, max)],
            "latch_frames": [min(v[3] for v in MOUNTS.values()), max(v[3] for v in MOUNTS.values())],
            "static_guard_frame": 51,
            "recoil_frames": [56, 70],
        }

    def soil(self):
        """Check flight, rest and closest approach along the exported linear segments."""
        radii, paths, centers, arrivals, on_floor = [], [], [], [], []
        peak = 0
        bore = 0
        for i, name in enumerate(CLODS):
            require(
                self.parent[name] == "Deposit" and self.nodes[name]["extras"]["effect"] == "soil",
                f"{name}: attachment",
            )
            path = self.translation[name]
            launch = 26 + (i // 6 if i < 72 else (i - 72) // 4)
            require(
                abs(path[launch, 0] + 65) < 0.001
                and path[-1, 0] < -205
                and np.all(np.diff(path[:, 0]) <= 0.001),
                f"{name}: feed direction",
            )
            p = self.vertices(name)
            require(np.allclose(p[54:], p[-1], atol=0.001), f"{name}: ground contact unstable")
            bottom = p[-1, :, 2].min()
            on_floor.append(abs(bottom - 0.45) < 0.002)
            peak = max(peak, p[-1, :, 2].max())
            movement = np.flatnonzero(np.linalg.norm(np.diff(path, axis=0), axis=1) > 0.001)
            require(movement.size and movement[-1] < 54, f"{name}: landing time")
            landing = int(movement[-1] + 1)
            arrivals.append(landing)
            free = self.world[name][launch:landing, :3, 3]
            require(
                len(free) >= 4 and np.allclose(np.diff(free, n=2, axis=0) * 24**2, [0, 0, -9810], atol=0.25),
                f"{name}: gravity",
            )
            paths.append(path)
            centers.append(self.world[name][-1, :3, 3])
            radius = np.linalg.norm(self.points[name], axis=1).max()
            radii.append(radius)
            # Bound the radial extent up to one grain beyond the lip, including
            # the exit between two successive samples.
            edge = [np.interp(223, -path[:, 0], p) for p in path[:, 1:].T]
            jet = np.vstack((path[path[:, 0] >= -223, 1:], edge))
            bore = max(bore, np.linalg.norm(jet, axis=1).max() + radius)
        require(bore <= 64.001, "clod outside free bore")
        # A non-grounded grain rests on the collision sphere of an earlier,
        # lower grain. Strict time order forces every chain to end on the floor.
        radius_sum = np.add.outer(radii, radii)
        delta = np.subtract.outer(arrivals, arrivals)
        displacement = np.array(centers)[:, None] - centers
        rest_gap = np.linalg.norm(displacement, axis=2) - radius_sum
        supported = (
            (delta > 0) & (displacement[:, :, 2] > 0.53 * radius_sum) & (np.abs(rest_gap - 0.32) < 0.002)
        )
        require(np.all(np.array(on_floor) | supported.any(axis=1)), "soil without ground contact or support")
        stacked = len(paths) - sum(on_floor)
        require(stacked >= 40 and peak > 70, "flat deposit")
        a, b = np.triu_indices(len(paths), 1)
        offsets = np.array(paths)[a] - np.array(paths)[b]
        start, step = offsets[:, :-1], np.diff(offsets, axis=1)
        t = np.clip(-(start * step).sum(axis=2) / (np.square(step).sum(axis=2) + 1e-14), 0, 1)
        distances = np.linalg.norm(start + step * t[:, :, None], axis=2).min(axis=1)
        gap = float((distances - np.array(radii)[a] - np.array(radii)[b]).min())
        require(gap > 0.14, "intersecting soil particles")
        return {
            "clods": len(paths),
            "stacked": int(stacked),
            "deposit_height_mm": round(float(peak), 3),
            "arrival_frames": [min(arrivals) + 1, max(arrivals) + 1],
            "feed_radius_mm": round(float(bore), 4),
            "continuous_clod_gap_mm": round(gap, 4),
        }


def verify_modes(folder, *, write=False, validator=None):
    base = json.loads(DEFAULT.with_suffix(".manifest.json").read_text())
    require(base["sha256"] == sha(DEFAULT) and base["spec_sha256"] == sha(SPEC), "stale base manifest")
    joints = pivots(json.loads(SPEC.read_text()))
    manifest = {
        "schema": 1,
        "designation": "unit-07",
        "base_sha256": base["sha256"],
        "spec_sha256": base["spec_sha256"],
        "generator": "tools/blender/build_unit07_modes.py",
        **{k: base[k] for k in ("origin", "license", "license_note", "format", "engine_axes", "pivots_mm")},
        "motion": {"fps": 24, "frames": 96},
        "variants": {},
    }
    result = {}
    for mode in MODES:
        path = folder / f"unit-07-{mode}.glb"
        obj = ModeGLB(path)
        obj.read_motion(mode)
        error = obj.rig(mode, base, joints)
        bounds = obj.bounds(mode)
        materials = obj.materials(powered=mode == "flight")
        gaps = obj.grips(mode)
        measures = obj.equipment(mode)
        measures["continuous_floor_mm"] = floor_bound(obj, obj.rotation, obj.translation)
        journals = journal_fit(obj)
        for pair in journals:
            for name in pair:
                require(np.allclose(obj.rotation[name], np.eye(3), atol=1e-6), f"{name}: journal tilted")
        measures["journal_gap_mm"] = round(min(v[1] for v in journals.values()), 4)
        measures["journal_depth_mm"] = round(min(v[0] for v in journals.values()), 4)
        item = {
            "file": path.name,
            "sha256": sha(path),
            "bytes": path.stat().st_size,
            "triangles": obj.triangles,
            "rigid_parts": len(obj.points),
            "animation_bounds_mm": bounds,
        }
        result[mode] = {**item, "max_unposed_pivot_error_mm": error, "grip_gap_mm": gaps, **measures}
        if validator:
            result[mode]["khronos"] = khronos(path, validator)
        manifest["variants"][mode] = {
            **item,
            "sockets": EXTRA_JOINTS[mode],
            "default_frame": 51 if mode == "combat" else 1,
            "material_channels": len(obj.pointers),
            "effect_meshes": {
                name: obj.nodes[name]["extras"]["effect"]
                for name in sorted(obj.points)
                if "effect" in obj.nodes[name].get("extras", {})
            },
            "materials": materials,
            "parts": {k: obj.parent[k] for k in sorted(obj.points)},
        }
    target = folder / "unit-07-modes.manifest.json"
    if write:
        target.write_text(json.dumps(manifest, indent=2) + "\n")
    else:
        require(json.loads(target.read_text()) == manifest, "mode manifest mismatch")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=DIRECTORY)
    parser.add_argument("--khronos", type=Path)
    args = parser.parse_args()
    sys.exit(
        verification_report(
            "unit-07.verify_modes",
            "unit-07-modes.manifest.json",
            lambda: {"variants": verify_modes(args.out, validator=args.khronos)},
        )
    )
