"""Hard surface pattern for unit-07. Silhouettes, clearances and profiles in mm."""

from math import copysign, cos, pi, radians, sin, tau

from mathutils import Matrix, Vector
from unit07_mesh import (
    AMBER,
    BLACK,
    CHROME,
    CYAN,
    DARK,
    EDGE,
    GLASS,
    GUN,
    INK,
    ION,
    ORANGE,
    SEAL,
    SILVER,
    WHITE,
    X,
    Y,
    Z,
    beam,
    box,
    capsule,
    drum,
    loft,
    panel,
    part,
    turned,
)


def capsule_eyes():
    # Each iris has a centered origin for independent local-Z blinking.
    for sign, side in ((1, "L"), (-1, "R")):
        eye = Vector((sign * 45, -187.6, 748))
        rings = []
        for radius, offset in ((13.6, 10), (13.6, 0.4), (12.5, -0.5), (11.4, -1.0), (10.4, -1.45), (8, -1.9)):
            rings.append(
                [
                    eye + Vector((x, offset + sign * 0.167 * x + z * z * 0.0038, z))
                    for x, z in capsule(radius, 17, 12)
                ]
            )
        loft(
            f"eye.{side}", "Head", rings, lambda i, _: (BLACK, SEAL, SEAL, CYAN, CYAN)[i], smooth=54, origin=eye
        )


# The brow strips on the combat helmet follow these same cross sections.
CROWN_RINGS = (
    (-128, 132, 80, 19),
    (-138, 132, 80, 19),
    (-140, 134, 82, 19),
    (-140, 137, 85, 19),
    (-138, 141, 89, 19),
    (-130, 148, 96, 18),
    (-114, 156, 104, 13),
    (-91, 163, 111, 8),
    (-64, 166, 115, 3),
    (-35, 167, 116, 0),
)


