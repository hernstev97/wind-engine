"""Check packed source, byte-identical re-export and changing contacts in the imported clip."""

import argparse
import json
import sys
import tempfile
from pathlib import Path

import bpy
from mathutils import Vector
from mathutils.bvhtree import BVHTree

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_unit07 import OUT, export
from unit07_intervals import certify_motion
from verify_unit07 import GLB, SPEC, pivots, require, sha


def check_bind(scene, *, first_frame=1):
    scene.frame_set(first_frame)
    joints = pivots(json.loads(SPEC.read_text()))
    errors = []
    for name, (parent, position, _) in joints.items():
        obj = scene.objects[name]
        actual = obj.parent.name if obj.parent else "World"
        require(actual == parent, f"{name}: wrong parent after load")
        errors.append((obj.matrix_world.translation * 1000 - Vector(position)).length)
    require(max(errors) <= 1, "pivot drift after load")
    return round(max(errors), 7)


def check_source(folder):
    source, asset = folder / "unit-07.blend", folder / "unit-07.glb"
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False)
    require(
        not bpy.utils.blend_paths() and all(im.packed_file for im in bpy.data.images),
        "external paths or unpacked images",
    )
    require(
        bpy.context.scene.render.engine == "CYCLES" and bpy.context.scene.cycles.device == "CPU",
        "expected CPU Cycles",
    )
    check_bind(bpy.context.scene)
    for obj in bpy.context.scene.objects:
        require(
            obj.type in ("MESH", "EMPTY") and not obj.modifiers and not obj.constraints,
            f"{obj.name}: unexpected scene object or live deformation",
        )
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / asset.name
        export(path)
        require(sha(asset) == sha(path), "re-export differs from delivery")
    return asset


def check_motion(asset):
    """Report new intersections. Internal axle/socket overlaps in bind are intentional."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.render.fps = 24
    bpy.ops.import_scene.gltf(filepath=str(asset), import_shading="NORMALS")
    error = check_bind(scene, first_frame=0)
    binary = GLB(asset)
    tracks = binary.motion(pivots(json.loads(SPEC.read_text())))
    core = bpy.data.materials["Ion core"]
    for side in "LR":
        lens = scene.objects[f"thruster.{side}"]
        require(list(lens.data.materials) == [core], f"{lens.name}: expected shared nozzle material")
    shader = core.node_tree.nodes["Principled BSDF"].inputs
    meshes = [o for o in scene.objects if o.type == "MESH"]
    triangles = {o: [tri.vertices[:] for tri in o.data.loop_triangles] for o in meshes}
    pairs = [(a, b) for i, a in enumerate(meshes) for b in meshes[:i] if a.parent != b.parent]
    for frame in range(1, 97):
        scene.frame_set(frame - 1)
        color = shader["Emission Color"].default_value
        brightness = shader["Emission Strength"].default_value
        require(
            abs(color[2] * brightness - binary.power[frame - 1]) < 0.0001,
            f"frame {frame}: nozzle power changed on import",
        )
        trees = {
            o: BVHTree.FromPolygons(
                [o.matrix_world @ v.co for v in o.data.vertices], triangles[o], all_triangles=True
            )
            for o in meshes
        }
        contacts = {(a.name, b.name) for a, b in pairs if trees[a].overlap(trees[b])}
        if frame == 1:
            bind = contacts
            for obj in meshes:
                require(
                    any(trees[obj].overlap(trees[other]) for other in meshes if other != obj),
                    f"unattached mesh: {obj.name}",
                )
        require(not contacts - bind, f"frame {frame}: new intersections {sorted(contacts - bind)}")
        if frame == 74:
            require(abs(scene.objects["Root"].location.z - 0.22) < 1e-5, "no hover after import")
    print(
        json.dumps(
            {
                "status": "PASS",
                "sha256": sha(asset),
                "reexport_identical": True,
                "reimport_max_pivot_error_mm": error,
                "meshes": len(meshes),
                "frames": frame,
                "verified_nozzle_frames": len(binary.power),
                "bind_contact_pairs": len(bind),
                "new_intersections": 0,
                "separation": certify_motion(binary, tracks, bind),
            }
        )
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("--cycles-device", choices=["CPU"], default="CPU")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :])
    check_motion(check_source(args.out.resolve()))
