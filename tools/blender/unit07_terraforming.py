"""Two-handed soil applicator with a transparent hopper, a turning feed ring and solid clods."""

import itertools
import random
from math import cos, radians, sin, sqrt, tau

import bpy
import numpy as np
from mathutils import Matrix, Vector
from unit07_mesh import (
    BLACK,
    CYAN,
    DARK,
    EDGE,
    GUN,
    ORANGE,
    SEAL,
    SILVER,
    WHITE,
    X,
    Y,
    Z,
    box,
    drum,
    panel,
    part,
    pbr,
    swatch,
    turned,
)
from unit07_outfit import (
    coating,
    grip_frame,
    handle,
    mount,
    ring,
    socket,
    transform,
)

PARENT = "Applicator"
SOIL = ("Loam", "Clay", "Ochre", "Earth")
# A coarse, closed clod is more legible than a flat sprite at all viewing angles.
PHI = (1 + sqrt(5)) / 2
CORNERS = [
    Vector(v).normalized()
    for a, b in itertools.product((-1, 1), repeat=2)
    for v in [(0, a, b * PHI), (a, b * PHI, 0), (b * PHI, 0, a)]
]
FACES = [
    tri
    for tri in itertools.combinations(range(12), 3)
    if all((CORNERS[i] - CORNERS[j]).length < 1.1 for i, j in itertools.combinations(tri, 2))
]


def stone(rng, radius):
    axis = Vector([rng.uniform(-1, 1) for _ in range(3)]).normalized()
    orient = Matrix.Rotation(rng.uniform(0, tau), 3, axis)
    return [(orient @ v) * radius * rng.uniform(0.75, 1.05) for v in CORNERS]


def granules():
    """Tile the compacted soil behind the window with the same four earthen pigments."""
    colors = np.array([bpy.data.materials[name].diffuse_color[:3] for name in SOIL])
    rng = np.random.default_rng(70)
    # A 160 mm UV tile spans twelve jittered cells per axis. Compare each texel
    # to its neighbours across the seam to keep the surface continuous.
    count = 12
    center = rng.uniform(0.13, 0.87, (count, count, 2))
    pigment = rng.integers(len(SOIL), size=(count, count))
    size = 128
    points = np.moveaxis(np.indices((size, size)), 0, -1) * count / size
    cell = points.astype(int)
    distances, indices = [], []
    for delta in itertools.product((-1, 0, 1), repeat=2):
        other = cell + delta
        i, j = np.moveaxis(other % count, -1, 0)
        distances.append(np.linalg.norm(points - other - center[i, j], axis=2))
        indices.append(pigment[i, j])
    first, second = np.partition(distances, 1, axis=0)[:2]
    selected = np.take_along_axis(np.array(indices), np.argmin(distances, axis=0)[None], axis=0)[0]
    value = 0.59 + 0.91 * np.clip((second - first) * 3.8, 0, 1) + rng.normal(0, 0.10, first.shape)
    pixels = np.ones((*first.shape, 4))
    pixels[:, :, :3] = colors[selected] * value.clip(0.1, 1.4)[:, :, None]
    bed = pbr("Granules", "98502b", 0, 0.8)
    tree = bed.node_tree
    tex = tree.nodes.new("ShaderNodeTexImage")
    tex.image = swatch("Granules", pixels, False)
    tex.location = (-640, 450)
    tree.links.new(tex.outputs[0], tree.nodes["Principled BSDF"].inputs["Base Color"])
    return bed.name