def head(lenses=None, *, armored=False):
    # Front loops follow the visor rim, rear meridians turn over the crown.
    # This keeps the stripe broad all the way down to the rear service seam.
    top = sorted([i * tau / 48 for i in range(25) if i not in (9, 10, 11)] + [1.116, 1.235, 1.363])
    angles = top + [tau - a for a in top[-2:0:-1]]

    def oval(y, width, height, bow=0, z=740, power=0.83):
        # The combat helmet carries a shallower panoramic lens. Fade the
        # change out before the rear meridians and retain the original seal.
        if armored:
            factor = min(1.0, max(0.0, (-y - 90) / 36))
            width *= 1 + 0.046 * factor
            height *= 1 - 0.043 * factor
        ring = []
        for t in angles:
            c, s = cos(t), sin(t)
            px = copysign(abs(c) ** power, c) * (1 - 0.086 * s)
            pz = copysign(abs(s) ** (0.93 if s > 0 else 0.76), s)
            ring.append(Vector((width * px, y - bow * s * s, z + height * pz)))
        return ring

    shell = CROWN_RINGS
    n = len(angles)
    vertices = [p for y, w, h, bow in shell for p in oval(y, w, h, bow, z=748)]
    faces, paint = [tuple(reversed(range(n)))], [EDGE]
    stripe = [j for j, a in enumerate(angles) if 1.116 <= a < 1.363]
    for i in range(len(shell) - 1):
        for j in range(n):
            a, b = i * n + j, i * n + (j + 1) % n
            faces.append((a, b, b + n, a + n))
            paint.append(EDGE if not i else ORANGE if j in stripe else WHITE)
    start = n * (len(shell) - 1)
    prev = list(range(start, start + len(top)))
    for deg in (11, 22, 33, 44, 55, 66, 77, 89, 94, 94.5, 95, 95.5, 101, 112, 123, 134, 145, 156, 167, 180):
        t = radians(deg)
        row = [start]
        for j, a in enumerate(top[1:-1], 1):
            if deg == 180:
                row.append(start + n - j)
                continue
            row.append(len(vertices))
            c, s = cos(a), sin(a)
            inset = 1.2 if deg in (94.5, 95) else 0
            x = copysign(abs(c) ** 0.83, c) * (1 - 0.086 * s * cos(t))
            y = -35 + (142 - inset) * s**0.94 * sin(t)
            z = 748 + 116 * s ** (0.93 if deg < 90 else 0.76) * cos(t)
            vertices.append(Vector(((167 - inset) * x, y, z)))
        row.append(start + len(top) - 1)
        for j in range(len(top) - 1):
            faces.append(tuple(dict.fromkeys((prev[j], prev[j + 1], row[j + 1], row[j]))))
            paint.append(
                INK
                if deg == 95
                else EDGE
                if deg in (94.5, 95.5)
                else ORANGE
                if deg <= 94 and j in stripe
                else WHITE
            )
        prev = row
    part("head_shell", "Head", vertices, faces, paint, smooth=54)
    loft(
        "visor_rim",
        "Head",
        [
            oval(y, w, h, b, 748)
            for y, w, h, b in [
                (-128, 131.5, 80, 19),
                (-137, 131.5, 80, 19),
                (-139, 129, 78, 19),
                (-137, 127, 76, 19),
                (-126, 127, 76, 19),
            ]
        ],
        BLACK,
        closed=True,
    )
    visor = [
        (-126, 128, 77, 19),
        (-136, 128, 77, 19),
        (-144, 126, 76, 17),
        (-154, 119, 72, 15),
        (-165, 104, 64, 11),
        (-175, 85, 52, 7),
        (-182, 63, 39, 3.8),
        (-186, 39, 24, 1.5),
        (-188, 13, 8, 0.2),
        (-188.25, 4, 2.5, 0),
    ]
    loft("visor", "Head", [oval(*row, z=748) for row in visor], GLASS, smooth=58)

    if lenses:
        lenses()
    else:
        capsule_eyes()

    # The combat helmet carries a deeper rigid lower rim. Keep the
    # front plane and let the rim close over the rear yoke.
    panel(
        "head_sill",
        "Head",
        (0, -26 if armored else -48, 0),
        sym([(68, 626), (106, 632), (140, 652), (158, 690), (140, 711), (89, 675)]),
        81 if armored else 37,
        DARK,
        7.5,
    )
    turned(
        "neck",
        "Head",
        (0, -32, 618),
        Z,
        [
            (-21, 54),
            (-19, 62),
            (-6, 66, GUN),
            (1, 66),
            (3, 60),
            (9, 60),
            (10, 64),
            (18, 68),
            (25, 65),
            (25, 48, BLACK),
            (21, 44, BLACK),
            (-17, 44),
            (-21, 48),
        ],
        DARK,
        n=16,
        closed=True,
    )
    # A raked leaf with a rolled edge, graphite backing and raised central vein.
    turned(
        "antenna_socket",
        "Head",
        (45, -45, 864),
        Z,
        [(-12, 15), (-5, 16), (4, 14), (9, 12, BLACK), (10, 8)],
        DARK,
        n=16,
    )
    beam("antenna_stem", "Antenna", (45, -45, 864), (44, -45, 888), 6.8, GUN)
    turned(
        "antenna_knuckle",
        "Antenna",
        (44, -45, 884),
        Z,
        [(-11, 5), (-8, 10), (-2, 12), (4, 11.5), (9, 8), (11, 4)],
        GUN,
        n=16,
    )
    beam("antenna_link", "Antenna", (45, -45, 883), (38, -54, 910), 6, DARK)
    drum("leaf_ferrule", "Antenna", (39, -53, 907), (1, 0.6, -1), 9, 14, DARK, n=12)
    start, end = Vector((39, -54, 907)), Vector((-46, -113, 974))
    if armored:
        # Keep the more swept leaf clear of the raised cap during recoil.
        end = Vector((-59, -66, 975))
    side = (end - start).cross(Vector((0.60, -0.76, 0.33))).normalized()
    normal = side.cross(end - start).normalized()
    profile = [
        (-1, 0),
        (-0.9, 0.52),
        (-0.54, 0.88),
        (-0.10, 1.04),
        (0, 0.93),
        (0.10, 1.04),
        (0.54, 0.88),
        (0.9, 0.52),
        (1, 0),
        (0.92, -0.38),
        (0.55, -0.76),
        (0, -0.88),
        (-0.55, -0.76),
        (-0.92, -0.38),
    ]
    leaf = []
    for t, w in [
        (0, 5),
        (0.08, 13),
        (0.24, 20),
        (0.45, 23),
        (0.63, 21),
        (0.79, 17),
        (0.93, 10),
        (0.99, 5),
        (1, 1.5),
    ]:
        center = start.lerp(end, t) + normal * (5.5 * sin(pi * t))
        leaf.append([center + w * (x * side + y * normal * 0.65) for x, y in profile])
    loft(
        "leaf",
        "Antenna",
        leaf,
        lambda i, j: DARK if j in (7, 8, 9) else (AMBER if j in (3, 4) else ORANGE),
        smooth=48,
    )


def shield(name, parent, center, profile, sections, mat, *, bevel=0, u=X, v=Z, segments=2):
    """Faceted shell in successive sections (depth, width, height, vertical shift)."""
    rings = []
    w = v.cross(u).normalized()
    for d, sx, sz, dz in sections:
        rings.append([Vector(center) + x * sx * u + (z * sz + dz) * v + d * w for x, z in profile])
    loft(name, parent, rings, mat, bevel=bevel, smooth=26, segments=segments)


def sym(half):
    return half + [(-x, z) for x, z in reversed(half)]


def marking():
    # A two-piece geometric inlay. No system font, texture atlas or alpha sorting.
    outer = [(-8, -17), (8, -17), (13, -12), (13, 12), (8, 17), (-8, 17), (-13, 12), (-13, -12)]
    inner = [(-3, -11), (3, -11), (5, -9), (5, 9), (3, 11), (-3, 11), (-5, 9), (-5, -9)]
    rings = [
        [Vector((x - 5, y, z + 565)) for x, z in contour]
        for contour, y in [(outer, -149), (outer, -151), (inner, -151), (inner, -149)]
    ]
    loft("serial_0", "Chest", rings, INK, closed=True, bevel=0.38, segments=1)
    panel(
        "serial_7",
        "Chest",
        (25, -150, 565),
        [(-13, 17), (14, 17), (14, 11), (-2, -17), (-11, -17), (5, 10), (-13, 10)],
        2,
        INK,
        0.35,
        segments=1,
    )


