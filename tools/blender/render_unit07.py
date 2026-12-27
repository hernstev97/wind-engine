"""Reimport the GLB and photograph its rigid meshes in a CPU Cycles studio."""

import argparse
import hashlib
import json
import sys
from math import cos, degrees, radians, sin
from pathlib import Path

import bpy
from mathutils import Matrix, Vector

ROOT = Path(__file__).resolve().parents[2]
ASSET = ROOT / "assets/characters/default-robot"
SHOTS = {}


def aim(obj, point):
    obj.rotation_euler = (Vector(point) - obj.location).to_track_quat("-Z", "Y").to_euler()


def softbox(name, xyz, power, size, height, color):
    data = bpy.data.lights.new(name, "AREA")
    data.shape = "RECTANGLE"
    data.energy, data.size, data.size_y = power, size, height
    data.color = color
    obj = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(obj)
    obj.location = xyz
    aim(obj, (0, 0, 0.53))


def studio(asset, samples):
    if not bpy.app.background:
        raise RuntimeError("Run as a background job in a clean process")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = samples
    scene.cycles.use_denoising = True
    scene.cycles.denoiser = "OPENIMAGEDENOISE"
    scene.cycles.denoising_use_gpu = False
    scene.cycles.max_bounces = 5
    scene.cycles.diffuse_bounces = 2
    scene.cycles.glossy_bounces = 3
    scene.cycles.seed = 7
    scene.render.fps = 24
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.render.film_transparent = True
    scene.view_settings.view_transform = "Khronos PBR Neutral"
    scene.view_settings.look = "None"
    scene.view_settings.exposure = -0.5
    scene.world = bpy.data.worlds.new("Studio")
    scene.world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.066, 0.063, 0.061, 1)
    scene.render.compositor_device = "CPU"
    scene.render.compositor_denoise_device = "CPU"
    tree = bpy.data.node_groups.new("Lens", "CompositorNodeTree")
    scene.compositor_effects.new("Lens").node_group = tree
    tree.interface.new_socket(name="Image", in_out="OUTPUT", socket_type="NodeSocketColor")
    source = tree.nodes.new("CompositorNodeRLayers")
    output = tree.nodes.new("NodeGroupOutput")
    glare = tree.nodes.new("CompositorNodeGlare")
    for key, value in [
        ("Type", "Bloom"),
        ("Quality", "High"),
        ("Strength", 0.2),
        ("Saturation", 1.5),
        ("Threshold", 1.45),
        ("Size", 0.22),
    ]:
        glare.inputs[key].default_value = value
    tree.links.new(source.outputs["Image"], glare.inputs["Image"])
    tree.links.new(glare.outputs["Image"], output.inputs["Image"])
    bpy.ops.import_scene.gltf(filepath=str(asset), import_shading="NORMALS")
    # glTF t=0 is source frame 1. Imported action keys start at Blender frame 0.
    scene.frame_set(0)
    camera = bpy.data.objects.new("Camera", bpy.data.cameras.new("Studio lens"))
    scene.collection.objects.link(camera)
    camera.data.type = "ORTHO"
    scene.camera = camera
    softbox("Key", (-1.6, -2.0, 2.8), 188, 1.6, 1.4, (1, 0.92, 0.85))
    softbox("Fill", (2.1, -0.8, 1.8), 66, 0.68, 2.1, (0.84, 0.92, 1))
    softbox("Rim", (-0.8, 1.7, 2.7), 235, 2.2, 0.46, (1, 0.94, 0.92))
    bpy.ops.mesh.primitive_plane_add(size=200, location=(0, 0, -0.0002))
    floor = bpy.context.object
    floor.name = "Ground"
    floor.is_shadow_catcher = True
    material = bpy.data.materials.new("Warm grey")
    material.diffuse_color = (0.72, 0.69, 0.67, 1)
    floor.data.materials.append(material)
    return scene


def capture(scene, path, center, azimuth, elevation, height, width, pixels):
    az, el = radians(azimuth), radians(elevation)
    scene.camera.location = Vector(center) + 4 * Vector((sin(az) * cos(el), -cos(az) * cos(el), sin(el)))
    aim(scene.camera, center)
    scene.camera.data.ortho_scale = max(width, height)
    write_still(scene, path, height, width, pixels)


def write_still(scene, path, height, width, pixels):
    scene.render.resolution_x = round(width * pixels)
    scene.render.resolution_y = round(height * pixels)
    scene.render.filepath = str(path)
    if scene.render.engine != "CYCLES" or scene.cycles.device != "CPU":
        raise RuntimeError("Expected Cycles CPU")
    if bpy.ops.render.render(write_still=True) != {"FINISHED"}:
        raise RuntimeError(f"Capture failed: {path}")
    SHOTS[path.name] = hashlib.sha256(path.read_bytes()).hexdigest()