def load():
    # The granules stay inside a real transparent bin. Both longitudinal rails and
    # the corner posts are modeled, so the fill is visible through either window.
    for name, color in zip(SOIL, ("98502b", "b36135", "c6854d", "703c24")):
        pbr(name, color, 0, 0.8)
    # The hopper sits behind the forward bridge and below its grip.
    center = 131
    panel(
        "hopper_cradle",
        PARENT,
        (center, 0, 85),
        [(-140, -34), (140, -34), (118, 26), (-115, 26)],
        132,
        GUN,
        6,
        segments=1,
    )
    box("hopper_sill", PARENT, (center, 0, 107), (244, 143, 14), BLACK, 5, segments=1)
    rgba = np.empty((4, 4, 4))
    rgba[:, :, :] = (0.88, 0.89, 0.85, 0.075)
    window = coating("Hopper glass", (0.03, 0.07, 0.08), 0.08, rgba)
    box("hopper", PARENT, (center, 0, 155), (228, 129, 101), window, 10)
    box("hopper_cap", PARENT, (center, 0, 206), (238, 139, 14), SILVER, 5)
    box("hopper_lid", PARENT, (center, 0, 214), (207, 124, 10), GUN, 4, segments=1)
    for i, x in enumerate((center - 113, center + 113)):
        for j, y in enumerate((-63, 63)):
            box(f"hopper_post_{i}_{j}", PARENT, (x, y, 157), (12, 12, 98), SILVER, 3, segments=1)
    for i, x in enumerate((center - 90, center + 90)):
        box(f"hopper_latch_{i}", PARENT, (x, -70, 204), (27, 9, 20), DARK, 3, segments=1)
    for i in range(4):
        box(
            f"gauge_{i}",
            PARENT,
            (center + 93, -65, 138 + 15 * i),
            (13 + 8 * (i % 2), 3, 2.1),
            WHITE,
            0.45,
            segments=1,
        )
    for i, y in enumerate((-67, 67)):
        box(f"hopper_skirt_{i}", PARENT, (center, y, 122), (225, 11, 25), GUN, 2, segments=1)
    rng = random.Random(107)
    # A rippled fill volume with a top layer of individual angular grains.
    stock = socket("Supply")
    box("hopper_bed", stock.name, (center, 0, 161), (208, 116, 50), granules(), 7, segments=1)
    verts, faces, mats = [], [], []
    for i, j in itertools.product(range(9), range(5)):
        p = Vector((center - 94 + i * 23 + 1.5 * rng.random(), -46 + j * 23, 184 + 4 * rng.random()))
        offset = len(verts)
        verts.extend([p + v for v in stone(rng, rng.uniform(8.6, 9.4))])
        faces.extend([tuple(offset + k for k in f) for f in FACES])
        mats.extend([rng.choice(SOIL)] * len(FACES))
    part("hopper_fill", stock.name, verts, faces, mats, smooth=12)
    stock.parent = bpy.data.objects[PARENT]
    for f in range(1, 97):
        stock.location.z = -0.020 * min(max((f - 27) / 12, 0), 1)
        stock.keyframe_insert(data_path="location", frame=f)


