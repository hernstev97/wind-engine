"""Reopen optional Blender sources, import the three GLBs and reject new contacts."""

import argparse
import itertools
import json
import sys
import tempfile
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_unit07 import export
from unit07_deployment import MOUNTS, SWAP, TOOL_MOUNTS, shell_forms, switched_finish
from unit07_intervals import certify_motion
from verify_unit07 import DEFAULT, require, sha
from verify_unit07_modes import (
    CLODS,
    DIRECTORY,
    DUST,
    MODES,
    PLUMES,
    ModeGLB,
    verify_modes,
)


def load(asset):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s = bpy.context.scene
    s.render.engine = "CYCLES"
    s.cycles.device = "CPU"
    s.render.fps = 24
    bpy.ops.import_scene.gltf(filepath=str(asset.resolve()), import_shading="NORMALS")
    s.frame_set(0)
    return s


def geometry(scene):
    return {o.name: [t.vertices[:] for t in o.data.loop_triangles] for o in scene.objects if o.type == "MESH"}


def trees(scene, triangles):
    result = {}
    for name, ids in triangles.items():
        obj = scene.objects[name]
        result[name] = BVHTree.FromPolygons(
            [obj.matrix_world @ v.co for v in obj.data.vertices], ids, all_triangles=True
        )
    return result


def joint_pairs(scene, triangles, moving=()):
    return [
        (a, b)
        for a, b in itertools.combinations(sorted(triangles), 2)
        if scene.objects[a].parent != scene.objects[b].parent or a in moving or b in moving
    ]


def bind_pairs():
    scene = load(DEFAULT)
    triangles = geometry(scene)
    initial = trees(scene, triangles)
    return {(a, b) for a, b in joint_pairs(scene, triangles) if initial[a].overlap(initial[b])}


def check_surface(asset):
    for name, points in asset.points.items():
        faces = asset.faces[name].tolist()
        tree = BVHTree.FromPolygons(points.tolist(), faces, all_triangles=True)
        for i, j in tree.overlap(tree):
            require(not set(faces[i]).isdisjoint(faces[j]), f"{name}: self-intersecting triangles {i}, {j}")


def check_source(path, sources):
    bpy.ops.wm.open_mainfile(filepath=str((sources / path.with_suffix(".blend").name).resolve()), load_ui=False)
    scene = bpy.context.scene
    require(scene.render.engine == "CYCLES" and scene.cycles.device == "CPU", "expected CPU Cycles")
    if path.stem == "unit-07-combat":
        require(scene.frame_current == 51, "combat source must open in the equipped pose")
    require(not bpy.utils.blend_paths() and all(im.packed_file for im in bpy.data.images), "unpacked images")
    for obj in scene.objects:
        require(
            obj.type in ("MESH", "EMPTY") and not obj.modifiers and not obj.constraints,
            f"{obj.name}: deformation or constraint",
        )
    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / path.name
        export(target)
        require(sha(target) == sha(path), f"{path.name}: source re-export differs")


def armor_seats(scene, triangles):
    """Test the 23 armor seats and both detachable tool heads.

    Moving a copy of the plate less than 1 mm into contact bounds the
    gap, including edge-edge seats with no close vertices. Separate
    continuous tests certify the original motion without this test shift.
    Check connectivity of all pieces of each individual assembly as well.
    """
    scene.frame_set(50)
    current = trees(scene, triangles)
    gaps = {}
    forms = shell_forms()
    for key, (joint, approach, *_) in (MOUNTS | TOOL_MOUNTS).items():

        def children(parent):
            return {o.name for o in scene.objects[parent].children if o.type == "MESH"}

        # A hidden transit part must never be the only physical connection
        # between two parts of the equipped model, or vice versa.
        all_parts = children(key)
        for hidden in ("Combat", "Transit"):
            active = {name for name in all_parts if forms.get(name) != hidden}
            require(active, f"{key}: missing geometry")
            reached = {min(active)}
            while todo := active - reached:
                touched = {a for a in todo if any(current[a].overlap(current[b]) for b in reached)}
                require(touched, f"{key}: unattached armor {sorted(todo)}")
                reached.update(touched)
        # Only a shared anchor can support both shell versions.
        members = all_parts - forms.keys()
        axis = scene.objects[key].matrix_world.to_3x3() @ Vector(approach).normalized()
        surfaces = children(joint)

        def touches(distance, members=members, axis=axis, surfaces=surfaces):
            for name in sorted(members):
                obj = scene.objects[name]
                shifted = [obj.matrix_world @ v.co - axis * (distance / 1000) for v in obj.data.vertices]
                probe = BVHTree.FromPolygons(shifted, triangles[name], all_triangles=True)
                if any(probe.overlap(current[k]) for k in surfaces):
                    return True
            return False

        low, high = 0, 1
        require(not touches(low) and touches(high), f"{key}: armor not seated within 1 mm")
        for _ in range(10):
            mid = (low + high) / 2
            if touches(mid):
                high = mid
            else:
                low = mid
        gaps[key] = high
    return gaps


