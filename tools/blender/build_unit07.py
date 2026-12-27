"""Rebuild unit-07 from the pivot spec. Run in Blender background mode."""

import argparse
import json
import struct
import sys
import tempfile
import time
from math import radians
from pathlib import Path

import bpy
from mathutils import Vector

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / "assets/characters/default-robot"
SPEC = ROOT / "docs/agents/default-robot-spec.json"
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))

from unit07_mesh import ION, palette, rig
from unit07_parts import assemble
from verify_unit07 import verify


def motion(spec):
    scene = bpy.context.scene
    scene.render.fps = 24
    scene.frame_start, scene.frame_end = 1, 96
    # Degrees expressed in the character's local Z-up frame. Arms bend toward -Y.
    tracks = {
        "Head": [(0, 0, 0), (6, -7, -9), (9, 6, 4), (-3, 0, 0), (-7, -6, 8), (0, 0, 0)],
        "Antenna": [0, -13, -8, 8, 15, 0],
        "Boom.L": [(0, 0, 0), (-32, -10, 0), (-22, -9, 0), (-15, -16, 0), (-19, -22, 0), (0, 0, 0)],
        "Elbow.L": [0, -29, -23, -15, -18, 0],
        "Palm.L": [(0, 0, 0), (3, 0, -12), (-3, 0, -5), (-4, 0, 49), (-4, 0, 53), (0, 0, 0)],
        "Hip.L": [(0, 0, 0)] * 4 + [(8, 10, 0), (0, 0, 0)],
        "Knee.L": [0, 0, 0, 0, 58, 0],
        "Ankle.L": [(0, 0, 0)] * 4 + [(-7, 0, 0), (0, 0, 0)],
    }
    for i, marker in enumerate(spec["reference_motion_study_24fps"]):
        frame = marker["frame"]
        scene.timeline_markers.new(marker["pose"], frame=frame)
        root = bpy.data.objects["Root"]
        root.location.z = 0.22 if i == 4 else 0
        root.keyframe_insert(data_path="location", frame=frame)
        for name, keys in tracks.items():
            angles = keys[i] if isinstance(keys[i], tuple) else (keys[i], 0, 0)
            for sign in (1, -1) if name.endswith(".L") else (1,):
                obj = bpy.data.objects[name if sign == 1 else name.replace(".L", ".R")]
                x, y, z = angles
                if i == 4 and name == "Hip.L" and sign < 0:
                    x, y = 22, -11
                obj.rotation_euler = tuple(map(radians, (x, sign * y, sign * z)))
                obj.keyframe_insert(data_path="rotation_euler", frame=frame)
        for side, sign in (("L", 1), ("R", -1)):
            for kind, direction in (("Outer", -1), ("Inner", 1)):
                obj = bpy.data.objects[f"Jaw{kind}.{side}"]
                obj.rotation_euler.y = radians(sign * direction * (0, 0, 52, 147, 147, 0)[i])
                obj.keyframe_insert(data_path="rotation_euler", frame=frame)
    # Both hands share one keyed material. Keep the lenses dark while grasping.
    power = bpy.data.materials[ION].node_tree.nodes["Principled BSDF"].inputs["Emission Strength"]
    for frame, level in [(1, 0), (44, 0), (56, 7.5), (74, 7.5), (84, 0), (96, 0)]:
        power.default_value = level
        power.keyframe_insert(data_path="default_value", frame=frame)
    scene.frame_set(1)


def export(path):
    """Map source frame 1 to glTF t=0 for transforms and material pointers alike.

    Blender's slide-to-zero option leaves pointer tracks one frame behind
    object tracks. Move all keys together only during background export.
    """
    scene = bpy.context.scene
    start, end, frame = scene.frame_start, scene.frame_end, scene.frame_current
    curves = [
        curve
        for action in bpy.data.actions
        for layer in action.layers
        for strip in layer.strips
        for bag in strip.channelbags
        for curve in bag.fcurves
    ]

    def shift(delta):
        for curve in curves:
            for key in curve.keyframe_points:
                key.co_ui = (key.co.x + delta, key.co.y)
            curve.update()

    shift(-start)
    try:
        scene.frame_start, scene.frame_end = 0, end - start
        scene.frame_set(0)
        export_clip(path)
    finally:
        shift(start)
        scene.frame_start, scene.frame_end = start, end
        scene.frame_set(frame)