def barrel():
    # X runs toward the rear handle. The outlet is a bore, open down to the dark feed plate.
    turned(
        "applicator_body",
        PARENT,
        (0, 0, 0),
        X,
        [
            (-67, 82),
            (-54, 97),
            (-14, 97, BLACK),
            (-8, 93),
            (282, 93),
            (296, 87, GUN),
            (326, 85),
            (350, 71),
            (360, 53),
            (360, 51),
            (271, 51),
            (266, 59, BLACK),
            (-67, 59),
        ],
        DARK,
        n=16,
        closed=True,
    )
    ring("shoulder_band", PARENT, (-32, 0, 0), X, 105, 14, 48, ORANGE, 16)
    ring("barrel_lock", PARENT, (-65, 0, 0), X, 105, 13, 16, BLACK, 16)
    turned(
        "outlet",
        PARENT,
        (0, 0, 0),
        X,
        [
            (-63, 95),
            (-72, 110),
            (-94, 114, BLACK),
            (-100, 112, GUN),
            (-115, 112),
            (-124, 116),
            (-188, 116),
            (-196, 112, SILVER),
            (-204, 102),
            (-205, 91, BLACK),
            (-196, 84),
            (-95, 84),
            (-63, 80),
        ],
        DARK,
        n=24,
        closed=True,
    )
    ring("outlet_bead", PARENT, (-177, 0, 0), X, 121, 11, 15, GUN, 20)
    ring("outlet_track", PARENT, (-139, 0, 0), X, 119, 9, 9, BLACK, 20)
    ring("outlet_lip", PARENT, (-199, 0, 0), X, 89, 9, 11, SILVER, 24)
    ring("inner_glow", PARENT, (-186, 0, 0), X, 84, 8, 11, CYAN, 24)
    ring("feed_seal", PARENT, (-90, 0, 0), X, 86, 19, 29, SEAL, 16)
    drum("feed_gate", PARENT, (266, 0, 0), X, 59, 8, BLACK, 2, n=20)
    # Arrow inlays on each cheek point along the reversible material feed.
    edge = [(-119, -32), (-90, -65), (84, -65), (119, -34), (119, 32), (87, 62), (-103, 62), (-119, 42)]
    for sign in (-1, 1):
        panel(f"applicator_rail_{sign}", PARENT, (164, 80 * sign, 0), edge, 34, GUN, 4, segments=1)
        panel(
            f"applicator_face_{sign}",
            PARENT,
            (164, 96 * sign, 0),
            [(a * 0.95, b * 0.88) for a, b in edge],
            10,
            DARK,
            3,
            segments=1,
        )
        arrow = [
            (-61, 0),
            (-32, 24),
            (-32, 10),
            (32, 10),
            (32, 24),
            (61, 0),
            (32, -24),
            (32, -10),
            (-32, -10),
            (-32, -24),
        ]
        panel(f"direction_{sign}", PARENT, (164, 102 * sign, 0), arrow, 3, WHITE, 0.6, segments=1)
        for i, x in enumerate((77, 245)):
            drum(f"rail_nut_{sign}_{i}", PARENT, (x, 102 * sign, 29), Y, 5, 6, SILVER, 1, 8)
    ring("tail_seal", PARENT, (307, 0, 0), X, 91, 13, 24, EDGE, 16)
    ring("tail_bead", PARENT, (343, 0, 0), X, 76, 15, 12, BLACK, 16)
    # Light porcelain guards at the nose and the two edges of the selector.
    for sign in (-1, 1):
        outside = Vector((0, sign * 0.46, 0.89)).normalized()
        profile = [(-22, -45), (-15, -54), (14, -54), (22, -43), (22, 49), (-17, 54), (-22, 43)]
        panel(
            f"nose_guard_{sign}",
            PARENT,
            -86 * X + outside * 116,
            profile,
            19,
            WHITE,
            4,
            u=X,
            v=X.cross(outside),
            segments=1,
        )
        edge = [(-21, 62), (6, 62), (29, 38), (29, -37), (5, -62), (-21, -62), (-3, -34), (-3, 34)]
        panel(f"selector_guard_{sign}", PARENT, (280, 88 * sign, 0), edge, 27, WHITE, 4, segments=1)
    # Replaceable wear strips around the outlet shoulder.
    for i in range(8):
        theta = tau * (i + 0.5) / 8
        u = cos(theta) * Y + sin(theta) * Z
        v = X.cross(u)
        box(f"outlet_key_{i}", PARENT, u * 114 - X * 116, (26, 9, 38), GUN, 2.4, u=X, v=v, segments=1)
    ring("outlet_white", PARENT, (-85, 0, 0), X, 118, 15, 16, EDGE, 24)
    for i in range(2):
        box(f"bracket_bolt_{i}", PARENT, (288 + 19 * i, -87, 0), (11, 6, 21), GUN, 1.4, segments=1)


def rotor():
    name = "Rotor"
    rotor = socket(name)
    # The 24-sided outlet has a minimum bore radius of 83.28 mm.
    ring("metering", name, (0, 0, 0), X, 82.9, 16.9, 26, DARK, 20)
    for i in range(8):
        theta = tau * i / 8
        u = cos(theta) * Y + sin(theta) * Z
        v = X.cross(u)
        box(f"feed_arc_{i}", name, u * 69 - X * 12, (5, 5, 25), CYAN, 1.1, u=X, v=v, segments=1)
    rotor.parent = bpy.data.objects[PARENT]
    rotor.location = (-0.155, 0, 0)
    for frame in range(1, 97):
        rotor.rotation_euler.x = tau * (frame - 1) / 38
        rotor.keyframe_insert(data_path="rotation_euler", frame=frame)


