"""Rebuild standalone combat, flight and terraforming loadouts from the unit-07 source."""

import argparse
import json
import sys
import tempfile
import time
from math import asin, atan2, radians
from pathlib import Path

import bpy
from mathutils import Euler, Matrix, Vector

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
from build_unit07 import OUT, SPEC, export
from unit07_acting import brace, display, expression, fly, guard, plant
from unit07_mesh import ION, X, Z, equipment_budget, palette, rig
from unit07_outfit import flight
from unit07_parts import assemble
from verify_unit07_modes import MODES, verify_modes


def set_angles(name, degrees, frame=None):
    item = bpy.data.objects[name]
    item.rotation_euler = tuple(map(radians, degrees))
    if frame is not None:
        item.keyframe_insert(data_path="rotation_euler", frame=frame)


def stance(drop, legs):
    """Flex each knee to reach the planted ankle and level the sole with the ankle's X and Y axes."""
    bpy.data.objects["Root"].location.z = -drop / 1000
    for sign, (pitch, spread, yaw) in zip((1, -1), legs):
        suffix = ".L" if sign > 0 else ".R"
        angles = (pitch, -sign * spread, sign * yaw)
        hip = Euler(tuple(map(radians, angles)), "XYZ").to_matrix()
        femur = bpy.data.objects["Knee" + suffix].location * 1000
        tibia = bpy.data.objects["Ankle" + suffix].location * 1000

        def height(knee, hip=hip, femur=femur, tibia=tibia):
            return 423 - drop + (hip @ (femur + Matrix.Rotation(radians(knee), 3, X) @ tibia)).z

        low, high = max(0, -pitch - 7), 95
        if not height(low) < 67 < height(high):
            raise ValueError(f"Unreachable foot at {angles}: {height(low)}, {height(high)}")
        for _ in range(32):
            mid = (low + high) * 0.5
            if height(mid) < 67:
                low = mid
            else:
                high = mid
        knee = (low + high) / 2
        up = (hip @ Matrix.Rotation(radians(knee), 3, X)).transposed() @ Z
        set_angles("Hip" + suffix, angles)
        set_angles("Knee" + suffix, (knee, 0, 0))
        bpy.data.objects["Ankle" + suffix].rotation_euler = (-asin(up.y), atan2(up.x, up.z), 0)


def arm(side, boom, spread, elbow, pitch, swivel):
    set_angles("Boom." + side, (boom, spread, 0))
    set_angles("Elbow." + side, (elbow, 0, 0))
    set_angles("Palm." + side, (pitch, 0, swivel))


def pose(mode):
    scene = bpy.context.scene
    core = bpy.data.materials[ION].node_tree.nodes["Principled BSDF"].inputs
    core["Emission Strength"].default_value = 7.5 if mode == "flight" else 0
    if mode == "flight":
        for sign, side in [(1, "L"), (-1, "R")]:
            set_angles("JawOuter." + side, (0, -sign * 147, 0))
            set_angles("JawInner." + side, (0, sign * 147, 0))
        fly()
    else:
        combat = mode == "combat"
        if combat:
            stance(124, [(-58.98, 15.20, 39.43), (-52.24, 23.93, 27.05)])
            set_angles("Pelvis", (0, 0, 20.34))
            set_angles("Chest", (4, 0, -20.34))
            arm("R", -21, 12, -32, -26, 0)
            arm("L", -13, -16, -38, -18, 0)
        else:
            stance(60, [(-22, 22, 19), (-26, 20, -5)])
            arm("R", -54, 19, -6, 39, -65)
            arm("L", -4, -4, -39, -27, -30)
    scene.frame_set(1)
    bpy.context.view_layer.update()


