"""Equipment sockets and surface treatments for the three playable loadouts."""

from math import cos, sin, tau

import bpy
import numpy as np
from mathutils import Matrix, Vector
from unit07_mesh import BLACK, DARK, GUN, ION, ORANGE, SILVER, Y, Z, beam, drum, turned


def socket(name):
    """Build the assembly in its own local millimeter coordinates before attaching it."""
    node = bpy.data.objects.new(name, None)
    bpy.data.collections["unit-07"].objects.link(node)
    node.empty_display_size = 0.02
    node.empty_display_type = "PLAIN_AXES"
    return node


def mount(node, parent, frame):
    bpy.context.view_layer.update()
    node.parent = bpy.data.objects[parent]
    node.matrix_basis = node.parent.matrix_world.inverted() @ frame


def transform(pos, axes):
    frame = axes.to_4x4()
    frame.translation = Vector(pos) / 1000
    return frame


def grip_frame(side):
    """The opposing pad flats are 26 mm apart. Put the bar between their real contact patches."""
    return bpy.data.objects["Palm." + side].matrix_world @ Matrix.Translation(Vector((0, -0.071, -0.1295)))


def handle(name, parent, palm, frame):
    local = frame.inverted() @ palm
    p = local.translation * 1000
    v = local.to_3x3() @ Y
    a, b = p - 65 * v, p + 65 * v
    beam(name + "_grip", parent, a, b, 12.85, BLACK, 1, n=16)
    for i, t in enumerate((-57, 57)):
        drum(f"{name}_ferrule_{i}", parent, p + t * v, v, 17, 12, SILVER, 2, n=12)
    return a, b


def coating(name, color, strength, rgba=None, double=False):
    """A packed base-color texture supplies glTF alpha. Emission remains a standard PBR input."""
    mat = bpy.data.materials.new(name)
    if not mat.use_nodes:
        mat.use_nodes = True
    mat.use_backface_culling = not double
    tree = mat.node_tree
    shader = tree.nodes["Principled BSDF"].inputs
    shader["Base Color"].default_value = (*color, 1)
    shader["Roughness"].default_value = 0.28
    shader["Metallic"].default_value = 0.2
    shader["Emission Color"].default_value = (*color, 1)
    shader["Emission Strength"].default_value = strength
    if rgba is not None:
        mat.surface_render_method = "BLENDED"
        tex = bpy.data.images.new(name, width=rgba.shape[1], height=rgba.shape[0], alpha=True)
        tex.pixels.foreach_set(np.ascontiguousarray(rgba, dtype=np.float32).ravel())
        tex.alpha_mode = "STRAIGHT"
        tex.file_format = "PNG"
        tex.pack()
        node = tree.nodes.new("ShaderNodeTexImage")
        node.location = (-640, 320)
        node.image = tex
        tree.links.new(node.outputs["Color"], shader["Base Color"])
        tree.links.new(node.outputs["Alpha"], shader["Alpha"])
    return name


def project(obj, uv):
    mesh = obj.data
    layer = mesh.uv_layers.active
    for loop in mesh.loops:
        p = mesh.vertices[loop.vertex_index].co * 1000
        layer.data[loop.index].uv = uv(p)


def flight():
    """Concentric translucent shells with separate hot cores. All dimensions are fixed."""
    # Illuminate the machined lip of each active nozzle as well as its recessed
    # lens, so the aperture remains visible at grazing angles.
    for side in "LR":
        nozzle = bpy.data.objects["nozzle." + side].data
        nozzle.materials.append(bpy.data.materials[ION])
        for face in nozzle.polygons:
            if face.center.z < -0.0274:
                face.material_index = len(nozzle.materials) - 1
    # The folded jaws leave room for a flared thrust bell. The silver lip
    # and luminous throat face the exhaust and remain visible when braking.
    turned(
        "bell",
        "Palm.L",
        (222, -63, 394),
        Z,
        [
            (-18, 29, GUN),
            (-22, 47, ORANGE),
            (-42, 52, DARK),
            (-55, 52, GUN),
            (-61, 48, SILVER),
            (-61, 41, ION),
            (-56, 35, ION),
            (-26, 20, DARK),
        ],
        DARK,
        closed=True,
        n=14,
        smooth=44,
    )
    for side in "LR":
        for key in ("claw_shoe_outer", "claw_shoe_inner", "claw_flank_outer", "claw_flank_inner"):
            bpy.data.objects[key + "." + side].data.materials[0] = bpy.data.materials[ORANGE]
    t = np.linspace(0, 1, 128)[:, None]
    for name, length, base, flare, color, power, opacity in [
        ("halo", 589, 19.5, 121, (0.008, 0.70, 1.0), 2.4, 0.10),
        ("exhaust", 581, 18.8, 94, (0.015, 0.76, 1.0), 3.0, 0.22),
        ("corona", 555, 18.2, 73, (0.025, 0.79, 1.0), 4.25, 0.39),
        ("jet", 527, 17.4, 59, (0.12, 0.94, 1.0), 6.0, 0.64),
        ("hot_core", 362, 17, 39, (0.59, 0.97, 1.0), 10, 0.86),
        ("arc", 132, 16, 30, (0.58, 0.995, 1.0), 14, 1.0),
    ]:
        tex = np.empty((128, 4, 4))
        tex[:, :, :3] = color
        tex[:, :, 3] = opacity * (1 - t) ** 1.05
        material = coating(name, color, power, tex)
        # Recess the hot end just within the aperture. Keep fields separate from the rigid hardware.
        shape = [
            (-length, flare),
            (-38 - 0.35 * (19.5 - base), 1.77 * base),
        ]
        turned(name, "Palm.L", (222, -63, 370.3), Z, shape, material, n=10, smooth=40)
        for side in "LR":
            obj = bpy.data.objects[name + "." + side]
            obj["effect"] = "exhaust"
            project(obj, lambda p, length=length: (0.5, 0.004 - 0.992 * p.z / length))


def ring(name, parent, pos, axis, radius, width, length, material, n=20):
    h = length / 2
    e = min(2, width * 0.3, h * 0.45)
    turned(
        name,
        parent,
        pos,
        axis,
        [
            (-h, radius - e),
            (-h + e, radius),
            (h - e, radius),
            (h, radius - e),
            (h, radius - width),
            (-h, radius - width),
        ],
        material,
        n=n,
        closed=True,
    )


def studs(name, parent, origin, u, v, radius, n=6, size=4):
    axis = u.cross(v)
    for i in range(n):
        pos = Vector(origin) + radius * (cos(tau * i / n) * u + sin(tau * i / n) * v)
        drum(f"{name}_{i:02}", parent, pos, axis, size, 3.8, SILVER, 0.6, n=6)