def torso(armored=False):
    chest = sym([(68, 61), (89, 52), (100, 23), (98, -12), (66, -57), (44, -57), (33, -17), (29, -13)])
    # The prow rolls back above and below the flat serial-number land.
    prow = sym([(53, 39), (73, 35), (82, 20), (81, -12), (57, -40), (43, -40), (33, -19), (29, -15)])
    rings = [[Vector((x, -150 + max(0, -z - 12) * 0.28, z + 548)) for x, z in prow]]
    for y, sx, sz, dz in [
        (-128, 0.97, 0.97, 0),
        (-78, 1, 1, 1),
        (-18, 0.98, 1.1, 2),
        (36, 0.89, 1.02, 0),
        (53, 0.77, 0.88, 0),
    ]:
        rings.append([Vector((x * sx, y, z * sz + 548 + dz)) for x, z in chest])
    loft("breastplate", "Chest", rings, WHITE, bevel=3.4, smooth=29)
    shield(
        "thorax",
        "Chest",
        (0, 0, 541),
        sym([(65, 60), (94, 22), (97, -15), (65, -62), (52, -69)]),
        [(-122, 0.91, 0.95, 0), (-92, 1, 1, 0), (43, 1, 1.03, 0), (72, 0.75, 0.87, 0)],
        DARK,
        bevel=5,
        segments=1,
    )
    marking()
    # Inset trapezoid, tapered bezel and two recessed air passages.
    contour = sym([(27, 24), (33, 19), (41, -15), (34, -24)])
    vent = Vector((0, -141, 505))
    panel(
        "intake_well",
        "Chest",
        vent + 15 * Y,
        contour,
        28,
        BLACK,
        3,
        v=Vector((0, -0.25, 1)).normalized(),
    )
    rings = [
        [vent + Vector((x * sx, d - z * 0.25, z * sz)) for x, z in contour]
        for d, sx, sz in [
            (8, 1, 1),
            (-4, 1, 1),
            (-7, 0.94, 0.92),
            (-7, 0.82, 0.74),
            (-4, 0.76, 0.68),
            (6, 0.76, 0.68),
        ]
    ]
    loft("intake_bezel", "Chest", rings, lambda i, _: AMBER if i == 4 else ORANGE, closed=True)
    box(
        "intake_fin",
        "Chest",
        vent,
        (58, 9, 9),
        ORANGE,
        1.8,
        v=Matrix.Rotation(radians(14), 3, "X") @ Z,
    )
    turned(
        "shoulder_socket",
        "Mount.L",
        (97, 0, 574),
        X,
        [
            (-18, 34),
            (-2, 41),
            (4, 42, BLACK),
            (8, 42),
            (10, 40),
            (26, 40),
            (32, 35, GUN),
            (33, 28),
            (38, 27),
            (40, 23),
            (40, 18, BLACK),
            (37, 15, BLACK),
            (33, 15),
        ],
        DARK,
        n=16,
    )
    for i, x in enumerate((-58, 58)):
        drum(f"chest_pin_{i}", "Chest", (x, -149.7, 579), Y, 2.2, 1.7, EDGE, 0.4, 8)

    turned(
        "waist",
        "Pelvis",
        (0, 0, 463),
        Z,
        [(-30, 49), (-23, 58), (0, 58, BLACK), (7, 57), (12, 62), (27, 62)],
        DARK,
    )
    # Relieve the waist casting for the extra hip yaw of the wide guard.
    axle_clearance = 36 if armored else 46
    shield(
        "pelvis_case",
        "Pelvis",
        (0, 0, 423),
        sym([(32, 39), (axle_clearance, 22), (33, -42), (26, -48)]),
        [(-75, 0.7, 0.87, -4), (-57, 0.98, 1, 0), (44, 1, 1, 0), (61, 0.82, 0.82, 0)],
        DARK,
        bevel=4.5,
        segments=1,
    )
    shield(
        "pelvis_inset",
        "Pelvis",
        (0, -74, 423),
        sym([(27, 25), (32, 19), (25, -34), (19, -40)]),
        [(-5, 0.88, 0.88, -2), (-2, 1, 1, 0), (7, 1.02, 1, 0)],
        GUN,
        bevel=1.2,
    )
    shield(
        "pelvis_rear",
        "Pelvis",
        (0, 62, 423),
        sym([(36, 42), (45, 27), (32, -40), (24, -45)]),
        [(-13, 0.96, 0.96, 0), (1, 1, 1, 0), (12, 0.78, 0.86, 0)],
        WHITE,
        bevel=3,
    )
    drum("hip_axle", "Pelvis", (0, 0, 423), X, 32, 168, DARK, 4, n=16)