def build(mode, folder, sources):
    start = time.monotonic()
    spec = json.loads(SPEC.read_text())
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s = bpy.context.scene
    s.name = "unit-07"
    s.render.engine = "CYCLES"
    s.cycles.device = "CPU"
    s.render.fps = 24
    s.frame_start, s.frame_end = 1, 96
    s.unit_settings.system = "METRIC"
    s.unit_settings.length_unit = "MILLIMETERS"
    s.render.filepath = "//"
    bpy.context.preferences.filepaths.save_version = 0
    bpy.context.preferences.filepaths.file_preview_type = "NONE"
    palette(armored=mode == "combat")
    rig(spec)
    if mode == "flight":
        assemble(lambda: display(mode == "combat"))
    else:
        with equipment_budget(armored=mode == "combat"):
            assemble(lambda: display(mode == "combat"), armored=mode == "combat")
    if mode == "flight":
        flight()
    if mode == "combat":
        from unit07_combat import armor

        body = set(s.objects)
        with equipment_budget():
            armor()
        plates = set(s.objects) - body
    pose(mode)
    if mode == "combat":
        from unit07_assembly import deployment
        from unit07_combat import combat

        combat()
        deployment(plates)
        brace()
        guard()
    elif mode == "terraforming":
        from unit07_terraforming import terraforming

        terraforming()
        plant()
    expression(mode)
    if mode == "combat":
        from unit07_shift import surge

        surge()
    # Present the same fully assembled pose when opening the editable source or the static GLB.
    s.frame_set(51 if mode == "combat" else 1)
    markers = {
        "combat": {
            1: "Unarmored",
            5: "Summon",
            9: "Blink",
            19: "Suspended",
            23: "Lead boot",
            27: "Lead thigh",
            29: "Optic approaches",
            32: "Breastplate and lead wing",
            35: "Blue discharge",
            36: "Combat shell and focus",
            39: "Optic seated",
            43: "Armor revealed",
            46: "Shield seated",
            51: "Aim",
            56: "Pulse 1",
            70: "Pulse 2",
            87: "Check flank",
            96: "Guard",
        },
        "flight": {
            1: "Hover",
            13: "Anticipate",
            24: "Apex",
            25: "Brake",
            48: "Level",
            64: "Countersteer",
            72: "Dip",
            96: "Hover",
        },
        "terraforming": {
            1: "Ready",
            17: "Sight",
            25: "Brace",
            27: "Feed",
            37: "Scatter",
            53: "Lift",
            67: "Inspect",
            90: "Nod",
            96: "Hold",
        },
    }
    for frame, title in markers[mode].items():
        s.timeline_markers.new(title, frame=frame)
    bpy.data.objects["Root"]["loadout"] = mode
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                view = area.spaces.active.region_3d
                view.view_location = (0.077, -0.125, 0.475) if mode == "combat" else (0, -0.16, 0.54)
                view.view_distance = 1.86
                view.view_perspective = "ORTHO"
                direction = (-0.168, 0.976, -0.14) if mode == "combat" else (0.37, 0.91, -0.12)
                view.view_rotation = Vector(direction).to_track_quat("-Z", "Y")
                area.spaces.active.overlay.show_overlays = False
                area.spaces.active.shading.color_type = "MATERIAL"
    folder.mkdir(exist_ok=True, parents=True)
    path = folder / f"unit-07-{mode}.glb"
    if sources:
        bpy.ops.wm.save_as_mainfile(filepath=str(path.with_suffix(".blend")), compress=True)
    export(path)
    print(
        "BUILT",
        mode,
        sum(len(o.data.loop_triangles) for o in s.objects if o.type == "MESH"),
        time.monotonic() - start,
    )


def main():
    if not bpy.app.background:
        raise RuntimeError("Run as a background job in a clean process")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=OUT / "modes")
    parser.add_argument("--sources", action="store_true", help="also write the three packed .blend scenes")
    parser.add_argument("--cycles-device", choices=["CPU"], default="CPU")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else [])
    out = args.out.resolve()
    out.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        staging = Path(tmp)
        for name in MODES:
            build(name, staging, args.sources)
        print(json.dumps(verify_modes(staging, write=True)))
        for file in sorted(staging.iterdir()):
            file.replace(out / file.name)


if __name__ == "__main__":
    main()
