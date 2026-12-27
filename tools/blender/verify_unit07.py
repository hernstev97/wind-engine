#!/usr/bin/env python3
"""Read the actual GLB independently of Blender. Requires Python 3 and NumPy."""

import argparse
import hashlib
import itertools
import json
import struct
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
SPEC = ROOT / "docs/agents/default-robot-spec.json"
DEFAULT = ROOT / "assets/characters/default-robot/unit-07.glb"
IDENTITY = np.eye(3)
TYPES = {5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def xyz(array):
    """glTF metres (+Y up, +Z front) to engine axes (+Z up, -Y front)."""
    return np.stack((array[..., 0], -array[..., 2], array[..., 1]), axis=-1)


def rotations(x, y, z, w):
    rows = [
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
    ]
    return np.array(rows).transpose(2, 0, 1)


def pivots(spec):
    result = {}
    for p in spec["pivots"]:
        for side in (1, -1) if p["name"].endswith(".L") else (1,):
            name, parent = p["name"], p["parent"]
            if side < 0:
                name, parent = name.replace(".L", ".R"), parent.replace(".L", ".R")
            result[name] = (parent, [side * p["x_mm"], p["y_mm"], p["z_mm"]], p["rotation_axes"])
    require(len(spec["pivots"]) == 14 and len(result) == 23, "unexpected spec or mirror count")
    return result


class GLB:
    """The allowed profile is deliberately narrow: one embedded, indexed rigid scene."""

    extensions = frozenset({"KHR_materials_emissive_strength", "KHR_animation_pointer"})

    def __init__(self, path):
        data = path.read_bytes()
        magic, version, length, size, kind = struct.unpack_from("<4sIII4s", data)
        require(
            (magic, version, length, kind) == (b"glTF", 2, len(data), b"JSON") and size % 4 == 0, "GLB header"
        )
        self.doc = d = json.loads(data[20 : 20 + size])
        length, kind = struct.unpack_from("<I4s", data, 20 + size)
        self.binary = data[28 + size :]
        require(kind == b"BIN\0" and length == len(self.binary) and length % 4 == 0, "GLB BIN")
        require(d["asset"]["version"] == "2.0" and len(d["buffers"]) == 1, "not embedded glTF 2.0")
        buffer = d["buffers"][0]
        require("uri" not in buffer and 0 <= length - buffer["byteLength"] <= 3, "external or damaged buffer")
        require(not d.get("skins") and not d.get("extensionsRequired"), "skin or required extension")
        require(
            set(d.get("extensionsUsed", [])) == self.extensions,
            "unexpected extensions for this asset",
        )
        for view in d["bufferViews"]:
            start = view.get("byteOffset", 0)
            require(
                view["buffer"] == 0 and 0 <= start < start + view["byteLength"] <= buffer["byteLength"],
                "bufferView outside buffer",
            )
        self.parent, self.position, self.offset, self.points, self.faces = {}, {}, {}, {}, {}
        self.names = [n["name"] for n in d["nodes"]]
        self.triangles = 0
        self.mesh_ids = set()
        self.slots = {}
        require(len(self.names) == len(set(self.names)), "duplicate names")
        require(
            d["scene"] == 0 and len(d["scenes"]) == 1 and len(d["scenes"][0]["nodes"]) == 1,
            "expected one scene and one root",
        )
        self.visit(d["scenes"][0]["nodes"][0], "World")
        require(len(self.parent) == len(self.names) and self.parent.get("Root") == "World", "unreachable nodes")
        require(len(self.mesh_ids) == len(d["meshes"]), "unused mesh")
        require(15000 <= self.triangles <= 45000, "triangle budget")

    def read(self, index, shape, types=(5126,)):
        require(0 <= index < len(self.doc["accessors"]), "bad accessor index")
        a = self.doc["accessors"][index]
        require(
            a["type"] == shape
            and a["componentType"] in types
            and a["count"] > 0
            and not a.get("normalized")
            and "sparse" not in a,
            f"accessor {index} format",
        )
        vi = a["bufferView"]
        require(0 <= vi < len(self.doc["bufferViews"]), "bad bufferView index")
        view = self.doc["bufferViews"][vi]
        dtype, width = np.dtype(TYPES[a["componentType"]]), WIDTH[shape]
        start, n = a.get("byteOffset", 0), a["count"]
        stride = view.get("byteStride", width * dtype.itemsize)
        offset = view.get("byteOffset", 0) + start
        require(
            start >= 0
            and stride >= width * dtype.itemsize
            and offset % dtype.itemsize == 0
            and start + (n - 1) * stride + width * dtype.itemsize <= view["byteLength"],
            "accessor overrun",
        )
        values = np.ndarray(
            (n, width), dtype=dtype, buffer=self.binary, offset=offset, strides=(stride, dtype.itemsize)
        )
        require(np.isfinite(values).all(), "non-finite accessor")
        for key, op in (("min", np.min), ("max", np.max)):
            if key in a:
                require(
                    np.array_equal(op(values, axis=0), np.asarray(a[key], dtype=dtype)),
                    f"accessor {index} {key}",
                )
        return values.astype(float) if dtype.kind == "f" else values

    def check_transform(self, name, node):
        require(
            node.get("rotation", [0, 0, 0, 1]) == [0, 0, 0, 1] and node.get("scale", [1] * 3) == [1] * 3,
            f"{name}: expected identity bind rotation and scale",
        )

    def visit(self, index, parent):
        require(0 <= index < len(self.names), "bad child")
        node = self.doc["nodes"][index]
        name = node["name"]
        require(
            name not in self.parent and not {"skin", "matrix", "weights", "camera"} & node.keys(),
            f"{name}: cycle, multiple parents or non-rigid transform",
        )
        self.check_transform(name, node)
        offset = np.asarray(node.get("translation", [0] * 3), dtype=float)
        require(offset.shape == (3,) and np.isfinite(offset).all(), f"{name}: translation")
        self.parent[name] = parent
        self.offset[name] = xyz(offset) * 1000
        self.position[name] = self.offset[name] + self.position.get(parent, 0)
        if "mesh" in node:
            require(not node.get("children"), f"{name}: mesh is not a rigid leaf")
            self.geometry(name, node["mesh"])
        for child in node.get("children", []):
            self.visit(child, name)

    def geometry(self, name, index):
        require(0 <= index < len(self.doc["meshes"]), f"{name}: bad mesh")
        mesh = self.doc["meshes"][index]
        require("weights" not in mesh and mesh["name"] == name, f"{name}: morph or bad part name")
        self.mesh_ids.add(index)
        faces = []
        self.slots[name] = set()
        for p in mesh["primitives"]:
            attributes = p["attributes"]
            require(
                p.get("mode", 4) == 4
                and "targets" not in p
                and set(attributes) <= {"POSITION", "NORMAL", "TEXCOORD_0"},
                f"{name}: skinned or non-triangle",
            )
            require(0 <= p["material"] < len(self.doc["materials"]), f"{name}: material")
            material = self.doc["materials"][p["material"]]
            self.slots[name].add(material["name"])
            pbr = material["pbrMetallicRoughness"]
            if {"baseColorTexture", "metallicRoughnessTexture"} & pbr.keys():
                require("TEXCOORD_0" in attributes, f"{name}: textured part missing UVs")
            vertices = xyz(self.read(attributes["POSITION"], "VEC3")) * 1000
            normals = xyz(self.read(attributes["NORMAL"], "VEC3"))
            if "TEXCOORD_0" in attributes:
                require(len(self.read(attributes["TEXCOORD_0"], "VEC2")) == len(vertices), f"{name}: UV count")
            require(
                len(normals) == len(vertices) and np.allclose(np.linalg.norm(normals, axis=1), 1, atol=1e-4),
                f"{name}: bad vertex normal",
            )
            indices = self.read(p["indices"], "SCALAR", (5121, 5123, 5125)).reshape(-1, 3)
            require(indices.max() < len(vertices), f"{name}: out-of-bounds index")
            tri = vertices[indices]
            cross = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
            require(np.min(np.linalg.norm(cross, axis=1)) > 1e-5, f"{name}: degenerate triangle")
            require((np.einsum("ni,nji->nj", cross, normals[indices]) > 0).all(), f"{name}: reversed normal")
            faces.append(tri)
        tris = np.concatenate(faces)
        self.triangles += len(tris)
        # Reunite split normals and material seams before testing solid topology.
        vertices, ids = np.unique(tris.reshape(-1, 3), axis=0, return_inverse=True)
        ids = ids.reshape(-1, 3)
        a, b = ids.ravel(), np.roll(ids, -1, axis=1).ravel()
        _, counts = np.unique(np.minimum(a, b) * len(vertices) + np.maximum(a, b), return_counts=True)
        require(
            np.all(counts == 2)
            and np.array_equal(np.sort(a * len(vertices) + b), np.sort(b * len(vertices) + a)),
            f"{name}: open or non-manifold edges",
        )
        require(np.einsum("ij,ij->", tris[:, 0], np.cross(tris[:, 1], tris[:, 2])) > 0, f"{name}: inside out")
        self.points[name] = vertices
        self.faces[name] = ids

    def bind(self, joints):
        require(set(self.parent) - set(self.points) == set(joints), "pivot set or extra nodes")
        errors = []
        for name, (parent, position, axes) in joints.items():
            require(self.parent[name] == parent, f"{name}: wrong parent")
            extras = self.doc["nodes"][self.names.index(name)]["extras"]
            require(extras["rotation_axes"] == axes, f"{name}: unexpected axes")
            errors.append(np.linalg.norm(self.position[name] - position))
            require(errors[-1] <= 1, f"{name}: pivot error {errors[-1]:.5f} mm")
        world = {k: v + self.position[k] for k, v in self.points.items()}
        for name, points in world.items():
            require(self.parent[name] in joints, f"{name}: not attached to a pivot")
            if name.endswith(".L"):
                other = world[name[:-1] + "R"]
                require(
                    len(points) == len(other)
                    and self.parent[name].replace(".L", ".R") == self.parent[name[:-1] + "R"],
                    f"{name}: mirror hierarchy",
                )
                # An exact mirror can be reindexed by the exporter.
                target = points * [-1, 1, 1]

                def ordered(rows):
                    return rows[np.lexsort(rows.T)]

                require(
                    np.allclose(ordered(target), ordered(other), atol=0.001, rtol=0), f"{name}: mirror mismatch"
                )
        all_points = np.concatenate(list(world.values()))
        low, high = all_points.min(axis=0), all_points.max(axis=0)
        require(abs(low[2]) <= 1 and abs(high[2] - 1000) <= 1, "working height or ground")
        for side in "LR":
            for key in ("sole_fore", "sole_heel"):
                feet = world[f"{key}.{side}"]
                require((np.abs(feet[:, 2]) < 0.01).sum() >= 4, f"{key}.{side}: sole contact")
            require(world[f"crown_roller.{side}"][:, 2].max() >= 999, f"{side}: boom height")
            require(self.position[f"eye.{side}"][1] < -170, f"eye.{side}: wrong front axis")
            for kind in ("outer", "inner"):
                hinge = f"Jaw{kind.title()}.{side}"
                for role in ("axle", "pin", "bearing"):
                    part = f"{role}_{kind}.{side}"
                    owner = f"Palm.{side}" if role == "bearing" else hinge
                    require(self.parent[part] == owner, f"{part}: wrong hinge attachment")
                    points = world[part]
                    center = (points.min(axis=0) + points.max(axis=0)) / 2
                    radial = (center - self.position[hinge])[[0, 2]]
                    require(np.linalg.norm(radial) < 0.01, f"{part}: eccentric hinge detail")
        return [low.round(4).tolist(), high.round(4).tolist()], float(max(errors))

    def materials(self, *, powered=False):
        materials = {m["name"]: m for m in self.doc["materials"]}
        for image in self.doc["images"]:
            require(image["mimeType"] == "image/png" and "uri" not in image, "unpacked image")
            view = self.doc["bufferViews"][image["bufferView"]]
            start = view.get("byteOffset", 0)
            require(self.binary[start : start + 8] == b"\x89PNG\r\n\x1a\n", "bad embedded PNG")
        for name, material in materials.items():
            pbr = material["pbrMetallicRoughness"]
            require(
                all(
                    0 <= v <= 1
                    for v in [
                        *pbr.get("baseColorFactor", [1] * 4),
                        pbr.get("metallicFactor", 1),
                        pbr.get("roughnessFactor", 1),
                    ]
                ),
                f"{name}: PBR factors",
            )
            for key in ("baseColorTexture", "metallicRoughnessTexture"):
                if key in pbr:
                    ti = pbr[key]["index"]
                    require(
                        pbr[key].get("texCoord", 0) == 0
                        and 0 <= ti < len(self.doc["textures"])
                        and 0 <= self.doc["textures"][ti]["source"] < len(self.doc["images"]),
                        "texture reference",
                    )
        for name in ("Porcelain", "Safety orange", "Brushed silver", "Chrome"):
            pbr = materials[name]["pbrMetallicRoughness"]
            require("metallicRoughnessTexture" in pbr, f"{name}: no finish texture")
        orange = materials["Safety orange"]["pbrMetallicRoughness"]["baseColorFactor"]
        cream = materials["Porcelain"]["pbrMetallicRoughness"]["baseColorFactor"]
        require(orange[0] > 0.9 and 0.13 < orange[1] < 0.36 and orange[2] < 0.04, "bad orange tint")
        require(cream[0] > cream[1] > cream[2] > 0.48, "bad enamel tint")
        r, g, b = materials["Cyan"]["emissiveFactor"]
        require(r < 0.4 and 0.7 <= g <= 1 and 0.7 <= b <= 1, "eyes: no cyan emission")
        core = materials["Ion core"]
        if powered:
            power = core["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"]
            require(power == 7.5 and core["emissiveFactor"][2] == 1, "inactive flight nozzle")
        else:
            require(max(core.get("emissiveFactor", [0, 0, 0])) == 0, "powered nozzle at rest")
        require(max(core["pbrMetallicRoughness"]["baseColorFactor"][:3]) < 0.1, "bright unpowered lens")
        for part, mat in (
            ("head_shell", "Safety orange"),
            ("head_shell", "Porcelain"),
            ("visor", "Visor"),
            ("leaf", "Safety orange"),
            ("serial_0", "Inlay"),
            ("serial_7", "Inlay"),
            ("rear_yoke", "Graphite"),
        ):
            require(mat in self.slots[part], f"{part}: missing {mat}")
        for side in "LR":
            for part, mat in (
                ("eye", "Cyan"),
                ("thruster", "Ion core"),
                ("shoulder_disc", "Brushed silver"),
                ("boom", "Safety orange"),
                ("cuff", "Safety orange"),
                ("piston_rod", "Chrome"),
            ):
                require(mat in self.slots[f"{part}.{side}"], f"{part}.{side}: missing {mat}")
            for kind in ("outer", "inner"):
                require(self.parent[f"claw_{kind}.{side}"] == f"Jaw{kind.title()}.{side}", "unrigged claw")
        return sorted(materials)

    def motion(self, joints):
        require(len(self.doc["animations"]) == 1, "expected one motion study")
        clip = self.doc["animations"][0]
        require(clip["name"] == "unit-07", "unexpected clip name")
        tracks, light = {}, {}
        ion = next(i for i, material in enumerate(self.doc["materials"]) if material["name"] == "Ion core")
        factor = f"/materials/{ion}/emissiveFactor"
        strength = f"/materials/{ion}/extensions/KHR_materials_emissive_strength/emissiveStrength"
        for channel in clip["channels"]:
            target = channel["target"]
            si = channel["sampler"]
            require(0 <= si < len(clip["samplers"]), "animation sampler")
            sampler = clip["samplers"][si]
            times = self.read(sampler["input"], "SCALAR").ravel()
            require(
                sampler["interpolation"] == "LINEAR"
                and len(times) == 96
                and np.allclose(times, np.arange(96) / 24),
                "motion must be sampled at 24 fps",
            )
            if target["path"] == "pointer":
                key = target["extensions"]["KHR_animation_pointer"]["pointer"]
                require("node" not in target and key in (factor, strength) and key not in light, "light target")
                light[key] = self.read(sampler["output"], "VEC3" if key == factor else "SCALAR")
                require(len(light[key]) == len(times), "light sample count")
                continue
            node = target["node"]
            require(0 <= node < len(self.names), "animation node")
            name = self.names[node]
            require(
                name in joints and name not in tracks and joints[name][2] != "Fixed", f"{name}: invalid track"
            )
            path = channel["target"]["path"]
            if name == "Root":
                require(path == "translation", "root motion")
                lift = xyz(self.read(sampler["output"], "VEC3")) * 1000
                expected = np.zeros((6, 3))
                expected[4, 2] = 220
                require(
                    lift.shape == (96, 3)
                    and np.allclose(lift[[0, 19, 35, 55, 73, 95]], expected, atol=1e-3)
                    and np.allclose(lift[:, :2], 0, atol=1e-3)
                    and np.all(np.diff(lift[:74, 2]) >= -1e-3)
                    and np.all(np.diff(lift[73:, 2]) <= 1e-3),
                    "root hover or reset",
                )
                tracks[name] = lift
                continue
            require(path == "rotation", f"{name}: scaling or translation")
            q = self.read(sampler["output"], "VEC4")
            require(
                len(q) == 96 and np.allclose(np.linalg.norm(q, axis=1), 1, atol=1e-5), f"{name}: quaternion"
            )
            q /= np.linalg.norm(q, axis=1, keepdims=True)
            x, y, z = xyz(q).T
            rot = rotations(x, y, z, q[:, 3])
            require(np.allclose(rot[[0, 95]], IDENTITY, atol=1e-5), f"{name}: non-neutral bind/reset")
            # XYZ Euler angles for this study are well away from lock, except single-axis jaws.
            if name.startswith("Jaw"):
                require(np.allclose([x, z], 0, atol=1e-5), f"{name}: hinge axis")
                sign = jaw_sign(name)
                turns = np.degrees(2 * np.arctan2(y, q[:, 3])) * sign
                require(
                    np.allclose(turns[[0, 19, 35, 55, 73, 95]], [0, 0, 52, 147, 147, 0], atol=1e-3)
                    and np.all(np.diff(turns[:74]) >= -1e-3)
                    and np.all(np.diff(turns[73:]) <= 1e-3),
                    f"{name}: signed GRIP/OPEN/THRUST trajectory",
                )
            else:
                check_axes(name, rot, joints[name][2])
            tracks[name] = rot
        require(set(tracks) == set(joints) - {"Chest", "Pelvis", "Mount.L", "Mount.R"}, "missing motion tracks")
        require(set(light) == {factor, strength}, "missing nozzle animation")
        require(
            np.all((light[factor] >= 0) & (light[factor] <= 1)) and np.all(light[strength] >= 0), "light range"
        )
        emission = light[factor] * light[strength]
        self.power = emission[:, 2]
        require(
            np.allclose(emission[:44], 0)
            and np.allclose(emission[83:], 0)
            and np.allclose(self.power[55:74], 7.5)
            and np.all(np.diff(self.power[:56]) >= -1e-5)
            and np.all(np.diff(self.power[73:]) <= 1e-5)
            and np.all(emission[:, 0] <= 0.1 * self.power)
            and np.all((emission[:, 1] >= 0.75 * self.power) & (emission[:, 1] <= self.power)),
            "nozzle ignition or cyan emission",
        )
        for side in "LR":
            require(tracks[f"Boom.{side}"][19, 1, 2] > 0.3, "missing reach")
        return tracks


def jaw_sign(name):
    return (-1 if name.startswith("JawOuter") else 1) * (1 if name.endswith(".L") else -1)


def check_axes(name, r, axes):
    """Test local XYZ Euler angles in the authored range, away from gimbal lock."""
    if axes == "XYZ":
        return
    if axes == "Fixed":
        require(np.allclose(r, IDENTITY, atol=1e-5), f"{name}: fixed joint moved")
        return
    # A pure hinge must preserve its axis even for a half turn about a
    # forbidden axis. Testing only the sine of the locked angle misses this.
    if len(axes) == 1:
        i = "XYZ".index(axes)
        require(np.allclose(r[:, :, i], IDENTITY[i], atol=1e-5), f"{name}: locked hinge axis")
        return
    x = np.arctan2(r[:, 2, 1], r[:, 2, 2])
    y = np.arctan2(-r[:, 2, 0], np.hypot(r[:, 2, 1], r[:, 2, 2]))
    z = np.arctan2(r[:, 1, 0], r[:, 0, 0])
    for axis, value in zip("XYZ", (x, y, z)):
        if axis not in axes:
            require(np.allclose(value, 0, atol=1e-5), f"{name}: locked {axis}")
    # An apparent 180-degree flip about Y can also be expressed using two
    # half turns about X and Z. Neither is used by these two-axis joints.
    require(np.max(np.abs([x, y, z])) < np.pi / 2, f"{name}: unsupported two-axis pose")


def refine_floor(asset, name, tracks, translations, pending):
    """Refine the conservative chord bound only near a planted sole.

    Angular rates in adjacent leg joints largely cancel. Subdivide the
    original SLERPs, keeping their full bound scaled by interval length².
    """
    from unit07_intervals import PartMotion

    path = PartMotion(asset, tracks, "World", name, translations)
    ids = np.arange(len(path.mesh))
    left = np.zeros(len(pending))
    right = np.ones(len(pending))
    lowest = np.inf
    for _ in range(12):
        corners = np.broadcast_to(ids, (len(pending), len(ids)))
        a, b = [path.evaluate(corners, pending, t)[:, :, 2].min(axis=1) for t in (left, right)]
        low = np.minimum(a, b)
        require(low.min() >= -0.001, f"{name}: floor not certified after frame {pending[low.argmin()] + 1}")
        margin = path.margin[pending] * (right - left) ** 2
        bound = low - margin
        mask = bound < np.maximum(-0.001, np.minimum(low - 1e-6, 0))
        lowest = min(lowest, (bound[~mask]).min(initial=np.inf))
        if not mask.any():
            return lowest
        mid = (left[mask] + right[mask]) / 2
        pending = np.tile(pending[mask], 2)
        left, right = np.concatenate((left[mask], mid)), np.concatenate((mid, right[mask]))
    raise ValueError(f"{name}: floor not certified after frame {pending[0] + 1}")


def floor_bound(asset, tracks, translations):
    """Certify the minimum world Z over the 95 interpolated glTF intervals.

    Bound the second derivative of each transformed offset by the sum of
    angular steps squared times its radius, plus the product-rule term for
    linearly moving offsets. Minimize the resulting chord-error parabola.
    """
    fixed = np.broadcast_to(IDENTITY, (96, 3, 3))
    world, position = {"World": fixed}, {"World": np.zeros((96, 3))}
    speed, acceleration = {"World": np.zeros(95)}, {"World": np.zeros(95)}
    worst = np.inf
    for name, parent in asset.parent.items():
        local = tracks.get(name, fixed)
        offset = np.broadcast_to(translations.get(name, asset.offset[name]), (96, 3))
        world[name] = world[parent] @ local
        position[name] = position[parent] + np.einsum("ijk,ik->ij", world[parent], offset)
        trace = np.einsum("ijk,ijk->i", local[1:], local[:-1])
        omega = speed[parent]
        speed[name] = omega + np.arccos(np.clip((trace - 1) / 2, -1, 1))
        radius = np.linalg.norm(offset, axis=1)
        step = np.linalg.norm(np.diff(offset, axis=0), axis=1)
        acceleration[name] = (
            acceleration[parent] + omega**2 * np.maximum(radius[:-1], radius[1:]) + 2 * omega * step
        )
        if name not in asset.points:
            continue
        v = asset.points[name]
        low = (world[name][:, 2] @ v.T).min(axis=1) + position[name][:, 2]
        k = 1.25 * (acceleration[name] + speed[name] ** 2 * np.linalg.norm(v, axis=1).max()) / 2
        t = np.clip((low[:-1] - low[1:] + k) / (2 * np.maximum(k, 1e-20)), 0, 1)
        bound = low[:-1] * (1 - t) + low[1:] * t - k * t * (1 - t)
        pending = np.flatnonzero(bound < np.where(np.minimum(low[:-1], low[1:]) > 0.0001, 0, -0.001))
        if len(pending):
            bound[pending] = refine_floor(asset, name, tracks, translations, pending)
        worst = min(worst, bound.min())
    return round(float(worst), 7)


def free_radius(tri):
    """Lower bound on distance to the axis, given triangles projected normal to it."""
    edges = np.roll(tri, -1, axis=1) - tri
    axes = edges[:, :, ::-1] * [1, -1]
    # For a closest point at a vertex the supporting direction can be radial.
    axes = np.concatenate((axes, tri), axis=1)
    axes /= np.maximum(np.linalg.norm(axes, axis=2, keepdims=True), 1e-12)
    dots = tri @ axes.transpose(0, 2, 1)
    bounds = np.maximum(dots.min(axis=1), -dots.max(axis=1)).max(axis=1)
    return float(bounds.min())


def journal_fit(asset):
    """Prove engagement and clearance of all four rotating shafts in their hollow sleeves.

    The shaft is contained in a cylinder about local Y. In XZ each sleeve triangle
    lies beyond its least projection on a chosen unit vector. Use the best of its
    edge normals and vertex directions. A filled cap crossing the axis cannot pass this test.
    Unlike a single separating plane this also works when the bearing surrounds
    the axle. Common palm motion cancels and Y rotation preserves every radius.
    """
    fits = {}
    for kind, side in itertools.product(("inner", "outer"), "LR"):
        hinge = f"Jaw{kind.title()}.{side}"
        axle, bearing = (f"{key}_{kind}.{side}" for key in ("axle", "bearing"))
        require(asset.parent[axle] == hinge and asset.parent[bearing] == f"Palm.{side}", "journal hierarchy")
        shaft, sleeve = (asset.points[k] + asset.position[k] - asset.position[hinge] for k in (axle, bearing))
        depth = min(shaft[:, 1].max(), sleeve[:, 1].max()) - max(shaft[:, 1].min(), sleeve[:, 1].min())
        require(depth >= 5.99, f"{hinge}: insufficient shaft engagement")
        radius = np.linalg.norm(shaft[:, [0, 2]], axis=1).max()
        tri = sleeve[:, [0, 2]][asset.faces[bearing]]
        # Allow 0.01 mm for the verifier's quaternion tolerance at the end of the shaft.
        gap = free_radius(tri) - radius - 0.01
        require(gap > 0, f"{hinge}: blocked bearing bore")
        fits[axle, bearing] = (float(depth), float(gap))
    return fits


def interval_cuff_gap(asset, tracks, moving, axes):
    """Bound the whole interpolated clip in each cuff's fixed elbow frame.

    With glTF LINEAR rotation (shortest-path slerp), angular speeds on a
    normalized interval are the endpoint angles a, b. A jaw point follows
    P(t) = wrist + R_palm(t) (hinge + R_jaw(t) vertex). Its acceleration is
    bounded by a² |hinge| + (a+b)² |vertex|. Apply the product rule directly:
    (P J)'' = P'' J + 2 P' J' + P J''. The mixed term is already in
    a² + 2ab + b², even for noncommuting rotation matrices. Distance from
    the endpoint chord is at most 1/8 of this bound. Use one axis at both ends.
    """

    def steps(r):
        trace = np.einsum("ijk,ijk->i", r[1:], r[:-1])
        return np.arccos(np.clip((trace - 1) / 2, -1, 1))

    minimum = np.inf
    for side in "LR":
        wrist, elbow = f"Palm.{side}", f"Elbow.{side}"
        fixed = {}
        for key in asset.points:
            if key.startswith("cuff") and key.endswith(f".{side}"):
                require(asset.parent[key] == elbow, f"{key}: not attached to elbow")
                projected = (asset.points[key] + asset.offset[key]) @ axes
                fixed[key] = (projected.min(axis=0), projected.max(axis=0))
        require(f"cuff.{side}" in fixed, "missing cuff")
        for key in moving:
            joint = asset.parent[key]
            if asset.parent[joint] != wrist:
                continue
            vertices = asset.points[key] + asset.offset[key]
            hinge = asset.offset[joint]
            palm_space = vertices @ tracks[joint].swapaxes(-1, -2) + hinge
            projected = (palm_space @ tracks[wrist].swapaxes(-1, -2) + asset.offset[wrist]) @ axes
            low, high = projected.min(axis=1), projected.max(axis=1)
            chord_low = np.minimum(low[1:], low[:-1])
            chord_high = np.maximum(high[1:], high[:-1])
            a, b = steps(tracks[wrist]), steps(tracks[joint])
            radius = np.linalg.norm(vertices, axis=1).max()
            padding = (a * a * np.linalg.norm(hinge) + (a + b) ** 2 * radius) / 8
            for other, (bottom, top) in fixed.items():
                gap = np.maximum(chord_low - top, bottom - chord_high).max(axis=1) - padding
                require(gap.min() > 0, f"{key} vs {other}: unproven interval after frame {gap.argmin() + 1}")
                minimum = min(minimum, gap.min())
    require(np.isfinite(minimum), "no cuff intervals checked")
    return round(float(minimum), 4)


def clearance(asset, tracks=None):
    """Prove separation of actual meshes, including covers and pins on each jaw.

    A positive gap along ANY unit vector separates two whole point sets and
    hence all their triangles. A finite set of directions may reject a safe
    pose, but cannot certify an intersection. Start with the three box axes.
    For the neutral wrist sweep subtract the maximum travel to the next half
    degree for each moving point, covering angles between samples too.
    """
    sweeping = tracks is None
    samples = 148 if sweeping else 96
    if sweeping:
        tracks = {}
        for name in asset.parent:
            if name.startswith("Jaw"):
                a = np.radians(np.arange(samples)) * jaw_sign(name) / 2
                zeros = np.zeros_like(a)
                tracks[name] = rotations(zeros, np.sin(a), zeros, np.cos(a))
    rot = {"World": IDENTITY[None]}
    pos = {"World": np.zeros((1, 3))}
    posed, pad, bounds, moving = {}, {}, {}, []
    for name, parent in asset.parent.items():
        local = tracks.get(name, IDENTITY[None]) if name != "Root" else IDENTITY[None]
        rot[name] = rot[parent] @ local
        pos[name] = pos[parent] + rot[parent] @ asset.offset[name]
        if name not in asset.points:
            continue
        p = asset.points[name] @ rot[name].swapaxes(-1, -2) + pos[name][:, None, :]
        posed[name] = p
        pad[name] = 0.0
        if parent.startswith("Jaw"):
            moving.append(name)
            if sweeping:
                radii = np.linalg.norm((p[0] - pos[parent][0])[:, [0, 2]], axis=1)
                pad[name] = radii.max() * np.radians(0.5)
        bounds[name] = (p.min(axis=1), p.max(axis=1))
    # Root lift is common to all objects and cancels in a separation test.
    if not sweeping:
        for name, (low, _) in bounds.items():
            require(np.min(low[:, 2] + tracks["Root"][:, 2]) >= -0.01, f"{name}: floor penetration")
    grid = np.array(
        [v for v in itertools.product(range(-5, 6), repeat=3) if max(map(abs, v)) == 5 and v > (0, 0, 0)],
        dtype=float,
    )
    axes = (grid / np.linalg.norm(grid, axis=1)[:, None]).T
    cache = {}

    def projections(key):
        if key not in cache:
            projected = posed[key] @ axes
            if not sweeping:
                # Preserve the exact hinge directions even when the wrist turns.
                hands = np.concatenate((rot["Palm.L"], rot["Palm.R"]), axis=2)
                projected = np.concatenate((projected, posed[key] @ hands), axis=2)
            cache[key] = (projected.min(axis=1), projected.max(axis=1))
        return cache[key]

    def distance(a, b):
        return np.maximum(a[0] - b[1], b[0] - a[1]).max(axis=1)

    journals = journal_fit(asset)
    minimum, cuff = np.inf, np.full(samples, np.inf)
    for a in moving:
        for b in posed:
            if asset.parent[a] == asset.parent[b] or (b in moving and b < a):
                continue
            if (a, b) in journals:
                minimum = min(minimum, journals[a, b][1])
                continue
            margin = pad[a] + pad[b]
            gaps = distance(bounds[a], bounds[b])
            if gaps.min() < 12 + margin:
                gaps = distance(projections(a), projections(b))
            lower = gaps.min() - margin
            unit = "degree" if sweeping else "frame"
            require(lower > 0, f"{a} vs {b}: no separation at {unit} {gaps.argmin() + (not sweeping)}")
            minimum = min(minimum, lower)
            if b.startswith("cuff"):
                cuff = np.minimum(cuff, gaps - margin)
    require(np.isfinite(cuff).all() and np.isfinite(minimum), "missing cuff or moving parts")
    result = {"samples": samples, "min_mm": round(float(minimum), 4), "cuff_mm": round(float(cuff.min()), 4)}
    result["journal_depth_mm"] = round(min(v[0] for v in journals.values()), 4)
    result["journal_gap_mm"] = round(min(v[1] for v in journals.values()), 4)
    if not sweeping:
        result["continuous_cuff_mm"] = interval_cuff_gap(asset, tracks, moving, axes)
        result["continuous_floor_mm"] = floor_bound(
            asset, {k: v for k, v in tracks.items() if k != "Root"}, {"Root": tracks["Root"]}
        )
        # Report angles from the binary transforms, independently of the keyframe authoring code.
        result["poses"] = {}
        for frame in (1, 20, 36, 56, 74, 96):
            i = frame - 1
            result["poses"][frame] = {
                "lift_mm": round(float(tracks["Root"][i, 2]), 3),
                "nozzle_blue": round(float(asset.power[i]), 4),
                "cuff_mm": round(float(cuff[i]), 4),
                "degrees": {
                    name: round(float(np.degrees(np.arctan2(r[i, 0, 2], r[i, 0, 0]))), 3)
                    for name, r in tracks.items()
                    if name.startswith("Jaw")
                },
            }
    return result


def khronos(path, package):
    """Optional independent spec validation using an explicitly installed npm package."""
    js = """
    const [modulePath, file] = process.argv.slice(1);
    const validator = require(modulePath);
    const bytes = new Uint8Array(require("node:fs").readFileSync(file));
    validator.validateBytes(bytes).then(r => console.log(JSON.stringify(r.issues)));
    """
    raw = subprocess.check_output(["node", "-e", js, str(package.resolve()), str(path)], text=True)
    issues = json.loads(raw)
    require(not issues["numErrors"] and not issues["numWarnings"], str(issues["messages"][:3]))
    return {k: v for k, v in issues.items() if k.startswith("num")}


def verify(path, *, write=False, validator=None):
    spec = json.loads(SPEC.read_text())
    joints = pivots(spec)
    asset = GLB(path)
    bounds, error = asset.bind(joints)
    materials = asset.materials()
    animation = asset.motion(joints)
    sweep = clearance(asset)
    clip = clearance(asset, animation)
    digest = sha(path)
    source = path.with_suffix(".blend")
    manifest = {
        "schema": 1,
        "designation": spec["designation"],
        "file": path.name,
        "sha256": digest,
        "source": {"file": source.name, "sha256": sha(source)},
        "origin": "Original Wind Engine hard-surface model built from the repository concepts and pivot spec. No third-party assets.",
        "license": "LicenseRef-WindEngine-Original",
        "license_note": "Original project work. No separate license grant is made by this manifest.",
        "generator": "tools/blender/build_unit07.py",
        "exporter": asset.doc["asset"]["generator"],
        "spec_sha256": sha(SPEC),
        "format": "glTF 2.0 binary, meters, +Y up, +Z front",
        "engine_axes": "mm, +Z up, -Y front, +X character left",
        "bounds_mm": {"min": bounds[0], "max": bounds[1]},
        "pivots_mm": {k: pos for k, (_, pos, _) in joints.items()},
        "triangles": asset.triangles,
        "rigid_parts": len(asset.points),
        "parts": {k: asset.parent[k] for k in sorted(asset.points)},
        "materials": materials,
        "motion": {"fps": 24, "frames": {p["pose"]: p["frame"] for p in spec["reference_motion_study_24fps"]}},
    }
    result = {
        "sha256": digest,
        "triangles": asset.triangles,
        "parts": len(asset.points),
        "spec_pivots": len(spec["pivots"]),
        "total_pivots": len(joints),
        "max_error_mm": round(error, 7),
        "bounds_mm": bounds,
        "skins": 0,
        "jaw_sweep": sweep,
        "motion": clip,
    }
    if validator:
        result["khronos"] = khronos(path, validator)
    target = path.with_suffix(".manifest.json")
    if write:
        temp = target.with_suffix(".json.tmp")
        temp.write_text(json.dumps(manifest, indent=2) + "\n")
        temp.replace(target)
    else:
        require(json.loads(target.read_text()) == manifest, "manifest does not match verified assets")
    return result


def verification_report(op_id, filename, check):
    """Emit a machine-readable status and exit code for both verification commands."""
    start = time.monotonic()
    report = {
        "schema": 1,
        "op_id": op_id,
        "file": filename,
        "pointer": "",
        "tick": 0,
        "world_hash": None,
    }
    try:
        report.update(check())
        report.update(status="PASS", code=0)
    except (
        ValueError,
        KeyError,
        TypeError,
        IndexError,
        struct.error,
        OSError,
        subprocess.SubprocessError,
    ) as exc:
        print(exc, file=sys.stderr)
        report.update(status="FAIL", code=2, error=str(exc))
    report["elapsed_ms"] = round((time.monotonic() - start) * 1000, 1)
    print(json.dumps(report, allow_nan=False))
    return report["code"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path, default=DEFAULT, nargs="?")
    parser.add_argument("--write-manifest", action="store_true")
    parser.add_argument("--khronos", type=Path, help="directory of an installed gltf-validator package")
    args = parser.parse_args()
    sys.exit(
        verification_report(
            "unit-07.verify",
            args.file.name,
            lambda: verify(args.file, write=args.write_manifest, validator=args.khronos),
        )
    )