def yoke():
    box("rear_yoke", "Chest", (0, 73, 547), (154, 68, 124), DARK, 13, segments=3)
    box("yoke_seal", "Chest", (0, 108, 548), (122, 12, 115), BLACK, 5)
    panel("yoke_plate", "Chest", (0, 114, 548), sym([(43, 53), (55, 41), (55, -41), (43, -53)]), 10, GUN, 3.5)
    for i, z in enumerate((537, 559)):
        panel(f"rear_slot_{i}", "Chest", (0, 119, z), capsule(5.5, 21, 5), 3, BLACK, 0.9, u=Z, v=X, segments=1)
    for i, x in enumerate((-40, 40)):
        for j, z in enumerate((512, 584)):
            turned(
                f"yoke_bolt_{i}{j}",
                "Chest",
                (x, 118, z),
                Y,
                [
                    (-2, 9),
                    (2, 9, BLACK),
                    (3, 7, SILVER),
                    (5, 6, SILVER),
                    (6, 4.8, SILVER),
                    (6, 2.7, DARK),
                    (5, 2.3),
                ],
                BLACK,
                n=12,
            )
    # Terminate on the socket walls, leaving both through-bores open.
    v = Vector((0.243, 0, 0.970)).normalized()
    support = [
        (-10, 19),
        (-17, 38),
        (60, 137),
        (10, 296),
        (47, 301),
        (101, 140),
        (17, 19),
    ]
    panel("yoke_strut", "Mount.L", (89, 58, 584), support, 41, DARK, 4.5, u=Y, v=v)
    turned(
        "mount_pin",
        "Mount.L",
        (79, 58, 584),
        X,
        [
            (-23, 23),
            (-20, 27),
            (34, 27),
            (37, 24),
            (37, 14, SILVER),
            (39, 12, GUN),
            (39, 9, BLACK),
            (-21, 9),
            (-23, 11),
        ],
        DARK,
        n=16,
        closed=True,
    )
    turned(
        "boom_pivot",
        "Mount.L",
        (210, 72, 907),
        X,
        [
            (-67, 45),
            (-62, 52),
            (-57, 52, BLACK),
            (-54, 46),
            (-52, 30),
            (-43, 26, GUN),
            (-41, 22, SILVER),
            (-41, 17, BLACK),
            (-44, 14, BLACK),
            (-64, 14, GUN),
            (-67, 17),
        ],
        DARK,
        n=24,
        closed=True,
    )


