"""The combat shell closes under a blue discharge. One skeleton drives both exteriors."""

import bpy
from mathutils import Vector
from unit07_assembly import key_value
from unit07_deployment import SWAP


def pigment(shader):
    base = shader["Base Color"]
    if not base.is_linked:
        return base
    mix = base.links[0].from_node
    if mix.type != "MIX" or mix.blend_type != "MULTIPLY" or mix.inputs[6].is_linked:
        raise ValueError("Expected enamel with a constant base tint")
    return mix.inputs[6]


LINERS = (
    "breastplate",
    "thigh_plate.",
    "thigh_inset.",
    "thigh_seam.",
    "shin_plate.",
    "shin_bead.",
    "shin_face.",
)


def liners():
    """The exposed white underplates close up behind the combat armor."""
    lining = {}
    for obj in bpy.context.scene.objects:
        if not obj.name.startswith(LINERS):
            continue
        for index, original in enumerate(obj.data.materials):
            if original.name not in lining:
                mat = original.copy()
                mat.name = "Liner " + original.name
                lining[original.name] = mat
            obj.data.materials[index] = lining[original.name]


def surge():
    """Illuminate the actual surfaces, including the boots, joints, visor and antenna.

    Retain the tonal order of the finishes. The emitter has its own existing
    charge sequence, and the lattice starts forming just after the change.
    """
    scene = bpy.context.scene
    liners()
    materials = {m for obj in scene.objects if obj.type == "MESH" for m in obj.data.materials}
    banks = {}
    for mat in sorted(materials, key=lambda x: x.name):
        if mat.name.startswith(("Field / ", "Cyan", "Iris ", "Focus")):
            continue
        inputs = mat.node_tree.nodes["Principled BSDF"].inputs
        banks[mat] = (pigment(inputs), inputs["Emission Color"], inputs["Emission Strength"])
    # Cache the charge on every part before layering in the final pulse.
    wave = [0, 0, 0.055, 0.24, 0.65, 0.95, 1, 1, 0.95, 0.76, 0.47, 0.24, 0.09, 0.018, 0, 0]
    keys = [1, *range(SWAP - 7, SWAP - 7 + len(wave)), 96]
    wave = [0, *wave, 0]
    sampled = {mat: [] for mat in banks}
    for frame in keys:
        scene.frame_set(frame)
        for mat, (_, rgb, strength) in banks.items():
            sampled[mat].append((Vector(rgb.default_value), strength.default_value))
    for mat, (base, rgb, strength) in banks.items():
        albedo = Vector(base.default_value)
        tone = (0.32 * albedo.x + 0.57 * albedo.y + 0.11 * albedo.z) ** 0.55
        cold = Vector((0.002, 0.05 + 0.13 * tone, 0.12 + 0.67 * tone, 1))
        blue = Vector((0.001, 0.263, 1, 1))
        level = 0.084 + 1.65 * tone
        if mat.name.endswith(("Safety orange", "Amber edge", "Chrome")):
            level += 0.43
        if mat.name.startswith(("Emitter / ", "Barrier / ")):
            level = max(level, min(2.3, max(p for _, p in sampled[mat])))
        for frame, amount, (color, power) in zip(keys, wave, sampled[mat]):
            pigment_color = albedo
            if mat.name.startswith("Liner ") and frame >= SWAP:
                pigment_color = Vector((0.052, 0.047, 0.044, 1))
            key_value(base, [(frame, pigment_color.lerp(cold, amount))])
            key_value(rgb, [(frame, color.lerp(blue, amount))])
            key_value(strength, [(frame, power * (1 - amount) + amount * level)])