def separated(path, radius, paths, radii):
    # The clods translate without rotation. Relative motion is piecewise linear
    # after export. Check the closest point on every segment, not only its ends.
    offset = paths - path
    a = offset[:, :-1]
    d = np.diff(offset, axis=1)
    t = np.clip(-(a * d).sum(2) / ((d * d).sum(2) + 1e-14), 0, 1)
    clearance = (radius + radii + 0.18) ** 2
    return np.all(((a + t[:, :, None] * d) ** 2).sum(2) > clearance[:, None])


def slot(index):
    """The six larger clods run in an outer circle around four smaller grains."""
    lanes, ring = (6, 36) if index < 72 else (4, 11.4)
    lane, position = divmod(index if index < 72 else index - 72, lanes)
    angle = (position + 0.5 * lane) * tau / lanes
    return lane, np.array([-65, ring * cos(angle), ring * sin(angle)])


def flight_path(index, vertices, altitude, up, active):
    """Aim for a compact deposit, working from its far edge towards the operator.

    Design coordinates and gravity are in mm and seconds. Use conservative
    bounding spheres at the contact between two resting pieces of loam.
    """
    rng = np.random.default_rng(19700 + index)
    radius = np.linalg.norm(vertices, axis=1).max()
    lane, start = slot(index)
    ticks = np.arange(1, 97)[:, None] - 27 - lane
    queue = np.clip(-ticks, 0, lane) * np.array([27.5, 0, 0])
    gravity = 4905 * up
    base = 0.45 - np.min(vertices @ up)
    radii = np.array([obj[0] for obj in active])
    paths = np.array([obj[1] for obj in active])
    rests = np.array([obj[2] for obj in active])
    downrange = np.array([-up[2], 0, up[0]])
    for burst in range(10):
        count = 384
        # Favour a clear central pile with a scattered margin around its foot.
        spread = 46 + 18 * burst
        x = rng.normal(451 + 6 * (5 - lane) + 1.1 * start[2], spread, count)
        y = rng.normal(start[1] * 1.58, spread * 0.68, count)
        x = x.clip(315, 625)
        y = y.clip(-144, 144)
        z = np.full(count, base)
        if active:
            square = (
                (radii + radius + 0.32) ** 2 - (x[:, None] - rests[:, 0]) ** 2 - (y[:, None] - rests[:, 1]) ** 2
            )
            levels = np.where(square > 0, rests[:, 2] + np.sqrt(square.clip(0)), 0)
            z = np.maximum(z, levels.max(1))
        ranges = np.stack((x, y, z), axis=-1)
        targets = x[:, None] * downrange + (z[:, None] - altitude) * up
        targets[:, 1] = y
        seconds = rng.uniform(3.1, 5.8, count) / 24
        velocity = (targets - start) / seconds[:, None] + seconds[:, None] * gravity
        # Travel along the bore must be monotone. Discourage tall spires.
        valid = (velocity[:, 0] < -950) & (z < np.maximum(19, 86 - 0.57 * np.hypot(x - 451, y)))
        # A clod can stop only after the material underneath it is in place.
        if active:
            arrival = np.array([item[3] for item in active])
            supported = (z[:, None] - rests[:, 2]) > (radii + radius) * 0.54
            below = levels >= z[:, None] - 1e-4
            valid &= ~np.any(below & ((arrival >= lane + np.ceil(seconds[:, None] * 24)) | ~supported), axis=1)
        cost = ((x - 451 - 6 * (5 - lane) - 0.5 * start[2]) ** 2 + (y - 1.4 * start[1]) ** 2) * 0.001 + abs(
            z - 2.6 * lane - 12
        ) * 0.13
        for k in np.flatnonzero(valid)[np.argsort(cost[valid])]:
            t = np.clip(ticks / 24, 0, seconds[k])
            path = start + queue + t * velocity[k] - t * t * gravity
            # The radial norm is convex between keys. Include the point where
            # the clod leaves the last constriction, even between two frames.
            jet = path[path[:, 0] >= -223, 1:]
            end = [np.interp(223, -path[:, 0], p) for p in path[:, 1:].T]
            if np.linalg.norm(np.vstack((jet, end)), axis=1).max() + radius > 64:
                continue
            # F25 and earlier only contain the queue at rest. Every flight
            # has ended before F46. Include both stationary endpoints.
            if active and not separated(path[24:46], radius, paths[:, 24:46], radii):
                continue
            active.append((radius, path, ranges[k], lane + int(np.ceil(seconds[k] * 24))))
            return path
    raise ValueError(f"No unobstructed trajectory for clod {index}")