def arm():
    parent = "Boom.L"
    pivot = Vector((210, 72, 907))
    elbow = Vector((222, -9, 551))
    v = (pivot - elbow).normalized()
    u = Y.cross(v).normalized()
    w = v.cross(u)

    def at(x, y, z):
        return pivot + x * u + y * w + z * v

    # Open twin-ram casting. The central web separates the two piston wells.
    arch = [
        (-40, 42),
        (41, 42),
        (51, 26),
        (55, -130),
        (53, -136),
        (23, -136),
        (14, -123),
        (-24, -123),
        (-35, -136),
        (-48, -136),
        (-49, -38),
    ]
    panel("boom", parent, at(0, -5, 0), arch, 91, ORANGE, 3.8, u=u, v=v, smooth=30)
    # Taper the castings down to two bored elbow lugs. The front and rear
    # edges retreat gradually, keeping both rods visible in profile.
    for side, sign, edge, inside in [("outer", 1, 55, 22), ("inner", -1, 49, 34)]:
        rows = []
        for z, outer, front, rear in [
            (-125, edge - 1, -49, 39),
            (-133, edge, -50, 40),
            (-160, edge, -47, 41),
            (-273, edge + 1, -44, 43),
            (-302, edge + 2, -44, 43),
            (-327, edge, -39, 38),
            (-338, edge - 3, -28, 27),
        ]:
            outline = [
                (inside + 3, front),
                (outer - 5, front),
                (outer, front + 5),
                (outer, rear - 5),
                (outer - 5, rear),
                (inside + 3, rear),
                (inside, rear - 3),
                (inside, front + 3),
            ]
            rows.append([at(sign * x, y, z) for x, y in outline])
        loft(f"boom_{side}_rail", parent, rows, ORANGE, smooth=35)
        a, b = inside, edge
        turned(
            f"elbow_lug_{side}",
            parent,
            elbow,
            sign * X,
            [(a, 42), (a + 3, 46), (b - 3, 46), (b, 43), (b, 38, AMBER), (b - 2, 36, GUN), (a, 36)],
            ORANGE,
            n=20,
            closed=True,
        )
    panel(
        "hydraulic_well",
        parent,
        at(0, 2, 0),
        [(-33, -120), (22, -120), (21, -354), (-33, -354)],
        8,
        BLACK,
        2,
        u=u,
        v=v,
    )
    # Orange end casting wraps the high, transverse silver bearing.
    turned(
        "boom_housing",
        parent,
        pivot,
        X,
        [
            (-48, 65),
            (-45, 76),
            (-38, 82),
            (-31, 82),
            (-28, 79),
            (-28, 53),
            (28, 53),
            (28, 79),
            (31, 82),
            (37, 82),
            (46, 75),
            (50, 67),
        ],
        ORANGE,
        n=32,
    )
    turned(
        "crown_roller",
        parent,
        pivot + Vector((0, -1, 68)),
        X,
        [(-24, 18), (-23, 24), (-22, 25, BLACK), (-20, 25, GUN), (20, 25, BLACK), (22, 25), (23, 24), (24, 18)],
        DARK,
        n=24,
    )
    box("crown_bridge", parent, pivot + Vector((0, -49, 9)), (62, 50, 82), ORANGE, 5.5, smooth=25)
    box("crown_rear", parent, pivot + Vector((0, 49, 9)), (62, 50, 82), ORANGE, 5.5, smooth=25)
    turned(
        "shoulder_disc",
        parent,
        pivot,
        X,
        [
            (47, 56, DARK),
            (51, 62, DARK),
            (54, 62),
            (70, 61),
            (75, 57, CHROME),
            (77, 53),
            (77, 43, GUN),
            (74, 41, BLACK),
            (74, 37, CHROME),
            (77, 35),
            (78, 33),
        ],
        SILVER,
        n=32,
    )
    # Piston rod, guide bushing and clevis are discrete, concentric hard parts.
    rod = at(-7, -45, 0)
    turned(
        "piston_sleeve",
        parent,
        rod,
        v,
        [(-167, 19, GUN), (-165, 22), (-154, 22, DARK), (-151, 23), (-135, 23), (-131, 20, BLACK), (-124, 19)],
        GUN,
    )
    drum("piston_rod", parent, at(-7, -45, -237), v, 17.8, 152, CHROME, 1, n=24)
    turned(
        "piston_barrel",
        parent,
        rod,
        v,
        [
            (-338, 24),
            (-331, 27),
            (-317, 27, BLACK),
            (-314, 25, SILVER),
            (-311, 23, SILVER),
            (-297, 23, GUN),
            (-294, 20, BLACK),
            (-292, 19),
        ],
        GUN,
    )
    # Keep the fixed crossbar above the wrist drive's swept volume.
    box("piston_clevis", parent, at(-7, -42, -335), (53, 56, 36), DARK, 8, u=u, v=v)
    panel(
        "clevis_guard",
        parent,
        at(-6, -51, -328),
        [
            (-39, 38),
            (-29, 38),
            (-28, -15),
            (-22, -24),
            (20, -24),
            (28, -16),
            (29, 38),
            (39, 38),
            (38, -20),
            (26, -35),
            (-25, -35),
            (-38, -22),
        ],
        19,
        ORANGE,
        3.2,
        u=u,
        v=v,
        segments=1,
    )
    counter = at(-7, 27, 0)
    turned(
        "return_sleeve",
        parent,
        counter,
        v,
        [(-169, 19, GUN), (-165, 22), (-154, 22, DARK), (-151, 23), (-135, 23), (-131, 20, BLACK), (-124, 19)],
        GUN,
        n=16,
    )
    drum("return_rod", parent, at(-7, 27, -244), v, 17.8, 166, CHROME, 1, n=16)
    turned(
        "return_barrel",
        parent,
        counter,
        v,
        [
            (-372, 23),
            (-366, 26),
            (-327, 26, BLACK),
            (-324, 25, SILVER),
            (-321, 23, SILVER),
            (-306, 23, GUN),
            (-303, 20, BLACK),
            (-301, 19),
        ],
        GUN,
        n=16,
    )
    panel(
        "elbow_guard",
        parent,
        at(56, 0, -312),
        [(-31, -10), (-26, 22), (13, 22), (27, -10)],
        12,
        ORANGE,
        3,
        u=w,
        v=v,
    )
    panel(
        "boom_inspection", parent, at(55.2, -8, -155), capsule(4.4, 2.4), 3.2, AMBER, 0.8, u=w, v=v, segments=1
    )
    for i, x in enumerate((-26, 26)):
        for j, z in enumerate((-24, 42)):
            drum(f"boom_fastener_{i}{j}", parent, pivot + Vector((x, -74, z)), Y, 2.4, 1.3, AMBER, 0.4, 10)
    turned(
        "elbow_axle",
        parent,
        elbow,
        X,
        [
            (-57, 34),
            (-54, 40),
            (-50, 42, BLACK),
            (-47, 37),
            (53, 37),
            (56, 46, GUN),
            (59, 46),
            (64, 42),
            (65, 36, BLACK),
            (63, 33, GUN),
            (67, 31),
            (69, 27),
            (69, 22, BLACK),
            (66, 20, GUN),
            (66, 18),
        ],
        DARK,
        n=24,
    )

    palm = Vector((222, -45, 431))
    axis = (elbow - palm).normalized()
    turned(
        "wrist_drive",
        "Elbow.L",
        palm,
        axis,
        [(-6, 41), (4, 45, GUN), (66, 49), (80, 46), (89, 30), (100, 25), (116, 22)],
        DARK,
        n=16,
    )
    turned(
        "cuff",
        "Elbow.L",
        palm,
        axis,
        [
            (-3, 49, AMBER),
            (-1, 56),
            (7, 62),
            (13, 63),
            (60, 63, AMBER),
            (61, 62.5),
            (64, 63),
            (74, 57),
            (77, 51),
        ],
        ORANGE,
        n=24,
        smooth=26,
    )
    for i, angle in enumerate((-25, 25)):
        n = Matrix.Rotation(radians(angle), 3, axis) @ X
        tangent = axis.cross(n)
        pos = palm + 38 * axis + 62 * n
        panel(f"cuff_latch_{i}", "Elbow.L", pos, capsule(5, 9, 4), 4, AMBER, 1, u=tangent, v=axis, segments=1)
        panel(
            f"cuff_tab_{i}",
            "Elbow.L",
            pos + 1.8 * n,
            capsule(3, 8, 4),
            2.5,
            SILVER,
            0.7,
            u=tangent,
            v=axis,
            segments=1,
        )

    # Offset fork. Its forward bearing carries the finger in front of the cuff
    # throughout the fold, without moving the hinge axis or scaling any parts.
    at_palm = Vector((222, -63, 394))
    turned("palm", "Palm.L", at_palm, Z, [(-14, 22), (-11, 23.5), (11, 23.5), (15, 22)], DARK, n=16, smooth=32)
    turned(
        "palm_collar",
        "Palm.L",
        at_palm,
        Z,
        [(13, 26), (16, 33), (19, 38, GUN), (22, 41, GUN), (41, 41), (44, 37)],
        DARK,
        n=24,
        smooth=36,
    )
    box("fork", "Palm.L", (222, -53, 394), (76, 17, 20), DARK, 5, segments=2)
    turned(
        "nozzle",
        "Palm.L",
        at_palm,
        Z,
        [
            (-11, 22),
            (-15, 29),
            (-19, 31),
            (-26, 31),
            (-29, 28, SILVER),
            (-29, 23, GUN),
            (-26, 21, BLACK),
            (-20, 20, SEAL),
            (-19, 16),
        ],
        DARK,
        closed=True,
        n=24,
    )
    drum("thruster", "Palm.L", (222, -63, 373), Z, 18, 5, ION, 1, n=24)
    for sign, kind in ((1, "outer"), (-1, "inner")):
        joint = "Jaw" + kind.title() + ".L"
        center = at_palm + Vector((sign * 37, -4, 0))
        # A hollow sleeve surrounds the last 6 mm of the rotating shaft. Its
        # rear shoulder is pressed into the stationary fork, behind the shaft.
        turned(
            f"bearing_{kind}",
            "Palm.L",
            center,
            Y,
            [(-1, 13.6), (-0.2, 14.4), (22.7, 14.4), (23.5, 13.6), (23.5, 12.6, BLACK), (-1, 12.6)],
            DARK,
            closed=True,
            n=12,
            smooth=36,
        )
        turned(
            f"axle_{kind}", joint, center, Y, [(-67, 8), (-66, 10), (-26, 11.5), (-3, 11), (5, 10)], GUN, n=14
        )
        # A clipped corner at the toe trims the folded envelope while the
        # flat pads still face one another over the full gripping surface.
        profile = [
            (-11, 7),
            (9, 5),
            (23, -32),
            (18, -79),
            (-4, -112),
            (-14, -112),
            (-23, -99),
            (-23, -85),
            (-15, -74),
            (-14, -43),
            (-21, -33),
        ]

        def profile_ring(d, path, center=center, sign=sign):
            def rake(z):
                # The inboard hook sweeps back around the nozzle. Both pads
                # retain a common contact patch in depth, unlike crossed tongs.
                reach = max(0, -z - 15)
                if d > -45:
                    # Preserve the inboard rear envelope on the thigh side.
                    stagger = 0 if sign < 0 else -0.18 * reach
                    return stagger + 0.21 * z + max(0, -z - 40) * 0.42
                stagger = (0.19 if sign < 0 else -0.047) * reach
                return stagger + 0.21 * z + max(0, -z - 69) * 0.38

            return [center + Vector((sign * x, d + rake(z), z)) for x, z in path]

        loft(f"claw_{kind}", joint, [profile_ring(d, profile) for d in (-66, -27)], DARK, bevel=3.0, smooth=22)
        cheek = [(-8, 1), (6, 0), (17, -29), (-13, -34), (-15, -31)]
        loft(
            f"claw_cheek_{kind}",
            joint,
            [profile_ring(d, cheek) for d in (-67.3, -64)],
            GUN,
            bevel=0.85,
            segments=1,
        )
        pad = [(-24, -85), (-19, -85), (-19, -100), (-24, -100)]
        loft(
            f"grip_pad_{kind}", joint, [profile_ring(d, pad) for d in (-63, -29)], BLACK, bevel=1.1, segments=1
        )
        # Lower shoe and transverse hinge cap are legible from a side camera.
        # Follow the outer flank between the two bends with a recessed shoe.
        flank = Vector((sign * 5 / 47, 0, 1)).normalized()
        panel(
            f"claw_flank_{kind}",
            joint,
            center + Vector((sign * 20.6, -56 if sign > 0 else -48, -55)),
            [(-14, 17), (9, 17), (13, 12), (11, -13), (7, -17), (-18, -17), (-21, -11), (-17, 13)],
            3.2,
            GUN,
            1.1,
            u=Y,
            v=flank,
            segments=1,
        )
        shoe = [(-5, -106), (-13, -106), (-17, -98), (-17, -90), (-9, -80), (11, -80)]
        loft(
            f"claw_shoe_{kind}",
            joint,
            [profile_ring(d, shoe) for d in (-67.4, -62)],
            GUN,
            bevel=1.0,
            segments=1,
        )
        drum(f"pin_{kind}", joint, center - Y * 68, Y, 5.6, 3.2, DARK, 0.6, 12)


