"""Small closed-surface builders. Model in world mm, store rigid local meshes in m."""

from contextlib import contextmanager
from math import cos, radians, sin, tau

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector

X, Y, Z = Vector((1, 0, 0)), Vector((0, 1, 0)), Vector((0, 0, 1))
MIRROR = Matrix.Diagonal((-1, 1, 1))
_equipped = False
_armored = False


@contextmanager
def equipment_budget(*, armored=False):
    """Reserve triangles for tools and armor without changing the bind dimensions."""
    global _equipped, _armored
    before = _equipped, _armored
    _equipped, _armored = True, armored
    try:
        yield
    finally:
        _equipped, _armored = before


def pbr(name, srgb, metallic, roughness, emission=0):
    """Use one standard shader per glTF material, including for luminous optics."""
    color = [int(srgb[i : i + 2], 16) / 255 for i in (0, 2, 4)]
    rgba = [v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in color] + [1]
    material = bpy.data.materials.new(name)
    material.use_backface_culling = True
    material.diffuse_color = rgba
    material.metallic = metallic
    material.roughness = roughness
    if not material.use_nodes:
        material.use_nodes = True
    inputs = material.node_tree.nodes["Principled BSDF"].inputs
    inputs["Base Color"].default_value = rgba
    inputs["Metallic"].default_value = metallic
    inputs["Roughness"].default_value = roughness
    if name != GLASS:
        finish(material, inputs, rgba, roughness, name)
    if emission:
        inputs["Emission Color"].default_value = rgba
        inputs["Emission Strength"].default_value = emission
    return material


def swatch(name, field, data):
    image = bpy.data.images.new(name, width=len(field), height=len(field), alpha=False)
    image.colorspace_settings.name = "Non-Color" if data else "sRGB"
    image.pixels.foreach_set(field.astype(np.float32).ravel())
    image.file_format = "PNG"
    image.pack()
    return image


def surface_maps(armored):
    # Tileable, lightly freckled enamel. A second grain runs along brushed metal.
    rng = np.random.default_rng(7)
    n = 256
    noise = rng.normal(size=(n, n))
    fleck = (noise < -2.985).astype(float)
    soft = sum(np.roll(fleck, (x, y), (0, 1)) for x in (-1, 0, 1) for y in (-1, 0, 1))
    value = np.clip(0.983 + noise * 0.019 - 0.23 * fleck - 0.072 * soft, 0.34, 1)
    if armored:
        value = np.clip(0.992 + noise * 0.008, 0.94, 1)
    one = np.ones_like(noise)
    swatch("Enamel", np.stack([value, value, value, one], axis=2), False)
    for name, grain in [
        ("Powder coat", noise * 0.051 + soft * 0.13),
        ("Lathe grain", rng.normal(size=(n, 1)) * 0.028 + noise * 0.014),
    ]:
        swatch(name, np.stack([one, np.clip(0.8 + grain, 0.45, 1), one, one], axis=2), True)


def finish(material, inputs, rgba, roughness, name):
    nodes, links = material.node_tree.nodes, material.node_tree.links
    if name in (WHITE, ORANGE):
        pigment = nodes.new("ShaderNodeTexImage")
        pigment.image = bpy.data.images["Enamel"]
        pigment.location = (-1090, 550)
        mix = nodes.new("ShaderNodeMix")
        mix.data_type = "RGBA"
        mix.location = (-550, 525)
        mix.blend_type = "MULTIPLY"
        mix.inputs[0].default_value = 1.0
        mix.inputs[6].default_value = rgba
        links.new(pigment.outputs[0], mix.inputs[7])
        links.new(mix.outputs[2], inputs["Base Color"])
    texture = nodes.new("ShaderNodeTexImage")
    texture.image = bpy.data.images["Lathe grain" if name in (SILVER, CHROME) else "Powder coat"]
    texture.location = (-1120, 110)
    split = nodes.new("ShaderNodeSeparateColor")
    split.location = (-790, 110)
    links.new(texture.outputs[0], split.inputs[0])
    scale = nodes.new("ShaderNodeMath")
    scale.operation = "MULTIPLY"
    scale.location = (-550, 95)
    scale.inputs[1].default_value = roughness / 0.80
    links.new(split.outputs[1], scale.inputs[0])
    links.new(scale.outputs[0], inputs["Roughness"])


def palette(*, armored=False):
    surface_maps(armored)
    pbr("Porcelain", "e1d5c9" if armored else "e9ded4", 0.12, 0.43)
    pbr("Ivory edge", "c6b5a7", 0.16, 0.45)
    pbr("Safety orange", "f57f09" if armored else "fa8b04", 0.25, 0.42)
    pbr("Amber edge", "b65c09", 0.31, 0.40)
    pbr("Graphite", "565353", 0.42, 0.45)
    pbr("Gunmetal", "676363", 0.53, 0.43)
    pbr("Gasket", "211f20", 0.14, 0.53)
    pbr("Inlay", "302d2d", 0.10, 0.36)
    pbr("Brushed silver", "a8a3a2", 0.83, 0.38)
    pbr("Chrome", "cbc9c9", 0.87, 0.275)
    pbr("Visor", "1b1b1e", 0.76, 0.345)
    pbr("Optic seal", "125263", 0.42, 0.23)
    pbr("Cyan", "4cf4ff", 0.08, 0.24, 2.1)
    ion = pbr("Ion core", "19eaff", 0.11, 0.24, 7.5)
    # The unpowered lens is reflective graphite. The cyan is emitted light.
    ion.diffuse_color = (0.025, 0.028, 0.03, 1)
    ion.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = ion.diffuse_color


