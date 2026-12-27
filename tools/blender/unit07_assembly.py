"""Rigid armor entering combat. Nothing stretches or changes topology."""

import bpy
from mathutils import Vector
from unit07_deployment import MOUNTS, SWAP, TOOL_MOUNTS, shell_forms
from unit07_outfit import socket

# The back edge of each machined seat clears its mating surface by about
# half a millimeter along the local approach axis. No mesh has to pass
# through the body to attach, including the two returns above each boot.
SEAT = {
    "Boot": [-0.0018, 0.3096, -0.0147],
    "Shin": [-0.0, 16.723, -1.982],
    "Hub": [0.4691, -0.0, -0.0283],
    "Spat": [2.8449, 0.0, 0.1707],
    "Kneecap": [0.3187, -4.9796, 2.43],
    "Thigh": [2.9314, -1.489, -1.6751],
    "Breast": [0.0, -5.8175, 0.3815],
    "Wing": [26.7229, -12.4963, 9.2281],
    "Crest": [0.0, 0.0, 5.11],
    "Plastron": [0.0, -2.0283, -0.0835],
    "Belt": [0.0, -19.5286, 0.6676],
    "Helmet": [0.0, -13.0253, 16.6886],
    "Collar": [16.0382, -45.726, 14.6733],
}


def panel_mount(obj):
    name = obj.name
    if name.startswith("helm_"):
        return (
            ("Armor.Collar.R" if name.endswith("_-1") else "Armor.Collar.L")
            if name.startswith(("helm_rail", "helm_lock", "helm_temples"))
            else "Armor.Helmet"
        )
    if name.startswith("chin_"):
        return "Armor.Belt"
    if name.startswith("plastron"):
        return "Armor.Plastron"
    if obj.parent.name == "Chest":
        return "Armor.Breast." + ("R" if name.endswith("_-1") else "L")
    for prefixes, key in [
        (("guard_",), "Wing"),
        (("crest",), "Crest"),
        (("cuirass",), "Thigh"),
        (("knee_",), "Kneecap"),
        (("hub_",), "Hub"),
        (("spat_",), "Spat"),
        (("greave",), "Shin"),
        (("toe_",), "Boot"),
    ]:
        if name.startswith(prefixes):
            return "Armor." + key + name[-2:]
    raise ValueError(f"{name}: no mounting rail")


def key_value(slot, samples):
    for frame, value in samples:
        slot.default_value = value
        slot.keyframe_insert(data_path="default_value", frame=frame)


def opacity(material):
    """Multiply pre-existing RGBA (the shield) by the same animated alpha."""
    material.surface_render_method = "BLENDED"
    tree = material.node_tree
    alpha = tree.nodes["Principled BSDF"].inputs["Alpha"]
    if not alpha.is_linked:
        return alpha
    factor = tree.nodes.new("ShaderNodeMath")
    factor.operation = "MULTIPLY"
    factor.location = (-290, 430)
    tree.links.new(alpha.links[0].from_socket, factor.inputs[0])
    tree.links.new(factor.outputs[0], alpha)
    return factor.inputs[1]