def export_clip(path):
    result = bpy.ops.export_scene.gltf(
        filepath=str(path),
        export_format="GLB",
        export_yup=True,
        export_animations=True,
        export_animation_mode="ACTIVE_ACTIONS",
        export_nla_strips_merged_animation_name="unit-07",
        export_frame_range=True,
        export_force_sampling=True,
        export_pointer_animation=True,
        export_skins=False,
        export_morph=False,
        export_texcoords=True,
        export_normals=True,
        export_extras=True,
    )
    if result != {"FINISHED"}:
        raise RuntimeError("GLB export failed")
    root = bpy.context.scene.objects.get("Root")
    if root and root.get("loadout") == "combat":
        guard_defaults(path)


def guard_defaults(path):
    """Use the equipped guard as the static glTF fallback.

    In a player without material animation support, blue assembly and the
    eye transition are absent, but all rigid equipment is still visible.
    Copy only the unanimated defaults. Keep the sampler bytes untouched.
    """
    from unit07_deployment import switched_finish

    raw = path.read_bytes()
    size = struct.unpack_from("<I", raw, 12)[0]
    doc = json.loads(raw[20 : 20 + size])
    (clip,) = doc["animations"]
    frame = 51
    for channel in clip["channels"]:
        target = channel["target"]
        sampler = clip["samplers"][channel["sampler"]]
        acc = doc["accessors"][sampler["output"]]
        view = doc["bufferViews"][acc["bufferView"]]
        width = {"SCALAR": 1, "VEC3": 3, "VEC4": 4}[acc["type"]]
        if acc["componentType"] != 5126 or acc["count"] != 96 or "sparse" in acc:
            raise ValueError("Guard fallback needs 96 float samples")
        start = 28 + size + view.get("byteOffset", 0) + acc.get("byteOffset", 0)
        index = start + (frame - 1) * view.get("byteStride", 4 * width)
        values = struct.unpack_from("<" + "f" * width, raw, index)
        if target["path"] == "pointer":
            path_parts = target["extensions"]["KHR_animation_pointer"]["pointer"].split("/")
            if path_parts[1] != "materials":
                raise ValueError("Only PBR material pointers expected")
            owner = doc["materials"][int(path_parts[2])]
            # A linear alpha crossfade would expose the underlying rail and
            # draw two overlapping shells on high refresh rate displays.
            if path_parts[-1] == "baseColorFactor" and switched_finish(owner["name"]):
                sampler["interpolation"] = "STEP"
            for key in path_parts[3:-1]:
                owner = owner[key]
            owner[path_parts[-1]] = values if width > 1 else values[0]
        else:
            doc["nodes"][target["node"]][target["path"]] = values

    payload = json.dumps(doc, separators=(",", ":")).encode()
    payload += b" " * (-len(payload) % 4)
    header = struct.pack("<4sIII4s", b"glTF", 2, len(raw) - size + len(payload), len(payload), b"JSON")
    path.write_bytes(header + payload + raw[20 + size :])


def build(out):
    if not bpy.app.background:
        raise RuntimeError("Run as a background job in a clean process")
    start = time.monotonic()
    spec = json.loads(SPEC.read_text())
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.name = spec["designation"]
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.length_unit = "MILLIMETERS"
    scene.render.filepath = "//"
    bpy.context.preferences.filepaths.save_version = 0
    bpy.context.preferences.filepaths.file_preview_type = "NONE"
    palette()
    rig(spec)
    assemble()
    motion(spec)
    # Save useful framing for artists, without a camera or a viewport render.
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                space = area.spaces.active
                space.shading.color_type = "MATERIAL"
                view = space.region_3d
                view.view_location = (0, 0, 0.5)
                view.view_distance = 1.4
                view.view_perspective = "ORTHO"
                view.view_rotation = Vector((-0.41, 0.88, -0.12)).to_track_quat("-Z", "Y")
    out.mkdir(parents=True, exist_ok=True)
    meshes = [o for o in scene.objects if o.type == "MESH"]
    print(f"Built {len(meshes)} rigid meshes, {sum(len(o.data.loop_triangles) for o in meshes)} triangles")
    # Failed geometry checks must leave the previous deliverables intact.
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        staging = Path(tmp)
        bpy.ops.wm.save_as_mainfile(filepath=str(staging / "unit-07.blend"), compress=True)
        export(staging / "unit-07.glb")
        print(json.dumps(verify(staging / "unit-07.glb", write=True)))
        for suffix in ("blend", "glb", "manifest.json"):
            file = staging / f"unit-07.{suffix}"
            file.replace(out / file.name)
    print(f"unit-07 built in {time.monotonic() - start:.3f}s")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("--cycles-device", choices=["CPU"], default="CPU")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else [])
    build(args.out.resolve())