WHITE, EDGE, ORANGE, AMBER = "Porcelain", "Ivory edge", "Safety orange", "Amber edge"
DARK, GUN, BLACK, INK = "Graphite", "Gunmetal", "Gasket", "Inlay"
SILVER, CHROME, GLASS, SEAL, CYAN, ION = "Brushed silver", "Chrome", "Visor", "Optic seal", "Cyan", "Ion core"


def rig(spec):
    collection = bpy.data.collections.new("unit-07")
    bpy.context.scene.collection.children.link(collection)
    for p in spec["pivots"]:
        for side in (1, -1) if p["name"].endswith(".L") else (1,):
            name, parent = p["name"], p["parent"]
            if side < 0:
                name, parent = name.replace(".L", ".R"), parent.replace(".L", ".R")
            obj = bpy.data.objects.new(name, None)
            collection.objects.link(obj)
            obj.parent = bpy.data.objects.get(parent)
            obj.location = Vector((side * p["x_mm"], p["y_mm"], p["z_mm"])) / 1000
            if obj.parent:
                obj.location -= rest_position(obj.parent)
            obj.empty_display_type = "PLAIN_AXES"
            obj.empty_display_size = 0.018
            obj.rotation_mode = "XYZ"
            obj.lock_location = (not p["translates"],) * 3
            obj.lock_rotation = tuple(axis not in p["rotation_axes"] for axis in "XYZ")
            obj.lock_scale = (True,) * 3
            obj["rotation_axes"] = p["rotation_axes"]
            obj["pivot_id"] = p["id"]


def rest_position(obj):
    return obj.location + rest_position(obj.parent) if obj.parent else obj.location.copy()


def part(name, parent, verts, faces, materials, bevel=0, segments=2, smooth=40, origin=None):
    """Build the left assembly once. Reflect its mesh data, never its node scale."""
    if isinstance(materials, str):
        materials = [materials] * len(faces)
    if len(faces) != len(materials):
        raise ValueError(f"{name}: mismatched face materials")
    center = Vector(origin) if origin is not None else sum(verts, Vector()) / len(verts)
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([v - center for v in verts], [], faces)
    slots = list(dict.fromkeys(materials))
    for mat in slots:
        mesh.materials.append(bpy.data.materials[mat])
    for face, mat in zip(mesh.polygons, materials):
        face.material_index = slots.index(mat)

    bm = bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    # These bevels sit behind larger plates in the combat loadout.
    if _armored and name in (
        "thigh_frame",
        "serial_0",
        "head_sill",
        "rear_slot_0",
        "rear_slot_1",
        "thigh_seam",
        "thigh_inset",
        "pelvis_inset",
        "pelvis_rear",
        "cuff_latch_1",
        "cuff_latch_0",
        "cuff_tab_0",
        "cuff_tab_1",
    ):
        bevel = 0
    if bevel:
        if _armored and name in ("breastplate", "thigh_plate"):
            # Cuirass covers these bevels in combat. Retain the rounded profile
            # and spend the second bevel loop on the exterior plate instead.
            segments = 1
        elif _equipped and name not in ("breastplate", "shin_plate", "thigh_plate", "boom_housing"):
            segments = 1
        # Keep shallow changes of slope continuous across shaped armor.
        edges = [e for e in bm.edges if e.calc_face_angle(0) > radians(22)]
        bmesh.ops.bevel(
            bm,
            geom=edges,
            offset=bevel,
            segments=segments,
            profile=0.5,
            affect="EDGES",
            clamp_overlap=True,
            loop_slide=True,
        )
        # A clamped miter can yield almost coincident endpoints (model units are mm).
        bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=0.001)
        bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    if not all(e.is_manifold for e in bm.edges):
        raise ValueError(f"{name}: open surface")
    bmesh.ops.scale(bm, vec=(0.001,) * 3, verts=list(bm.verts))
    bm.to_mesh(mesh)
    bm.free()
    mesh.update()
    mesh.shade_smooth()
    mesh.set_sharp_from_angle(angle=radians(smooth))
    for side in (1, -1) if parent.endswith(".L") else (1,):
        key = parent if side > 0 else parent.replace(".L", ".R")
        label = name + (key[-2:] if key.endswith((".L", ".R")) else "")
        data = mesh if side > 0 else mesh.copy()
        if side < 0:
            data.transform(MIRROR.to_4x4())
            data.flip_normals()
            data.update()
        # Small repeating material tiles, planar-projected in part space.
        if any(m != GLASS for m in slots):
            layer = data.uv_layers.get("Finish") or data.uv_layers.new(name="Finish")
            for poly in data.polygons:
                normal = poly.normal
                axes = [i for i in range(3) if i != max(range(3), key=lambda k: abs(normal[k]))]
                for loop in poly.loop_indices:
                    xyz = data.vertices[data.loops[loop].vertex_index].co
                    layer.data[loop].uv = (xyz[axes[0]] * 6.25, xyz[axes[1]] * 6.25)
        data.name = label
        obj = bpy.data.objects.new(label, data)
        if obj.name != label:
            raise ValueError(f"duplicate object {label}")
        obj.parent = bpy.data.objects[key]
        obj.parent.users_collection[0].objects.link(obj)
        obj.location = (center if side > 0 else MIRROR @ center) / 1000 - rest_position(obj.parent)


