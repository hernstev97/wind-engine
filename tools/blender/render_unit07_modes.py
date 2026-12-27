"""Film the three equipped GLBs without changing their poses, materials or effects."""

import argparse
import json
import sys
from math import cos, radians, sin
from pathlib import Path

import bpy
from mathutils import Vector

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from render_unit07 import ROOT, SHOTS, aim, capture, softbox, studio, write_still
from unit07_shots import ANGLES, ASSEMBLY, CAMERAS, HERO
from verify_unit07 import sha
from verify_unit07_modes import DIRECTORY, MODES


def studio_floor(scene, mode):
    """Feather the matte edge of a lit paper floor into the contact sheet."""
    floor = scene.objects["Ground"]
    floor.is_shadow_catcher = False
    mat = floor.data.materials[0]
    mat.use_nodes = True
    nodes = mat.node_tree.nodes
    link = mat.node_tree.links.new
    shader = nodes["Principled BSDF"]
    shader.inputs["Base Color"].default_value = (0.52, 0.446, 0.424, 1)
    shader.inputs["Roughness"].default_value = 0.84
    node = nodes.new("ShaderNodeVectorMath")
    node.operation = "DISTANCE"
    link(nodes.new("ShaderNodeNewGeometry").outputs["Position"], node.inputs[0])
    node.inputs[1].default_value = (-0.15, -0.32, 0) if mode == "terraforming" else (0, -0.08, 0)
    fade = nodes.new("ShaderNodeMapRange")
    fade.interpolation_type = "SMOOTHSTEP"
    link(node.outputs["Value"], fade.inputs["Value"])
    fade.inputs["From Min"].default_value = 0.69 if mode == "flight" else 0.4
    fade.inputs["From Max"].default_value = 1.1
    fade.inputs["To Min"].default_value = 0.72
    fade.inputs["To Max"].default_value = 0
    mix = nodes.new("ShaderNodeMixShader")
    link(fade.outputs[0], mix.inputs[0])
    link(nodes.new("ShaderNodeBsdfTransparent").outputs[0], mix.inputs[1])
    link(shader.outputs[0], mix.inputs[2])
    link(mix.outputs[0], nodes["Material Output"].inputs["Surface"])
    if mode == "flight":
        # Studio lights only. Each is aligned to the actual emissive aperture
        # and follows its local -Z axis as the rig rises and falls.
        for side in "LR":
            light = bpy.data.lights.new("Nozzle spill", "SPOT")
            light.color = (0.025, 0.78, 1)
            light.energy = 18
            light.spot_size = radians(59)
            light.spot_blend = 1
            light.shadow_soft_size = 0.042
            item = bpy.data.objects.new(light.name, light)
            scene.collection.objects.link(item)
            item.parent = scene.objects["Palm." + side]
            item.location = (0, -0.018, -0.473)


def perspective(scene, path, center, azimuth, elevation, height, width, distance, roll, sx, sy, pixels):
    az, el = radians(azimuth), radians(elevation)
    c = scene.camera
    c.location = Vector(center) + distance * Vector((sin(az) * cos(el), -cos(az) * cos(el), sin(el)))
    aim(c, center)
    c.rotation_euler.rotate_axis("Z", radians(roll))
    c.data.type = "PERSP"
    c.data.sensor_fit = "HORIZONTAL"
    c.data.sensor_width = 36
    c.data.lens = 36 * distance / width
    c.data.shift_x, c.data.shift_y = sx, sy
    write_still(scene, path, height, width, pixels)


def render(mode, args):
    source = args.assets.resolve() / f"unit-07-{mode}.glb"
    digest = sha(source)
    scene = studio(source, args.samples)
    scene.cycles.transparent_max_bounces = 24
    scene.view_settings.exposure = -0.63 if mode == "combat" else -0.56
    if mode == "combat":
        # Warm front fill brings out the graphite flanks and the recessed vent.
        softbox("Bounce", (-0.2, -2.14, 0.65), 53, 2.1, 1.36, (1, 0.89, 0.76))
    if args.view != "angles":
        studio_floor(scene, mode)
    bpy.data.objects["Fill"].data.energy = 48
    for node in scene.compositor_effects[0].node_group.nodes:
        if node.type == "GLARE":
            node.inputs["Strength"].default_value = 0.55 if mode == "combat" else 0.41
            node.inputs["Size"].default_value = 0.29 if mode == "combat" else 0.25
    scene.render.use_persistent_data = args.view in ("clip", "assembly")
    target = args.out / args.view
    target.mkdir(exist_ok=True, parents=True)
    camera = CAMERAS[mode]
    if args.view == "hero":
        shots = [HERO[mode]]
    elif args.view == "assembly":
        shots = [(i, camera) for i in ASSEMBLY]
    elif args.view == "clip":
        shots = [(i, camera) for i in range(1, 97)]
    else:
        center = camera[0]
        shots = [(frame, (center, angle, 12, 1.86, 2.30)) for frame, angle in ANGLES.items()]
    report = target / f"{mode}.json"
    record = {
        "asset": digest,
        "engine": scene.render.engine,
        "device": scene.cycles.device,
        "blender": bpy.app.version_string,
        "scripts": [
            sha(Path(__file__).with_name(f))
            for f in ("render_unit07.py", "render_unit07_modes.py", "unit07_shots.py")
        ],
        "samples": args.samples,
        "density": args.density,
        "cameras": shots,
    }
    SHOTS.clear()
    if args.resume and report.exists():
        previous = json.loads(report.read_text())
        captures = previous.pop("captures")
        if previous != json.loads(json.dumps(record)):
            raise ValueError(f"{mode}: cannot resume with different inputs")
        SHOTS.update(captures)
    for frame, pose in shots:
        scene.frame_set(frame - 1)
        name = mode if args.view == "hero" else f"{mode}-{frame:02d}"
        path = target / f"{name}.png"
        if path.name in SHOTS and path.exists() and sha(path) == SHOTS[path.name]:
            continue
        camera_shot = capture if args.view == "angles" else perspective
        camera_shot(scene, path, *pose, args.density)
        # Persist only complete frames. A restarted CPU render can verify and reuse them.
        data = {**record, "captures": SHOTS}
        staging = report.with_suffix(".json.tmp")
        staging.write_text(json.dumps(data, indent=2) + "\n")
        staging.replace(report)
    if sha(source) != digest:
        raise ValueError(f"{mode}: input changed during capture")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--assets", type=Path, default=DIRECTORY)
    parser.add_argument("--out", type=Path, default=ROOT / "runs/unit-07/modes")
    parser.add_argument("--modes", nargs="+", choices=MODES, default=MODES)
    parser.add_argument("--samples", type=int, default=64)
    parser.add_argument("--density", type=int, default=1120)
    parser.add_argument("--view", choices=["hero", "clip", "angles", "assembly"], default="hero")
    parser.add_argument("--resume", action="store_true", help="reuse verified frames of the same job")
    parser.add_argument("--cycles-device", choices=["CPU"], default="CPU")
    options = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :])
    for name in ["combat"] if options.view == "assembly" else options.modes:
        render(name, options)