def leg(armored):
    hip, knee, ankle = Vector((82, 0, 423)), Vector((96, -26, 251)), Vector((119, 4, 67))
    turned(
        "hip",
        "Hip.L",
        hip,
        X,
        [
            (-27, 30),
            (-22, 38),
            (-13, 41),
            (16, 41),
            (21, 39, BLACK),
            (23, 33, GUN),
            (29, 32),
            (33, 27),
            (34, 21, GUN),
            (34, 18, BLACK),
            (31, 16, BLACK),
            (24, 16),
        ],
        DARK,
        n=20,
    )
    beam("femur", "Hip.L", hip, knee.lerp(hip, 0.19), 32, DARK, 4)
    for upper, joint, base, end in [(True, "Hip.L", hip, knee), (False, "Knee.L", knee, ankle)]:
        v = (base - end).normalized()
        u = Y.cross(v).normalized()
        w = v.cross(u)
        mid = (base + end) / 2
        if upper:
            # A narrow spine behind the wraparound plate, relieved at the axle.
            frame = sym([(25, 45), (34, 30), (32, -31), (23, -44)])
            shield(
                "thigh_frame",
                joint,
                mid,
                frame,
                [(-28, 0.9, 0.9, 0), (-16, 1, 1, 0), (26, 1, 0.98, 1), (44, 0.85, 0.76, 2)],
                DARK,
                bevel=4,
                u=u,
                v=v,
                segments=1,
            )
            shield(
                "thigh_plate",
                joint,
                mid,
                sym([(28, 50), (42, 34), (43, -30), (32, -50)]),
                [
                    (-63, 0.71, 0.76, 0),
                    (-51, 0.95, 0.93, 0),
                    (-36, 1.03, 1, 0),
                    (-12, 1.05, 0.91, -1),
                    (6, 0.95, 0.78, -2),
                    (12, 0.86, 0.65, -3),
                ],
                WHITE,
                bevel=3.4,
                u=u,
                v=v,
            )
            inset = sym([(18, 39), (28, 29), (29, -26), (21, -37)])
            panel("thigh_seam", joint, mid - w * 63.2, inset, 1.8, EDGE, 0.65, u=u, v=v, segments=1)
            panel(
                "thigh_inset",
                joint,
                mid - w * 64.2,
                [(x * 0.958, z * 0.963) for x, z in inset],
                2.5,
                WHITE,
                1,
                u=u,
                v=v,
                segments=1,
            )
            for i, x in enumerate((-18, 18)):
                drum(f"thigh_pin_{i}", joint, mid - w * 65.7 + u * x + v * 31, w, 1.9, 1.2, EDGE, 0.35, 8)
        else:
            box("shin_frame", joint, mid - 5 * v, (68, 70, 154), DARK, 10, u=u, v=v)
            profile = sym([(36, 60), (53, 45), (58, 2), (55, -44), (44, -61), (33, -61), (24, -18), (20, -15)])
            shield(
                "shin_plate",
                joint,
                mid,
                profile,
                [
                    (-85, 0.74, 0.79, 3),
                    (-67, 0.97, 0.96, 0),
                    (-35, 1.04, 1.04, -2),
                    (-7, 1.02, 0.91, 4),
                    (16, 1, 0.73, 14),
                    (39, 0.94, 0.66, 14),
                    (49, 0.79, 0.47, 13),
                ],
                WHITE,
                # The seven contour rings already form the edge when the outer greave is fitted.
                bevel=0 if armored else 3.8,
                u=u,
                v=v,
                segments=1,
            )
            face = sym([(25, 49), (37, 37), (41, 7), (38, -31), (33, -40), (27, -40), (22, -12), (16, -9)])
            # The bead and its flush insert sit under the combat greave.
            panel(
                "shin_bead", joint, mid - w * 85.1, face, 2.0, EDGE, 0 if armored else 0.8, u=u, v=v, segments=1
            )
            panel(
                "shin_face",
                joint,
                mid - w * 86.3,
                [(x * 0.967, z * 0.967) for x, z in face],
                2.7,
                WHITE,
                0 if armored else 1.1,
                u=u,
                v=v,
                segments=1,
            )
            for i, x in enumerate((-25, 25)):
                drum(f"shin_pin_{i}", joint, mid - w * 88 + u * x + v * 40, w, 2.2, 1.5, EDGE, 0.4, 8)
            insert = mid - w * 76 - v * 34
            panel("shin_seal", joint, insert, sym([(23, 23), (32, -23)]), 15, DARK, 2.8, u=u, v=v)
            panel("shin_insert", joint, insert - w * 7, sym([(19, 17), (25, -16)]), 9, ORANGE, 2.5, u=u, v=v)
            for i, z in enumerate((-5, 4)):
                box(
                    f"shin_slit_{i}",
                    joint,
                    insert - w * 11.6 + v * z,
                    (30, 1.6, 2.4),
                    AMBER,
                    0.6,
                    u=u,
                    v=v,
                    segments=1,
                )
    turned(
        "knee",
        "Knee.L",
        knee,
        X,
        [
            (-49, 28),
            (-46, 38),
            (-35, 44),
            (-28, 44, BLACK),
            (-25, 40),
            (-20, 46),
            (20, 46),
            (24, 42, BLACK),
            (28, 42),
            (31, 45),
            (41, 44),
            (47, 38),
            (47, 32, BLACK),
            (45, 30, GUN),
            (49, 27),
            (50, 24),
        ],
        DARK,
        n=20,
    )
    turned(
        "ankle",
        "Ankle.L",
        ankle,
        X,
        [
            (-66, 22, ORANGE),
            (-62, 28, ORANGE),
            (-54, 28),
            (-48, 32),
            (-36, 41),
            (-29, 43, BLACK),
            (-24, 40),
            (26, 40, BLACK),
            (31, 42),
            (41, 42),
            (51, 36),
            (54, 29, ORANGE),
            (62, 29, ORANGE),
            (66, 25, AMBER),
            (66, 20, ORANGE),
            (68, 18, ORANGE),
            (68.5, 16),
        ],
        DARK,
        n=22,
    )
    shield(
        "instep",
        "Ankle.L",
        (119, -49, 68),
        sym([(22, 28), (29, 16), (31, -27)]),
        [(-23, 0.79, 0.73, 0), (-16, 1, 1, 0), (17, 1, 0.91, 0)],
        WHITE,
        bevel=3,
    )

    # A segmented outsole and a domed toe box, with a clear arch at the heel.
    center = Vector((119, 0, 0))
    toe = sym([(47, -162), (65, -151), (73, -128), (74, -41), (63, -11)])
    heel = sym([(60, -2), (68, 10), (68, 66), (54, 76)])
    for name, shape in [("fore", toe), ("heel", heel)]:
        cy = sum(p[1] for p in shape) / len(shape)
        rings = [
            [center + Vector((x * f, cy + (y - cy) * f, z)) for x, y in shape]
            for z, f in [(0, 0.986), (2, 1), (24, 0.975), (29, 0.942)]
        ]
        loft(f"sole_{name}", "Ankle.L", rings, lambda i, _: BLACK if i == 0 else DARK, smooth=30)
    box("sole_bridge", "Ankle.L", (119, -6, 17), (119, 72, 25), BLACK, 4)
    cover = []
    for z, width, length, dy in [
        (24, 0.94, 0.95, 0),
        (32, 0.91, 0.95, 0),
        (48, 0.84, 0.88, 2),
        (62, 0.68, 0.69, 7),
        (69, 0.49, 0.47, 13),
        (71, 0.33, 0.28, 19),
    ]:
        cover.append([center + Vector((x * width, -94 + (y + 94) * length + dy, z)) for x, y in toe])
    loft("toe_plate", "Ankle.L", cover, WHITE, smooth=44)
    for i, side in enumerate((-1, 1)):
        seam = []
        for ring in cover[1:]:
            base = ring[0]
            mark = Vector((119 + side * (base.x - 119) * 0.72, base.y, base.z))
            seam.append(
                [mark + dx * X + dy * Y for dx, dy in [(-1.0, -0.5), (1.0, -0.5), (1.0, 1.5), (-1.0, 1.5)]]
            )
        loft(f"toe_seam_{i}", "Ankle.L", seam, EDGE)
    shield(
        "heel_plate",
        "Ankle.L",
        (119, 50, 43),
        sym([(32, 21), (45, -19)]),
        [(-25, 1, 1, 3), (8, 1, 1, 0), (20, 0.91, 0.73, -4)],
        WHITE,
        bevel=3.8,
    )
    for i, x in enumerate((-34, 34)):
        box(
            f"toe_groove_{i}",
            "Ankle.L",
            (119 + x, -161.3, 14),
            (3.4, 2.2, 23),
            BLACK,
            0.7,
            v=Vector((0, 0.075, 1)),
            segments=1,
        )


def assemble(lenses=None, *, armored=False):
    head(lenses, armored=armored)
    torso(armored)
    yoke()
    arm()
    leg(armored)