def loft(name, parent, rings, mat, *, closed=False, **kwargs):
    """Connect ordered loops. A closed loft has a real bore. Open ends get caps."""
    n = len(rings[0])
    count = len(rings) if closed else len(rings) - 1
    faces, mats = [], []
    for i in range(count):
        a, b = i * n, (i + 1) % len(rings) * n
        for j in range(n):
            k = (j + 1) % n
            faces.append((a + j, a + k, b + k, b + j))
            mats.append(mat(i, j) if callable(mat) else mat)
    if not closed:
        faces.extend([tuple(reversed(range(n))), tuple(range(count * n, (count + 1) * n))])
        mats.extend([mats[0], mats[-1]])
    part(name, parent, [v for ring in rings for v in ring], faces, mats, **kwargs)


def basis(axis):
    w = Vector(axis).normalized()
    u = (Y if abs(w.x) > 0.95 else X).cross(w).normalized()
    return u, w.cross(u), w


def turned(name, parent, at, axis, profile, mat, *, n=20, closed=False, smooth=48):
    """Lathe a stepped profile of (axial distance, radius[, next band material])."""
    if _armored and name.startswith(
        (
            "yoke_bolt_",
            "elbow_lug_",
            "wrist_drive",
            "elbow_axle",
            "nozzle",
            "neck",
            "boom_pivot",
            "shoulder_socket",
        )
    ):
        n = min(n, 6 if name.startswith("yoke_bolt_") else 8)
    elif _armored and (
        name in ("hip", "mount_pin", "return_barrel", "return_sleeve", "crown_roller")
        or name.startswith(("cuff_tab_", "cuff_latch_", "bearing_", "thigh_pin_", "shin_pin_"))
    ):
        n = min(n, 8)
    elif _armored and name in ("knee", "ankle", "palm_collar", "waist"):
        n = min(n, 12)
    elif _armored and name in ("cuff", "shoulder_disc"):
        n = min(n, 14)
    elif _equipped and name in ("palm_collar", "cuff"):
        n = min(n, 18)
    elif _equipped and name != "shoulder_disc":
        radius = max(row[1] for row in profile)
        n = min(n, 8 if radius <= 10 else 10 if radius <= 29 else 12 if radius <= 42 else 16)
        smooth = max(smooth, 34)
    u, v, w = basis(axis)
    radial = [cos(tau * i / n) * u + sin(tau * i / n) * v for i in range(n)]
    rings = [[Vector(at) + row[0] * w + row[1] * d for d in radial] for row in profile]
    loft(
        name,
        parent,
        rings,
        lambda i, _: profile[i][2] if len(profile[i]) == 3 else mat,
        closed=closed,
        smooth=smooth,
        origin=at,
    )


def drum(name, parent, at, axis, radius, length, mat, edge=1.5, n=20):
    h = length / 2
    turned(
        name,
        parent,
        at,
        axis,
        [(-h, radius - edge), (-h + edge, radius), (h - edge, radius), (h, radius - edge)],
        mat,
        n=n,
        smooth=38,
    )


def beam(name, parent, a, b, radius, mat, edge=1.5, n=16):
    a, b = Vector(a), Vector(b)
    drum(name, parent, (a + b) / 2, b - a, radius, (b - a).length, mat, edge, n)


def panel(name, parent, center, coords, depth, mat, bevel=1.5, *, u=X, v=Z, **kw):
    """Extrude a custom silhouette on any plane, measured about its mid-depth."""
    w = u.cross(v).normalized()
    rings = [[Vector(center) + x * u + y * v + d * w for x, y in coords] for d in (-depth / 2, depth / 2)]
    loft(name, parent, rings, mat, bevel=bevel, **kw)


def box(name, parent, center, size, mat, bevel=1.5, *, u=X, v=Z, **kw):
    a, d, b = (s / 2 for s in size)
    panel(name, parent, center, [(-a, -b), (a, -b), (a, b), (-a, b)], d * 2, mat, bevel, u=u, v=v, **kw)


def capsule(radius, half, count=6):
    return [
        (radius * cos(tau * i / (2 * count)), offset + radius * sin(tau * i / (2 * count)))
        for offset, base in ((half, 0), (-half, count))
        for i in range(base, base + count + 1)
    ]