def stream(frame):
    """The animation shows transport and deposition. The game owns terrain changes."""
    rng = random.Random(1707)
    altitude = frame.translation.z * 1000
    up = np.array(frame.to_3x3().transposed() @ Z)
    active = []
    grains = []
    for i in range(120):
        size = rng.uniform(11, 15.75) if i < 72 else rng.uniform(4.2, 7.2)
        # Sieve coarse feed at the lower ports where the clearance above
        # previously settled grains is smallest.
        if i < 72 and slot(i)[1][2] < -22:
            size *= 0.85
        grains.append((stone(rng, size), rng.choice(SOIL)))

    def priority(i):
        # Give the lower ports dibs on unobstructed paths near the ground.
        lane, start = slot(i)
        return i >= 72, lane, round(start[2], 4), i

    for i in sorted(range(len(grains)), key=priority):
        name = f"clod_{i:02}"
        verts, pigment = grains[i]
        path = flight_path(i, np.array(verts), altitude, up, active)
        part(name, "Deposit", verts, FACES, pigment, smooth=15, origin=(0, 0, 0))
        obj = bpy.data.objects[name]
        obj["effect"] = "soil"
        for f, point in enumerate(path, 1):
            obj.location = point / 1000
            obj.keyframe_insert(data_path="location", frame=f)
        # Keep the source and the linear glTF sampler on the same collision-free paths.
        action = obj.animation_data.action
        for curve in action.layers[0].strips[0].channelbags[0].fcurves:
            for key in curve.keyframe_points:
                key.interpolation = "LINEAR"


def brackets(frame, right, left):
    # The carrying grip straddles the lid. Both hinges meet the metal cover.
    a, b = handle("applicator_front", PARENT, right, frame)
    for i, point in enumerate((a, b)):
        hand = 1 if i else -1
        target = point + 11 * hand * (b - a).normalized()
        height = target.z - 210
        outline = [(-24, -height), (20, -height), (20, 7), (9, 18), (-9, 18), (-20, 7), (-20, -height + 12)]
        panel(f"handle_lug_{i}", PARENT, target, outline, 39, DARK, 4, segments=1)
        drum(f"handle_pin_{i}", PARENT, target, Y, 12.5, 45, GUN, 1.8, n=10)
        drum(f"handle_lock_{i}", PARENT, target - 23 * Y, Y, 6, 5, SILVER, 1, n=8)
    # A continuous D-shaped return supports the lower grip behind the feed motor.
    a, b = handle("applicator_rear", PARENT, left, frame)
    outline = [
        (322, -64),
        (322, 68),
        (382, 72),
        (a.x + 5, a.z + 21),
        (a.x + 18, a.z + 7),
        (a.x + 17, a.z - 8),
        (a.x - 8, a.z - 16),
        (409, a.z - 11),
        (391, -73),
        (418, b.z + 37),
        (b.x - 30, b.z + 14),
        (b.x - 8, b.z + 15),
        (b.x + 19, b.z + 5),
        (b.x + 23, b.z - 13),
        (b.x + 4, b.z - 29),
        (b.x - 22, b.z - 30),
        (398, b.z - 4),
        (346, -115),
    ]
    panel("return_handle", PARENT, (0, 0, 0), outline, 49, DARK, 5, segments=1)
    for sign in (-1, 1):
        panel(
            f"return_relief_{sign}",
            PARENT,
            (0, 25 * sign, 0),
            [(364, 50), (379, 50), (453, -7), (420, -3), (391, 8), (364, 14)],
            6,
            GUN,
            1.8,
            segments=1,
        )
        drum(f"return_screw_{sign}", PARENT, (379, 28 * sign, 26), Y, 7, 5, SILVER, 1, 8)
    for i, point in enumerate((a, b)):
        drum(f"return_pin_{i}", PARENT, (point.x, 0, point.z), Y, 14, 54, GUN, 2, n=10)
        drum(f"return_cap_{i}", PARENT, (point.x, -28, point.z), Y, 7, 5, SILVER, 1, n=8)