def materialize(original, label, birth, latch):
    """First the electric blue edges, then opaque ceramic and a short seating flash."""
    name = label + " / " + original.name
    if name in bpy.data.materials:
        return bpy.data.materials[name]
    mat = original.copy()
    mat.name = name
    shader = mat.node_tree.nodes["Principled BSDF"].inputs
    alpha = opacity(mat)
    arrival = [(1, 0), (birth, 0), (birth + 2, 0.39), (birth + 5, 0.89), (birth + 8, 1)]
    if label.endswith(" / Combat"):
        arrival = [(1, 0), (SWAP - 1, 0), (SWAP, 1), (96, 1)]
    elif label.endswith(" / Transit"):
        arrival += [(SWAP - 1, 1), (SWAP, 0), (96, 0)]
    else:
        arrival += [(96, 1)]
    key_value(alpha, arrival)
    if " / " in label:
        # Keep the swap binary even when scrubbing subframes in the source.
        action = mat.node_tree.animation_data.action
        for layer in action.layers:
            for strip in layer.strips:
                for bag in strip.channelbags:
                    for curve in bag.fcurves:
                        for point in curve.keyframe_points:
                            if point.co.x == SWAP - 1:
                                point.interpolation = "CONSTANT"
    emission = shader["Emission Color"]
    power = shader["Emission Strength"]
    steady = power.default_value
    tint = tuple(emission.default_value)
    peak = 6.4 if original.name in ("Safety orange", "Chrome", "Gasket", "Ivory edge") else 3.25
    emission.default_value = (0.008, 0.265, 1, 1)
    if steady:
        key_value(
            emission,
            [(1, emission.default_value[:]), (birth + 4, emission.default_value[:]), (latch, tint), (96, tint)],
        )
        pulses = [(1, 0), (birth, 0), (birth + 3, 5.2), (latch, steady), (96, steady)]
        if label == "Emitter":
            for hit in (56, 70):
                pulses.extend(
                    [
                        (hit - 5, steady),
                        (hit - 1, steady * 2.2),
                        (hit, steady * 7.5),
                        (hit + 2, steady * 0.65),
                        (hit + 5, steady),
                    ]
                )
    else:
        pulses = [
            (1, 0),
            (birth, 0),
            (birth + 2, peak),
            (birth + 5, peak * 0.59),
            (latch - 2, 0.28),
            (latch, peak * 0.56),
            (latch + 3, 0),
            (96, 0),
        ]
    key_value(power, sorted(pulses))
    return mat


def light_up(obj, label, birth, latch):
    for index, mat in enumerate(obj.data.materials):
        obj.data.materials[index] = materialize(mat, label, birth, latch)


def deployment(plates):
    rails = {}
    for key, (joint, vector, birth, latch) in (MOUNTS | TOOL_MOUNTS).items():
        rail = rails[key] = socket(key)
        rail.parent = bpy.data.objects[joint]
        rail["appear"] = birth
        rail["latch"] = latch
        delta = Vector(vector) / 1000
        # Pull the panel up first, then guide it into the rebate. The
        # terminal stroke stays on the mating axis for a clean landing.
        side = -1 if key.endswith(".R") else 1
        bend = Vector((0, 0, 0))
        if key.startswith("Armor.Wing"):
            bend = Vector((side * 0.011, -0.009, 0.021))
        elif key.startswith("Armor.Crest"):
            bend = Vector((side * 0.017, 0.011, 0.005))
        elif key == "Armor.Plastron":
            bend = Vector((0.004, 0, 0.018))
        lifts = [(birth + 3, 1.07, 0.7), (latch - 8, 0.83, 1)] if key in MOUNTS else [(birth + 2, 1.07, 0)]
        for f, fraction, arc in [
            (1, 1, 0),
            (birth, 1, 0),
            *lifts,
            (latch - 5, 0.55, 0.50),
            (latch - 3, 0.29, 0),
            (latch - 2, 0.18, 0),
            (latch - 1, 0.090, 0),
            (latch, 0, 0),
            (latch + 1, 0.027, 0),
            (latch + 3, 0, 0),
            (96, 0, 0),
        ]:
            rail.location = delta * fraction + bend * arc
            rail.keyframe_insert(data_path="location", frame=f)
    forms = shell_forms()
    for obj in sorted(plates, key=lambda x: x.name):
        key = panel_mount(obj)
        joint, _, birth, latch = MOUNTS[key]
        if obj.parent.name != joint:
            raise ValueError(f"{obj.name}: wrong joint")
        obj.parent = rails[key]
        seat = Vector(SEAT[key.split(".")[1]])
        if key.endswith(".R"):
            seat.x *= -1
        obj.location += seat / 1000
        finish = key.removeprefix("Armor.")
        if obj.name in forms:
            obj["shell"] = forms.pop(obj.name)
            finish += " / " + obj["shell"]
        light_up(obj, finish, birth, latch)
    if forms:
        raise ValueError(f"Missing replacement geometry: {sorted(forms)}")
    for parent, birth, latch in (("Emitter", 29, 39), ("Barrier", 32, 42)):
        for obj in sorted(bpy.data.objects[parent].children, key=lambda x: x.name):
            if obj.type != "MESH":
                continue
            if obj.name.startswith(("shield", "rim_")):
                obj.parent = rails["Projector"]
                light_up(obj, "Field", 36, 46)
            else:
                if obj.name.startswith(("muzzle", "emitter_center", "emitter_seal", "emitter_glass")):
                    obj.parent = rails["Optic"]
                light_up(obj, parent, birth, latch)