def turnaround(scene, out, density):
    scene.frame_set(0)
    for name, angle in [("front", 0), ("side", 90), ("back", 180), ("quarter", 36)]:
        capture(
            scene, out / (name + ".png"), (0, 0, 0.5), angle, 7 if angle == 36 else 1.6, 1.12, 0.75, density
        )


def exhaust(scene):
    """Studio-only light plumes for the flight illustration, outside the asset."""
    jets = []
    for layer, (length, width, color, power) in enumerate(
        ((0.37, 0.055, (0.008, 0.55, 1, 1), 2.4), (0.23, 0.026, (0.04, 0.93, 1, 1), 4.7))
    ):
        material = bpy.data.materials.new(f"Studio exhaust {layer}")
        nodes, links = material.node_tree.nodes, material.node_tree.links

        def scalar(operation, x, y, nodes=nodes, links=links):
            op = nodes.new("ShaderNodeMath")
            op.operation = operation
            for i, value in enumerate((x, y)):
                if isinstance(value, (int, float)):
                    op.inputs[i].default_value = value
                else:
                    links.new(value, op.inputs[i])
            return op.outputs[0]

        uvw = nodes.new("ShaderNodeTexCoord")
        xyz = nodes.new("ShaderNodeSeparateXYZ")
        links.new(uvw.outputs["Generated"], xyz.inputs[0])
        distance = scalar("POWER", xyz.outputs["Z"], 1.5)
        facing = nodes.new("ShaderNodeLayerWeight").outputs["Facing"]
        profile = scalar("POWER", scalar("SUBTRACT", 1, facing), 3)
        opacity = scalar("MULTIPLY", profile, distance)
        transparent = nodes.new("ShaderNodeBsdfTransparent")
        emission = nodes.new("ShaderNodeEmission")
        emission.inputs[0].default_value = color
        mix = nodes.new("ShaderNodeAddShader")
        links.new(scalar("SUBTRACT", 1, opacity), transparent.inputs[0])
        links.new(scalar("MULTIPLY", power, opacity), emission.inputs[1])
        links.new(transparent.outputs[0], mix.inputs[0])
        links.new(emission.outputs[0], mix.inputs[1])
        links.new(mix.outputs[0], nodes["Material Output"].inputs["Surface"])
        for side in "LR":
            bpy.ops.mesh.primitive_cone_add(
                vertices=48, radius1=width, radius2=0.018 - 0.007 * layer, depth=length, end_fill_type="NOTHING"
            )
            cone = bpy.context.object
            cone.data.shade_smooth()
            cone.data.materials.append(material)
            cone.parent = scene.objects[f"thruster.{side}"]
            cone.location.z = -length / 2 - 0.005
            cone.visible_shadow = False
            jets.append(cone)
    return jets


def poses(scene, out, density):
    for frame, angle, elevation, y in [
        (1, 0, 1.6, 0),
        (20, 33, 6, -0.17),
        (36, -12, 4, -0.10),
        (56, 6, 2, 0),
        (74, -8, 2, -0.15),
        (96, 36, 7, 0),
    ]:
        scene.frame_set(frame - 1)
        effects = exhaust(scene) if frame == 74 else []
        capture(scene, out / f"pose-{frame:02d}.png", (0, y, 0.6), angle, elevation, 1.34, 1.25, density * 0.75)
        for obj in effects:
            bpy.data.objects.remove(obj, do_unlink=True)


def offset(group, obj):
    """Rigid exploded translations in mm. Never written back to the source file."""
    bone, part = obj.parent.name, obj.name
    if group == "core":
        if bone == "Antenna" or part == "antenna_socket":
            return 0, 0, -127
        if part == "neck":
            return 0, 0, -238
        if bone == "Head":
            return 0, 0, -178
        if bone == "Chest" or part.startswith("shoulder_socket"):
            return 0, 0, -309
        if bone == "Pelvis" or part in ("hip.L", "hip.R"):
            return 0, 0, -368
    if group == "arm":
        if bone == "Mount.L" and not part.startswith("shoulder_socket"):
            return -65, 16, -123
        if part == "elbow_axle.L":
            return -117, -14, -209
        if bone == "Boom.L":
            return -324, -23, -137
        if bone == "Elbow.L":
            return -311, 36, -211
        if bone in ("Palm.L", "JawInner.L", "JawOuter.L"):
            return -300, 65, -270
    if group == "leg":
        if part == "hip.L":
            return 0, 0, 393
        if bone == "Hip.L":
            return 0, 0, 307
        if part == "knee.L":
            return 0, 0, 248
        if bone == "Knee.L":
            return 0, 0, 177
        if part == "ankle.L":
            return 0, 0, 119
        if bone == "Ankle.L":
            return 0, 0, 0
    return None