def terraforming():
    node = socket(PARENT)
    right, left = grip_frame("R"), grip_frame("L")
    heading = left.translation - right.translation
    heading.z = 0
    slope = radians(25)
    axis = heading.normalized() * cos(slope) + Z * sin(slope)
    back = Z.cross(axis).normalized()
    top = axis.cross(back)
    origin = right.translation * 1000 - 111 * axis - 271 * top
    frame = transform(origin, Matrix((axis, back, top)).transposed())
    barrel()
    load()
    brackets(frame, right, left)
    rotor()
    discharge = socket("Discharge")
    discharge.parent = bpy.data.objects["Pelvis"]
    discharge.location = bpy.data.objects["Chest"].location.copy()
    deposit = socket("Deposit")
    mount(deposit, "Discharge", frame)
    stream(frame)
    dust(frame)
    mount(node, "Palm.L", frame)


def dust(frame):
    """Translucent shells for suspended fines. They have no collision volume.

    The first clouds follow the shot. The lower clouds lift and drift
    outward from the impact zone. Each uses a soft, seeded opacity map.
    """
    from unit07_assembly import key_value, opacity
    from unit07_mesh import loft
    from unit07_outfit import project

    rng = np.random.default_rng(707)
    v, u = np.mgrid[-1:1:128j, -1:1:128j]
    grain = rng.normal(size=u.shape)
    soft = sum(np.roll(grain, (i, j), axis=(0, 1)) for i in range(-4, 5) for j in range(-4, 5)) / 9
    field = np.maximum(0, 1 - (u * u + v * v) * 1.48) ** 1.85
    tex = np.empty((*field.shape, 4))
    tex[:, :, :3] = (0.57, 0.295, 0.15)
    tex[:, :, 3] = np.clip(field * (0.63 + 0.21 * soft + 0.13 * grain), 0, 0.87)
    up = frame.to_3x3().transposed() @ Z
    distance = Vector((-up.z, 0, up.x))
    h = frame.translation.z * 1000
    for i in range(12):
        lead = i // 2
        floor = i % 2 == 1
        radius = 118 if floor else 80
        height = 62 if floor else 77
        side = (lead - 2.5) * 29
        phase = 29 + 2 * lead + (2 if floor else 0)
        name = f"dust_{i:02}"
        finish = coating(f"Fines {i:02}", (0.21, 0.105, 0.05), 0.09, tex)
        depth = Y * 0.87 + distance * 0.493
        lateral = distance * 0.87 - Y * 0.493
        rings = []
        for d, r in [(-0.72, 0.47), (0, 1), (0.72, 0.47)]:
            row = []
            for j in range(8):
                t = tau * j / 8
                row.append(
                    lateral * (radius * r * cos(t)) + depth * (d * radius * 0.55) + up * (height * r * sin(t))
                )
            rings.append(row)
        loft(name, "Deposit", rings, finish, smooth=75, origin=(0, 0, 0))
        obj = bpy.data.objects[name]
        obj["effect"] = "dust"
        project(
            obj,
            lambda p, u=lateral, v=up, a=radius, b=height: (0.5 + 0.5 * p.dot(u) / a, 0.5 + 0.5 * p.dot(v) / b),
        )
        alpha = opacity(bpy.data.materials[finish])
        key_value(
            alpha,
            [
                (1, 0),
                (phase, 0),
                (phase + 4, 0.56 if floor else 0.47),
                (phase + 8, 0.36),
                (phase + 19, 0),
                (96, 0),
            ],
        )

        def deposit(x, y, z, axis=distance, level=h, elevation=up):
            return axis * x + Y * y + elevation * (z - level)

        start = deposit(417 + side * 0.36, side * 0.54, 72) if floor else -X * 237 + Y * (side * 0.32)
        mid = deposit(470 + side * 0.47, side * 1.1, 83) if floor else deposit(358, side * 0.62, 129)
        end = deposit(535 + side, side * 2.35, 121) if floor else deposit(466, side * 1.8, 94)
        for f, p in [(1, start), (phase, start), (phase + 5, mid), (phase + 19, end), (96, end)]:
            obj.location = p / 1000
            obj.keyframe_insert(data_path="location", frame=f)