def verify_light(material, prop, values):
    inputs = material.node_tree.nodes["Principled BSDF"].inputs
    if prop == "baseColorFactor":
        alpha = inputs["Alpha"]
        if alpha.is_linked:
            node = alpha.links[0].from_node
            require(node.type == "MATH" and node.operation == "MULTIPLY", "expected a multiplied alpha texture")
            alpha = node.inputs[1]
        error = abs(alpha.default_value - values[-1])
        base = inputs["Base Color"]
        if base.is_linked:
            blend = base.links[0].from_node
            if blend.type == "TEX_IMAGE":
                # Texture-only color is multiplied by the identity factor.
                return max(error, np.abs(values[:3] - 1).max())
            require(blend.type == "MIX" and blend.blend_type == "MULTIPLY", "missing base color factor")
            base = next(plug for plug in blend.inputs[6:8] if not plug.is_linked)
        return max(error, np.abs(np.asarray(base.default_value[:3]) - values[:3]).max())
    if prop == "emissiveStrength":
        return abs(inputs["Emission Strength"].default_value - values[0])
    return np.max(np.abs(np.asarray(inputs["Emission Color"].default_value[:3]) - values))


def check_mode(mode, path, bind, sources):
    if sources:
        check_source(path, sources)
    asset = ModeGLB(path)
    asset.read_motion(mode)
    check_surface(asset)
    scene = load(path)
    triangles = geometry(scene)
    require(set(asset.points) == set(triangles), "mesh list changed on import")
    # The animated fine dust is an explicitly verified translucent optical
    # volume. Keep all hardware, exhaust and all 120 solid grains in the test.
    visual_only = set(DUST) if mode == "terraforming" else set()
    solids = {k: v for k, v in triangles.items() if k not in visual_only}
    pairs = joint_pairs(scene, solids, asset.translation)
    seats = armor_seats(scene, triangles) if mode == "combat" else None
    effects = (
        set(CLODS)
        | visual_only
        | {"focus.L", "focus.R"}
        | {name + "." + side for side in "LR" for name in PLUMES}
    )
    matrices = np.stack([asset.world[name] for name in asset.names], axis=1)
    matrices[:, :, :3, 3] /= 1000
    objects = [scene.objects[name] for name in asset.names]
    max_error = max_light = 0.0
    for frame in range(1, 97):
        scene.frame_set(frame - 1)
        actual = np.array([o.matrix_world[:] for o in objects])
        error = np.abs(actual - matrices[frame - 1]).max()
        require(error < 0.000005, f"{mode} frame {frame}: transform drift {error}")
        max_error = max(max_error, error)
        for (mat, prop), track in asset.pointers.items():
            error = verify_light(bpy.data.materials[mat], prop, track[frame - 1])
            require(error < 0.00001, f"{mode} frame {frame}: {mat}/{prop} channel drift {error}")
            max_light = max(max_light, error)
        current = trees(scene, solids)
        if frame == 1:
            for a in set(triangles) - effects:
                require(
                    any(current[a].overlap(current[b]) for b in triangles if b != a and b not in effects),
                    f"{mode}: unattached {a}",
                )
        for a, b in pairs:
            if (a, b) not in bind:
                require(not current[a].overlap(current[b]), f"{mode} frame {frame}: {a} intersects {b}")
    if mode == "combat":
        for fraction in (0.25, 0.5, 0.99):
            scene.frame_set(SWAP - 2, subframe=fraction)
            for name, prop in asset.pointers:
                form = switched_finish(name)
                if prop == "baseColorFactor" and form:
                    keyed = asset.pointers[name, prop][SWAP - 2]
                    require(keyed[3] == float(form == "Transit"), f"{name}: wrong shell phase")
                    drift = verify_light(bpy.data.materials[name], prop, keyed)
                    require(drift < 1e-5, f"{name}: overlapped shells")
    print(f"Checked {mode} import, testing all joint intervals", flush=True)
    rotations = {name: r for name, r in asset.rotation.items() if not np.all(r == np.eye(3))}
    separation = certify_motion(asset, rotations, bind, translations=asset.translation, visual_only=visual_only)
    return {
        "sha256": sha(path),
        "frames": 96,
        "new_contacts": 0,
        "max_matrix_component_error": float(max_error),
        "max_material_error": float(max_light),
        "animated_material_channels": len(asset.pointers),
        "non_solid_dust": len(visual_only),
        "armor_seat_upper_bounds_mm": seats,
        "reexport_identical": True if sources else None,
        "separation": separation,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=DIRECTORY)
    parser.add_argument(
        "--sources", type=Path, help="Directory containing the three original packed Blender sources"
    )
    parser.add_argument("--cycles-device", choices=["CPU"], default="CPU")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :])
    verify_modes(args.out)
    bind = bind_pairs()
    result = {}
    for mode in MODES:
        result[mode] = check_mode(mode, args.out / f"unit-07-{mode}.glb", bind, args.sources)
    print(json.dumps({"status": "PASS", "bind_contact_pairs": len(bind), "variants": result}))


if __name__ == "__main__":
    main()