def exploded(scene, out, density):
    scene.frame_set(0)
    origin = {o: o.location.copy() for o in scene.objects if o.type == "MESH" and o.parent}
    for group, angle, x in [("core", -17, 0), ("arm", 40, 0), ("leg", 28, 0.10)]:
        for obj, loc in origin.items():
            delta = offset(group, obj)
            obj.hide_render = delta is None
            if delta is not None:
                obj.location = loc + Vector(delta) / 1000
        capture(scene, out / (group + ".png"), (x, -0.025, 0.434), angle, 6, 0.96, 0.59, density * 1.2)
    for obj, loc in origin.items():
        obj.location = loc
        obj.hide_render = False


def hand_capture(scene, out, density, shots):
    # The camera frame follows the palm but preserves its size and the angle
    # to the nozzle. Individual digits always keep their exported rotations.
    hand = {"Elbow.L", "Palm.L", "JawInner.L", "JawOuter.L"}
    softbox("Bounce", (0.32, -1.35, -0.3), 38, 1.1, 0.52, (1, 0.98, 0.96))
    for obj in scene.objects:
        if obj.type == "MESH":
            obj.hide_render = obj.parent is None or obj.parent.name not in hand
    for frame, name in shots:
        scene.frame_set(frame - 1)
        palm = scene.objects["Palm.L"]
        local = Matrix.Translation(Vector((0, 0, 0.5))) @ palm.matrix_world.inverted()
        parts = {
            o: o.matrix_basis.copy()
            for o in scene.objects
            if o.type == "MESH" and o.parent and not o.hide_render
        }
        for obj in parts:
            obj.matrix_world = local @ obj.matrix_world
        capture(scene, out / (name + ".png"), (0, -0.036, 0.49), -6, -30, 0.33, 0.40, density)
        for obj, mat in parts.items():
            obj.matrix_basis = mat
    for obj in scene.objects:
        obj.hide_render = False
    bpy.data.objects.remove(scene.objects["Bounce"], do_unlink=True)


def mechanism(scene, out, density):
    hand_capture(scene, out, density * 1.78, [(1, "grip"), (36, "open"), (56, "thrust")])


def clip(scene, out, density):
    # Continuous readback from the imported GLB. No exhaust or pose overrides.
    scene.render.use_persistent_data = True
    data = []
    for frame in range(1, 97):
        scene.frame_set(frame - 1)
        quaternion = scene.objects["JawOuter.L"].rotation_quaternion
        angle = quaternion.to_axis_angle()[1]
        data.append(
            {
                "frame": frame,
                "jaw_deg": round(degrees(angle), 3),
                "lift_mm": round(scene.objects["Root"].location.z * 1000, 2),
            }
        )
        capture(scene, out / f"body-{frame:02d}.png", (0, -0.10, 0.6), 13, 3, 1.34, 1.32, 720 / 1.34)
    (out / "measurements.json").write_text(json.dumps(data, indent=2) + "\n")
    SHOTS["measurements.json"] = hashlib.sha256((out / "measurements.json").read_bytes()).hexdigest()
    # The detail camera hides most of the meshes. Rebuild Cycles' scene
    # instead of reusing its whole-body material cache across the visibility change.
    scene.render.use_persistent_data = False
    hand_capture(scene, out, 1410, [(i, f"hand-{i:02d}") for i in range(1, 97)])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--asset", type=Path, default=ASSET / "unit-07.glb")
    parser.add_argument("--out", type=Path, default=ROOT / "runs/unit-07")
    parser.add_argument("--samples", type=int, default=32)
    parser.add_argument("--density", type=int, default=1350)
    parser.add_argument("--cycles-device", choices=["CPU"], default="CPU")
    jobs = {"turnaround": turnaround, "parts": exploded, "hands": mechanism, "poses": poses, "clip": clip}
    parser.add_argument(
        "--views", nargs="+", choices=list(jobs), default=["turnaround", "parts", "hands", "poses"]
    )
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :])
    digest = hashlib.sha256(args.asset.read_bytes()).hexdigest()
    scene = studio(args.asset.resolve(), args.samples)
    args.out.mkdir(parents=True, exist_ok=True)
    for view in args.views:
        SHOTS.clear()
        jobs[view](scene, args.out, args.density)
        record = {
            "asset": digest,
            "captures": SHOTS,
            "engine": scene.render.engine,
            "device": scene.cycles.device,
            "samples": args.samples,
            "density": args.density,
        }
        (args.out / f"{view}.json").write_text(json.dumps(record) + "\n")


if __name__ == "__main__":
    main()
