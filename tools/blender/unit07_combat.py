"""Combat equipment. Fitted armor, a hand-held emitter and a translucent honeycomb guard."""

from math import cos, radians, sin, tau

import bpy
import numpy as np
from mathutils import Matrix, Vector
from unit07_mesh import (
    AMBER,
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
    loft,
    panel,
    part,
    pbr,
    turned,
)
from unit07_outfit import (
    coating,
    grip_frame,
    handle,
    mount,
    project,
    socket,
    studs,
    transform,
)
from unit07_parts import CROWN_RINGS, sym


def helmet():
    # A narrow, crowned forehead guard leaves the original offset stripe
    # and the antenna visible. The second orange rib belongs to the guard.
    def saddle(name, profile, finish):
        rings = []
        for y, z, width, h in profile:
            rings.append(
                [
                    Vector((x * width, y, z + h * dz))
                    for x, dz in sym([(0.86, 0), (1, 0.17), (1, 0.65), (0.78, 0.92), (0.49, 1)])
                ]
            )
        loft(name, "Head", rings, finish, smooth=28)

    saddle(
        "helm_seal",
        [(-179, 818, 43, 12), (-152, 823, 59, 24), (-125, 840, 74, 20), (-99, 852, 84, 15), (-66, 858, 65, 11)],
        DARK,
    )
    saddle(
        "helm_transit",
        [(-170, 825, 35, 18), (-138, 838, 47, 21), (-106, 851, 53, 18), (-75, 861, 46, 13)],
        EDGE,
    )
    saddle(
        "helm_casque",
        [
            (-182, 821, 38, 19),
            (-168, 824, 49, 26),
            (-144, 838, 64, 30),
            (-110, 851, 88, 30),
            (-84, 859, 88, 23),
            (-66, 861, 76, 17),
        ],
        WHITE,
    )
    slope = Vector((0, 0.63, 1)).normalized()
    panel(
        "helm_peak",
        "Head",
        (0, -181, 834),
        sym([(34, 18), (42, 7), (32, -20), (26, -21)]),
        10,
        WHITE,
        3.8,
        v=slope,
    )
    panel("helm_recess", "Head", (0, -186, 835), sym([(25, 6), (26, 4), (22, -7)]), 4, GUN, 1, v=slope)
    panel("helm_catch", "Head", (0, -188, 835), sym([(22, 4), (23, 2), (20, -4)]), 3, WHITE, 0.8, v=slope)
    panel("helm_ridge", "Head", (0, -170, 846), sym([(24, 6), (42, 3), (37, -2)]), 11, EDGE, 1.6, v=slope)
    for i, x in enumerate((-31, 31)):
        drum(f"helm_pin_{i}", "Head", (x, -187, 834), Y, 2.45, 4.5, GUN, 0.6, n=6)
    for sign in (-1, 1):
        # Follow the shell's meridians. The rolled edge starts normal to the
        # visor rim and turns towards the top of the head under the crest.
        rings = []
        for i, (y, width, height, bow) in enumerate(CROWN_RINGS[1:-1]):
            section = []
            turn = i * 1.42 / (len(CROWN_RINGS) - 3)
            for theta, lip in [(1.26, 0), (1.26, 4), (1.235, 5), (0.92, 5), (0.897, 4), (0.897, 0)]:
                t = sin(theta)
                x = width * cos(theta) ** 0.83 * (1 - 0.086 * t)
                p = Vector((sign * x, y - bow * t * t + 10, 738 + height * t**0.93))
                normal = Vector((sign * cos(theta) * sin(turn), -cos(turn), t * sin(turn)))
                section.append(p + normal * lip)
            rings.append(section)
        loft(f"helm_band_{sign}", "Head", rings, lambda i, j: ORANGE if j == 2 else EDGE, smooth=44)
        # Split jaw rails hug the cheeks and have a flush, chamfered catch.
        sections = []
        for x, y, z, dz in [
            (59, -152, 641, 9),
            (68, -151, 644, 13),
            (88, -144, 650, 15),
            (110, -127, 659, 16),
            (129, -103, 670, 15),
            (145, -71, 684, 12),
        ]:
            sections.append(
                [
                    Vector((sign * x, y + dy, z + d * dz))
                    for dy, d in [
                        (-15, -0.44),
                        (-12, 0.57),
                        (-6, 1),
                        (6, 0.93),
                        (8, -0.52),
                        (4, -1),
                        (-9, -0.85),
                    ]
                ]
            )
        loft("helm_rail_" + str(sign), "Head", sections, DARK, smooth=28)
        u = Vector((1, sign * 1.14, 0)).normalized()
        panel(
            "helm_temples_" + str(sign),
            "Head",
            (sign * 113, -131, 659),
            [(sign * x, z) for x, z in [(-62, -24), (-54, 6), (28, 34), (45, 21), (44, -3), (-32, -30)]],
            22,
            GUN,
            4,
            u=u,
        )
        panel(
            "helm_lock_" + str(sign),
            "Head",
            (sign * 121, -138, 660),
            [(sign * x, z) for x, z in [(-35, -11), (-30, 2), (21, 21), (30, 10), (18, -5), (-26, -18)]],
            6,
            DARK,
            1.3,
            u=u,
        )


def mantle():
    # Side castings enter first. A single frontal breastplate, including its
    # recessed vent and serial, locks over the seam between the castings.
    for sign in (-1, 1):
        side = str(sign)
        u = Vector((1, sign * 0.61, 0)).normalized()
        points = [(102, 609), (125, 625), (158, 625), (182, 587), (176, 529), (131, 510), (102, 530)]
        panel("gorget_" + side, "Chest", (0, -92, 0), [(sign * x, z) for x, z in points], 81, DARK, 7)
        panel(
            "pauldron_" + side,
            "Chest",
            (sign * 141, -142, 580),
            [
                (sign * x, z)
                for x, z in [
                    (-41, 34),
                    (-25, 49),
                    (31, 48),
                    (50, 22),
                    (55, -29),
                    (31, -43),
                    (-16, -49),
                    (-40, -31),
                ]
            ],
            33,
            GUN,
            6,
            u=u,
        )
        panel(
            "rib_" + side,
            "Chest",
            (sign * 148, -158, 580),
            [
                (sign * x, z)
                for x, z in [
                    (-34, 28),
                    (-20, 37),
                    (24, 38),
                    (40, 20),
                    (46, -23),
                    (24, -34),
                    (-13, -38),
                    (-34, -26),
                ]
            ],
            23,
            DARK,
            4.2,
            u=u,
        )
        # The collar follows the underside of the jaw. Its inner edge
        # drops away from the head as the helmet rolls with the recoil.
        collar = []
        for x, height, bevel in [
            (104, 623, 0),
            (121, 633, 3),
            (144, 639, 5),
            (166, 637, 6),
            (182, 651, 10),
            (192, 644, 14),
        ]:
            collar.append(
                [
                    Vector((sign * x, y, z))
                    for y, z in [
                        (-145 + bevel, 571),
                        (-159 + bevel, 596),
                        (-151 + bevel, height - 19),
                        (-109, height),
                        (-94, height - 2),
                        (-74, height - 12),
                        (-63, 593),
                        (-90, 567),
                    ]
                ]
            )
        loft("collar_ridge_" + side, "Chest", collar, lambda i, j: GUN if j in (2, 3) else DARK, smooth=27)
        # Recessed drums flank the breastplate.
        drum("shoulder_shroud_" + side, "Chest", (sign * 159, -88, 574), X, 50, 60, DARK, 6, n=12)
        drum("shroud_end_" + side, "Chest", (sign * 181, -88, 574), X, 40, 22, BLACK, 4, n=12)
        # A stepped rear bearing fills the space behind each raised elbow.
        # The narrow end clears the returning cuff throughout the draw.
        turned(
            "mantle_bearing_" + side,
            "Chest",
            (sign * 145, -10, 569),
            sign * X,
            [
                (8, 42),
                (15, 57),
                (50, 57, GUN),
                (58, 54, BLACK),
                (66, 51, DARK),
                (74, 51, GUN),
                (82, 46, BLACK),
                (97, 46, DARK),
                (107, 39),
                (111, 31),
            ],
            DARK,
            n=10,
        )
        panel(
            "bib_" + side,
            "Chest",
            (0, -105, 0),
            [
                (sign * x, z)
                for x, z in [(101, 590), (119, 604), (141, 571), (132, 531), (107, 506), (100, 524)]
            ],
            71,
            DARK,
            5,
        )
        # A narrow tongue seats on the round front corner of the chest.
        panel(
            "bib_tab_" + side,
            "Chest",
            (sign * 105, -136, 561),
            sym([(13, 14), (15, 11), (14, -14)]),
            9,
            BLACK,
            1,
        )
    panel(
        "plastron_yoke",
        "Chest",
        (0, -160, 549),
        sym([(72, 64), (94, 34), (94, -7), (81, -35), (47, -68)]),
        14,
        DARK,
        5,
    )
    panel(
        "plastron_gorget",
        "Chest",
        (0, -166, 600),
        sym([(41, 10), (64, 17), (81, 4), (77, -12), (43, -18)]),
        20,
        DARK,
        3.2,
    )
    shaped = sym([(41, 43), (57, 60), (70, 60), (94, 20), (73, -15), (44, -66), (33, -66), (26, -30)])
    panel(
        "plastron_transit",
        "Chest",
        (0, -180, 548),
        sym([(46, 41), (62, 46), (85, 7), (48, -47), (36, -44), (31, -24)]),
        21,
        EDGE,
        4.0,
    )
    # Slightly convex face and dark reveal around the lower cut-out.
    for name, y, thick, factor, finish in [
        ("plastron_frame", -166, 27, 1.06, DARK),
        ("plastron", -185, 25, 1, WHITE),
    ]:
        panel(
            name,
            "Chest",
            (0, y, 546),
            [(x * factor * (1.105 if name == "plastron" else 1), z * factor) for x, z in shaped],
            thick,
            finish,
            5.4,
        )
    # Faceted returns flank the lettering. The two countersunk fasteners
    # belong to this plate and travel with it during the switch.
    for sign in (-1, 1):
        flank = [(63, 34), (60, 54), (73, 54), (98, 19), (71, -18), (43, -58), (39, -53)]
        rings = [
            [Vector((sign * (x * size + 65 * (1 - size)), y, z * size + 546)) for x, z in flank]
            for y, size in [(-194, 1), (-198.5, 1), (-201, 0.9)]
        ]
        loft(f"plastron_facet_{sign}", "Chest", rings, lambda i, j: EDGE if i == 0 else WHITE)
        drum(f"plastron_pin_{sign}", "Chest", (sign * 80, -201, 566), Y, 2.5, 1.8, GUN, 0.5, n=6)
    for name, y, scale, finish in [("plastron_bezel", -173, 1, GUN), ("plastron_vent", -184, 0.92, ORANGE)]:
        panel(
            name,
            "Chest",
            (0, y, 497),
            [(x * scale, z * scale) for x, z in sym([(27, 21), (35, -17), (32, -20)])],
            13,
            finish,
            2,
        )
    for i, z in enumerate([492, 502]):
        box(f"plastron_gill_{i}", "Chest", (0, -191, z), (40, 3.8, 2.8), "Inlay", 0.6)
    # The inlay is solid geometry so the chest reads even without textures.
    outer = [(-8, -17), (8, -17), (13, -12), (13, 12), (8, 17), (-8, 17), (-13, 12), (-13, -12)]
    inner = [(-3, -11), (3, -11), (5, -9), (5, 9), (3, 11), (-3, 11), (-5, 9), (-5, -9)]
    rings = [
        [Vector((x * 0.95 + 25, y, z * 0.95 + 566)) for x, z in contour]
        for contour, y in [(outer, -196), (outer, -199), (inner, -199), (inner, -196)]
    ]
    loft("plastron_0", "Chest", rings, "Inlay", closed=True)
    panel(
        "plastron_7",
        "Chest",
        (53, -198, 566),
        [(-11, 15), (12, 15), (12, 9), (-2, -15), (-10, -15), (4, 9), (-11, 9)],
        2,
        "Inlay",
        0.4,
    )
    panel("chin_shield", "Pelvis", (0, -78, 424), sym([(43, 29), (61, 15), (42, -40), (22, -51)]), 36, DARK, 6)
    panel("chin_inset", "Pelvis", (0, -96, 420), sym([(31, 14), (48, 23), (36, -34), (20, -42)]), 17, GUN, 4)


def vanes():
    # The crown is a shallow saddle, with a folded dark return in front
    # of the exposed roller. It approaches vertically over the joint.
    shoulder = Vector((210, 72, 907))
    rings = []
    for dx, lo, hi in [
        (-48, 63, 82),
        (-42, 69, 93),
        (-29, 92, 110),
        (-15, 95, 113),
        (14, 95, 118),
        (58, 90, 114),
        (101, 83, 108),
        (132, 64, 89),
        (148, 51, 70),
    ]:
        rings.append(
            [
                shoulder
                + Vector(
                    (dx, y - max(0, y + 39) * max(min(0.94, max(0, 40 - dx) / 94), max(0, dx - 94) * 0.013), z)
                )
                for y, z in [
                    (-97, lo + 6),
                    (-97, hi - 8),
                    (-86, hi - 2),
                    (-62, hi + 1),
                    (52, hi + 1),
                    (77, hi - 6),
                    (82, lo + 3),
                    (70, lo),
                    (-81, lo),
                ]
            ]
        )
    loft("crest", "Boom.L", rings, lambda i, j: GUN if 2 <= j <= 4 else DARK, smooth=26)
    lip = []
    for x, lower, top in [
        (-59, 59, 78),
        (-56, 38, 86),
        (-39, 33, 101),
        (-31, 53, 104),
        (-19, 69, 108),
        (36, 72, 111),
        (54, 51, 107),
        (66, 28, 102),
        (122, 32, 89),
        (151, 34, 69),
        (166, 41, 60),
    ]:
        lip.append(
            [
                shoulder + Vector((x, y, z))
                for y, z in [
                    (-109 - max(0, x - 54) * 0.26, lower + 4),
                    (-111 - max(0, x - 54) * 0.26, lower + 7),
                    (-111 - max(0, x - 54) * 0.26, lower + 10),
                    (-110 - max(0, x - 54) * 0.26, top - 5),
                    (-105 - max(0, x - 54) * 0.26, top),
                    (-88, top),
                    (-85, lower),
                    (-101, lower - 2),
                ]
            ]
        )
    loft(
        "crest_brow",
        "Boom.L",
        lip,
        lambda i, j: BLACK if j in (1, 5, 6) else DARK if j == 2 else GUN,
        smooth=24,
    )
    for index, direction in enumerate((-1, 1)):
        line = []
        for x, elevation in [(36, 112), (44, 113), (53, 110)]:
            dx = x * direction + 20
            z = elevation - (4 if direction < 0 else 0)
            line.append(
                [
                    shoulder + Vector((dx + max(0, y + 55) * (0.265 if direction < 0 else 0.03), y, z + h))
                    for y, h in [(-111, -18), (-112, -5), (-95, 4), (66, 4), (77, 0), (53, -6), (-90, -9)]
                ]
            )
        loft(f"crest_ridge_{index}", "Boom.L", line, lambda i, j: GUN if j in (1, 2) else DARK, smooth=21)
    # A recessed dark roller guard continues the crown over the orange casting.
    loops = []
    for x, inset in [(-27, 4), (-24, 0), (24, 0), (27, 4)]:
        loops.append(
            [
                shoulder + Vector((x, y + inset, z))
                for y, z in [
                    (-90, -1),
                    (-97, 3),
                    (-103, 23),
                    (-104, 43),
                    (-98, 63),
                    (-91, 83),
                    (-87, 82),
                    (-87, 1),
                ]
            ]
        )
    loft("crest_lock", "Boom.L", loops, lambda i, j: BLACK if i == 1 else DARK, smooth=35)
    panel(
        "crest_catch",
        "Boom.L",
        shoulder + Vector((-48, -109, 65)),
        [(-9, 6), (8, 7), (8, -5), (-8, -5)],
        4,
        AMBER,
        1.3,
    )
    crown = [(-8, -84), (38, -85), (45, 25), (39, 51), (16, 49)]
    panel("crest_stripe", "Boom.L", shoulder + Z * 117, crown, 7, ORANGE, 2, u=X, v=Y)
    panel(
        "crest_flash",
        "Boom.L",
        shoulder + Vector((0, -111, 0)),
        [(-6, 106), (4, 110), (45, 110), (56, 95), (46, 94), (16, 97)],
        6,
        ORANGE,
        1.3,
    )
    panel(
        "crest_return",
        "Boom.L",
        shoulder + Vector((0, -97, 0)),
        [(-60, 72), (-49, 91), (-37, 84), (-31, 17), (-49, -52), (-67, -54), (-72, -10)],
        20,
        DARK,
        5,
    )
    # The inner cheek sweeps away from the rod as it approaches the collar.
    slope = Vector((0, 0.17, 1)).normalized()
    panel(
        "crest_spar",
        "Boom.L",
        (0, -33, 910),
        [
            (135, 6),
            (157, 16),
            (164, -32),
            (169, -93),
            (169, -132),
            (159, -177),
            (146, -165),
            (139, -108),
            (128, -41),
        ],
        11,
        DARK,
        3,
        v=slope,
    )
    crown_return = []
    for x, width, bottom, top in [
        (94, 58, 7, 94),
        (102, 80, 14, 91),
        (127, 70, 25, 82),
        (149, 49, 28, 61),
        (159, 38, 29, 60),
    ]:
        crown_return.append(
            [
                shoulder + Vector((x, y - max(0, x - 119) * 1.5, z))
                for y, z in [
                    (-width - 14, bottom + 13),
                    (-width - 16, top - 12),
                    (-width + 6, top),
                    (0.45 * width, top),
                    (width - 7, top - 10),
                    (width, bottom + 7),
                    (0.32 * width, bottom + 13),
                    (-0.74 * width, bottom),
                ]
            ]
        )
    loft("crest_buttress", "Boom.L", crown_return, lambda i, j: GUN if 1 <= j < 4 else DARK, smooth=27)
    # The outer return follows the silver shoulder wheel under the crown.
    panel(
        "crest_cheek",
        "Boom.L",
        (306, 0, 0),
        [
            (-16, 903),
            (-18, 967),
            (7, 997),
            (78, 1003),
            (133, 979),
            (155, 951),
            (136, 896),
            (111, 916),
            (61, 935),
            (15, 919),
        ],
        27,
        DARK,
        5,
        u=Y,
    )
    # Wide shell swept forward, with the vent in the chamfer at the tip.
    # The upper pivot cap and the vane have independent approach vectors.
    v = Vector((-0.365, 0.044, 0.931)).normalized()
    u = Vector((0.49, 0.87, 0)).normalized()
    n = u.cross(v).normalized()
    u = v.cross(n).normalized()
    origin = shoulder + Vector((88, -92, -169))
    shape = [
        (-82, 82),
        (-36, 135),
        (23, 151),
        (69, 115),
        (69, 40),
        (89, -31),
        (55, -129),
        (-28, -152),
        (-76, -137),
        (-76, -93),
        (-98, -65),
        (-93, 14),
    ]

    def fairing(name, pos, outline, sections, finishes):
        rings = [
            [origin + n * (pos + w) + u * (x * su + dx) + v * (y * sv + dy) for x, y in outline]
            for w, su, sv, dx, dy in sections
        ]
        loft(name, "Boom.L", rings, lambda i, j: finishes[i], smooth=28)

    fairing(
        "guard_backing",
        0,
        [(x, y + max(0, y - 100) * 0.46) for x, y in shape],
        [(-31, 0.81, 0.87, 0, -12), (-16, 0.95, 0.99, 0, -10), (1, 0.95, 1, 0, -9), (12, 0.91, 0.93, 0, -10)],
        [DARK, GUN, BLACK],
    )
    fairing(
        "guard_transit",
        13,
        [(-52, 83), (6, 127), (47, 106), (66, -29), (48, -119), (-43, -130), (-66, -77)],
        [(-9, 1, 1, 0, 0), (7, 1, 1, 0, 0), (12, 0.91, 0.94, 0, 0)],
        [EDGE, WHITE],
    )
    fairing(
        "guard_keel",
        1,
        [(-57, 78), (-29, 96), (4, 93), (24, -107), (-28, -159), (-77, -139), (-88, -55)],
        [(-34, 0.78, 0.82, 8, 0), (-28, 1, 0.95, 2, 0), (-16, 1, 1, 0, 0), (0, 0.90, 0.91, 0, 0)],
        [DARK, GUN, BLACK],
    )
    origin += Vector((18, -5, 14))
    shape = [(x * 1.21 - y * 0.052, y if y > 0 else y * 0.935) for x, y in shape]
    fairing(
        "guard_plate",
        16,
        shape,
        [
            (-27, 0.89, 0.94, 0, 1),
            (-8, 1, 1, 0, 1),
            (10, 1, 1, 0, 1),
            (18, 0.93, 0.97, 0, 1),
            (19, 0.89, 0.953, 0, 1),
        ],
        [EDGE, WHITE, WHITE, WHITE],
    )
    face = [(-62, 17), (-45, 71), (38, 104), (58, 69), (52, 23), (31, 8), (20, -43), (-10, -76), (-67, -70)]
    fairing(
        "guard_inlay",
        35,
        face,
        [
            (-3, 1, 1, 0, 0),
            (2, 1, 1, 0, 0),
            (3, 0.90, 0.95, 0, 0),
            (7, 0.90, 0.95, 0, 0),
            (9, 0.84, 0.91, 0, 0),
        ],
        [GUN, DARK, EDGE, WHITE],
    )
    for i, (dx, dy) in enumerate([(33, 6), (-49, 46)]):
        drum(f"guard_bolt_{i}", "Boom.L", origin + n * 43 + u * dx + v * dy, n, 8.5, 6, ORANGE, 1, n=8)
    panel(
        "guard_vent",
        "Boom.L",
        origin + n * 34 - v * 106 - u * 7,
        [(-55, 24), (58, 24), (46, -17), (-36, -21)],
        11,
        DARK,
        3,
        u=u,
        v=v,
    )
    for i, dz in enumerate((7, -4)):
        panel(
            f"guard_vane_{i}",
            "Boom.L",
            origin + n * 40 - v * (106 - dz) - u * 7,
            [(-41, 3), (44, 5), (42, -4), (-36, -5)],
            3,
            BLACK,
            1,
            u=u,
            v=v,
        )


def legs():
    # The thigh follows a continuous bevel from the leading face to
    # a separate white field on the outside of the joint.
    strips = []
    for x, y, lo, hi, dx, dy in [
        (29, -93, 315, 369, 3, 17),
        (39, -100, 293, 383, 0, 17),
        (99, -100, 286, 388, 0, 17),
        (124, -96, 293, 383, -3, 17),
        (151, -78, 300, 382, -12, 12),
        (163, -52, 290, 388, -15, 2),
        (160, -14, 301, 380, -14, 1),
        (148, 7, 320, 365, -12, -6),
    ]:
        strips.append(
            [
                Vector((x + dx * t, y + dy * t, z))
                for t, z in [(0.3, lo), (0, lo + 6), (0, hi - 6), (0.27, hi), (0.87, hi - 3), (1, lo + 4)]
            ]
        )

    loft("cuirass", "Hip.L", strips, lambda i, j: BLACK if j == 4 else DARK, smooth=23)
    panel(
        "cuirass_transit",
        "Hip.L",
        (86, -102, 337),
        sym([(30, 36), (38, 22), (35, -25), (26, -37)]),
        13,
        EDGE,
        2.9,
    )
    # The upper row overhangs the root. The lower lip runs round to meet
    # the knee bearing. The outer strip keeps a visible gasket at the turn.
    plate = []
    for z, x, half, y in [
        (283, 83, 27, -102),
        (290, 78, 40, -108),
        (305, 80, 48, -111),
        (358, 82, 47, -114),
        (376, 90, 43, -112),
        (384, 88, 36, -103),
    ]:
        plate.append(
            [
                Vector((x + half * dx, y + depth, z))
                for dx, depth in [(-1, 15), (-0.88, 4), (-0.66, 0), (0.78, -1), (1, 7), (0.93, 24), (-0.9, 22)]
            ]
        )
    loft("cuirass_facet", "Hip.L", plate, lambda i, j: EDGE if j in (4, 5, 6) else WHITE, smooth=24)
    side = []
    for z, x, p, q in [(305, 171, -79, -28), (317, 190, -92, -19), (377, 185, -90, -19), (397, 158, -69, -27)]:
        side.append(
            [
                Vector((xx, y, z))
                for xx, y in [(144, p + 2), (x - 14, p), (x, p + 12), (x, q - 3), (x - 11, q + 6), (142, q + 4)]
            ]
        )
    loft("cuirass_side", "Hip.L", side, lambda i, j: WHITE if j in (0, 1, 2, 3) else EDGE, smooth=26)
    panel("cuirass_trim", "Hip.L", (139, -86, 344), [(-8, -44), (-2, 43), (8, 40), (10, -41)], 20, BLACK, 2)
    drum("cuirass_bolt", "Hip.L", (111, -111, 314), Y, 2.9, 5, DARK, 0.6, n=6)
    panel("knee_pad", "Knee.L", (96, -77, 254), sym([(35, 36), (49, 20), (41, -21), (19, -33)]), 19, DARK, 5)
    panel("knee_transit", "Knee.L", (96, -87, 252), sym([(24, 20), (26, 13), (24, -18)]), 7, EDGE, 2.3)
    panel(
        "knee_insert", "Knee.L", (96, -90, 246), sym([(30, 20), (34, 13), (33, -17), (23, -22)]), 16, BLACK, 3.2
    )
    panel("knee_return", "Knee.L", (96, -98, 244), sym([(29, 14), (31, 11), (27, -13)]), 7, GUN, 2.6)
    # A folded return wraps around the outside of each kneecap.
    cheek = []
    for z, x, near, far in [
        (254, 165, -83, -69),
        (265, 187, -91, -62),
        (284, 189, -95, -65),
        (305, 180, -93, -69),
        (314, 163, -85, -71),
    ]:
        cheek.append(
            [
                Vector((i, j, z))
                for i, j in [
                    (131, -84),
                    (x - 13, near),
                    (x, near + 8),
                    (x - 3, far),
                    (x - 12, far + 2),
                    (146, -73),
                    (132, -76),
                ]
            ]
        )
    loft("knee_spur", "Knee.L", cheek, lambda i, j: GUN if j in (1, 3) else DARK, smooth=36)
    # A C-shaped solid slips over each shin from the front. One piece
    # carries the ivory flanks, the edge treatment and the inset lining.
    contour = [
        (79, 11),
        (84, -26),
        (84, -60),
        (76, -88),
        (59, -109),
        (36, -115),
        (0, -116),
        (-36, -115),
        (-59, -109),
        (-76, -88),
        (-84, -60),
        (-84, -26),
        (-79, 11),
        (-65, 8),
        (-67, -36),
        (-65, -54),
        (-58, -68),
        (-39, -90),
        (-25, -96),
        (0, -97),
        (25, -96),
        (39, -90),
        (58, -68),
        (65, -54),
        (67, -36),
        (65, 8),
    ]
    layers = []
    for t, scale in [(0, 0.95), (0.08, 1.015), (0.44, 1.02), (0.85, 1.00), (0.96, 0.975), (1, 0.932)]:
        layer = []
        for x, y in contour:
            flank = max(0, 1 - (abs(x) / 68) ** 2)
            sole = 103 + flank * 27 + max(0, y + 57) * 0.22
            lip = 253 - 36 * flank - max(0, y + 53) * 0.21
            layer.append(Vector((114 - 13 * t + x * scale, -29 + scale * y, sole * (1 - t) + lip * t)))
        layers.append(layer)
    # Connect the outer and inner contours at every station. Triangulating
    # a single concave, non-planar end cap would bridge the shin cavity.
    ribs = [[row[j] for row in layers] + [row[-j - 1] for row in reversed(layers)] for j in range(13)]

    def greave_finish(i, j):
        if j in (0, 11):
            return EDGE
        return WHITE if j <= 3 else EDGE if j == 4 else DARK

    loft("greave_field", "Knee.L", ribs, greave_finish, smooth=25)
    panel("greave_transit", "Knee.L", (109, -146, 164), sym([(20, 31), (33, 21), (30, -28)]), 12, EDGE, 2.4)
    panel(
        "greave_apron",
        "Knee.L",
        (109, -146, 172),
        sym([(35, 37), (47, 60), (60, 53), (55, -48), (39, -51), (28, -7)]),
        15,
        WHITE,
        3.1,
    )
    panel(
        "greave_notch",
        "Knee.L",
        (109, -147, 128),
        sym([(24, 13), (39, -15), (30, -16), (22, -5)]),
        14,
        DARK,
        2.7,
    )
    for name, y, d, scale, finish in [
        ("greave_seal", -154, 12, 1, DARK),
        ("greave_mark", -159, 6, 0.87, ORANGE),
    ]:
        panel(
            name,
            "Knee.L",
            (109, y, 156),
            [(x * scale, z * scale) for x, z in sym([(21, 20), (31, -19)])],
            d,
            finish,
            1.5,
        )
    panel(
        "greave_tab",
        "Knee.L",
        (196.8, -80, 131),
        [(-21, -6), (-16, 12), (1, 20), (11, 11), (3, -12), (-12, -19)],
        9,
        AMBER,
        2.4,
        u=Y,
    )
    for i, z in enumerate([151, 161]):
        box(f"greave_slit_{i}", "Knee.L", (109, -162, z), (34, 2, 2.1), AMBER, 0.45)
    # Low, wide bumper shells. The flexible-looking black line between
    # the toe halves is a separate rigid spine.
    for kind, x in enumerate((65, 170)):
        rings = []
        for z, width, y0, y1 in [
            (4, 44, -192, -164),
            (11, 49, -198, -164),
            (32, 49, -198, -164),
            (36, 47, -195, -163),
            (39, 45, -193, -161),
            (55, 43, -185, -154),
            (69, 40, -173, -142),
            (76, 34, -161, -122),
            (80, 29, -142, -112),
        ]:
            rings.append(
                [
                    Vector((x + xx, y, z))
                    for xx, y in sym([(width * 0.64, y0), (width, y0 + 12), (width, y1 - 5), (width * 0.9, y1)])
                ]
            )
        loft(
            f"toe_cap_{kind}",
            "Ankle.L",
            rings,
            lambda i, j: [BLACK, DARK, GUN, BLACK, WHITE, WHITE, WHITE, WHITE][i],
            smooth=32,
        )
        drum(f"toe_pin_{kind}", "Ankle.L", (x, -189.1, 47), Y, 2.4, 3.5, GUN, 0.7, n=6)
    panel(
        "toe_spine",
        "Ankle.L",
        (119, 0, 0),
        [
            (-196, 6),
            (-198, 29),
            (-186, 59),
            (-159, 80),
            (-112, 80),
            (-140, 65),
            (-158, 49),
            (-164, 26),
            (-164, 6),
        ],
        15,
        BLACK,
        1.45,
        u=Y,
    )
    panel(
        "toe_knuckle",
        "Ankle.L",
        (119, 0, 0),
        [(-152, 77), (-150, 88), (-125, 95), (-114, 94), (-114, 76)],
        59,
        DARK,
        3,
        u=Y,
    )
    box(
        "toe_tab", "Ankle.L", (119, -134, 92), (48, 24, 6.5), EDGE, 2, u=X, v=Vector((0, -0.28, 1)).normalized()
    )
    for i, x in enumerate((33, 205)):
        panel(
            f"toe_outsole_{i}",
            "Ankle.L",
            (x, 0, 0),
            [(-185, 6), (-188, 27), (-166, 41), (-78, 45), (-57, 23), (-57, 6)],
            21,
            DARK,
            3.1,
            u=Y,
        )
    # Replace the exposed amber axle with a gunmetal cup with an inset amber hub.
    drum("spat_drum", "Ankle.L", (198, 4, 67), X, 46, 22, DARK, 3.5, n=14)
    drum("spat_washer", "Ankle.L", (209, 4, 67), X, 34, 11, GUN, 2.6, n=12)
    drum("spat_pin", "Ankle.L", (214, 4, 67), X, 17, 5, AMBER, 1.8, n=12)
    panel(
        "spat_heel",
        "Ankle.L",
        (199, 0, 0),
        [(-53, 7), (-53, 24), (-31, 57), (37, 65), (65, 31), (66, 7)],
        18,
        DARK,
        3,
        u=Y,
    )
    # The inner hub has its own rail. Its flared guard follows the inside
    # of the heel and covers the opposite end of the orange axle.
    turned(
        "hub_joint",
        "Ankle.L",
        (52, 4, 53),
        -X,
        [
            (0, 17),
            (3, 20),
            (24, 20, GUN),
            (29, 18, BLACK),
            (30, 16, DARK),
            (34, 16),
            (35, 12, AMBER),
            (39, 10, AMBER),
        ],
        DARK,
        n=12,
    )
    panel(
        "hub_heel",
        "Ankle.L",
        (29, 0, 0),
        [(-49, 6), (-47, 26), (-20, 63), (37, 68), (70, 32), (74, 6)],
        31,
        DARK,
        3.8,
        u=Y,
    )
    panel(
        "hub_strike",
        "Ankle.L",
        (16, 0, 0),
        [(-41, 6), (-37, 25), (47, 34), (69, 22), (73, 6)],
        16,
        GUN,
        2.7,
        u=Y,
    )


def armor():
    helmet()
    mantle()
    vanes()
    legs()


def socket_shell(prefix, parent, palm, frame):
    """Cup the complete hand. Both ends of the bar seat in the milled sidewalls."""
    handle(prefix, parent, palm, frame)
    axes = (frame.inverted() @ palm).to_3x3()
    u, v, w = (axes @ axis for axis in (X, Y, Z))
    # The claws finish 20 mm below grip center. The closed base ties the
    # receiver to the cheek plates, leaving space for the hinge behind it.
    turned(
        prefix + "_back",
        parent,
        -w * 39,
        w,
        [(-14.5, 79), (-8.5, 85), (2, 85, GUN), (5, 89, GUN), (14, 89, GUN), (16, 87)],
        DARK,
        n=12,
    )
    for i, sign in enumerate([-1, 1]):
        p = v * (sign * 67)
        side = [(-67, -37), (67, -37), (74, -22), (66, 14), (41, 34), (-41, 34), (-66, 14)]
        panel(f"{prefix}_cheek_{i}", parent, p, side, 32, GUN, 4.5, u=u, v=w, segments=1)
        drum(f"{prefix}_bolt_{i}", parent, p + sign * v * 16, v, 21, 9, BLACK, 2, 8)
        drum(f"{prefix}_bolt_cap_{i}", parent, p + sign * v * 21, v, 14, 6, ORANGE, 1, 8)
        # Recessed opening around the knuckles at the wrist end.
        sidewall = [(-66, -35), (65, -35), (65, 24), (41, 43), (26, 88), (-19, 96), (-50, 73), (-67, 7)]
        panel(f"{prefix}_skirt_{i}", parent, sign * u * 75, sidewall, 17, DARK, 4, u=v, v=w, segments=1)
        panel(
            f"{prefix}_side_{i}",
            parent,
            sign * u * 84,
            [(-43, -30), (44, -30), (38, 17), (14, 64), (-19, 70), (-41, 29)],
            12,
            WHITE if prefix == "emitter" else GUN,
            3,
            u=v,
            v=w,
            segments=1,
        )


def cannon():
    parent = "Emitter"
    node = socket(parent)
    grip = grip_frame("R")
    axes = (
        Matrix.Rotation(radians(-50), 3, Z)
        @ Matrix.Rotation(radians(7), 3, Y)
        @ Matrix.Rotation(radians(13), 3, X)
    )
    frame = transform(grip.translation * 1000, axes)
    socket_shell("emitter", parent, grip, frame)
    front = -Y
    # Taper from the broad ceramic breech to the stepped, recessed optic.
    turned(
        "receiver",
        parent,
        (0, 0, 0),
        front,
        [
            (51, 49),
            (62, 76),
            (71, 87, GUN),
            (74, 91, ORANGE),
            (77, 94, ORANGE),
            (94, 94, AMBER),
            (98, 91, BLACK),
            (100, 82),
            (155, 79, BLACK),
            (162, 83, BLACK),
            (168, 83, GUN),
            (171, 75),
        ],
        DARK,
        n=16,
    )
    # A canted landing face keeps the oblique optical carrier flush.
    # Both sides of the break have the same normal, with 0.53 mm play.
    angle = radians(17)
    slope = sin(angle) / cos(angle)
    stop = 225 - (225 - 202) / cos(angle) - 0.53
    nose = []
    for r, depth, tilt in [(76, 166, 0), (80, stop - 6, slope), (75, stop - 2, slope), (71, stop, slope)]:
        nose.append(
            [Vector((r * cos(y), -depth + tilt * r * cos(y), r * sin(y))) for y in np.arange(16) * tau / 16]
        )
    loft("receiver_nose", parent, nose, lambda i, j: [DARK, GUN, SILVER][i], smooth=43)
    socket_parts = set(bpy.data.objects)
    turned(
        "muzzle",
        parent,
        (0, 0, 0),
        front,
        [
            (202, 82),
            (212, 89),
            (237, 89),
            (247, 84, GUN),
            (252, 75, DARK),
            (253, 60, BLACK),
            (248, 53),
            (226, 46),
            (210, 50),
        ],
        DARK,
        n=20,
        closed=True,
    )
    turned(
        "emitter_seal",
        parent,
        (0, 0, 0),
        front,
        [
            (226, 51),
            (241, 51),
            (244, 48),
            (244, 39, CYAN),
            (246, 37, CYAN),
            (246, 34, SEAL),
            (241, 33),
            (226, 33),
        ],
        SEAL,
        n=18,
        closed=True,
    )
    drum("emitter_glass", parent, (0, -234, 0), front, 35, 10, CYAN, 3, n=16)
    hot = pbr("Arc white", "ffffff", 0.2, 0.28, 4.22).name
    drum("emitter_center", parent, (0, -239, 0), front, 27, 5, hot, 2, n=18)
    studs("muzzle_bolt", parent, (0, -252, 0), X, Z, 68, 4, 3.8)
    for i in range(6):
        theta = (i + 0.05) * tau / 6
        n = cos(theta) * X + sin(theta) * Z
        panel(
            f"muzzle_cut_{i}",
            parent,
            (0, 0, 0),
            [(-251, 62), (-254, 61), (-254, 75), (-248, 86), (-238, 90), (-212, 90), (-212, 87), (-243, 80)],
            4.8,
            BLACK,
            0,
            u=Y,
            v=n,
            segments=1,
        )

    # The forward optic is seated on a canted trunnion. Its axis and
    # concentric rings stay circular as the receiver sweeps across the chest.
    cant = Matrix.Rotation(angle, 3, Z)
    fulcrum = Vector((0, -0.225, 0))
    for obj in set(bpy.data.objects) - socket_parts:
        obj.location = fulcrum + cant @ (obj.location - fulcrum)
        obj.rotation_euler = cant.to_euler()
    for i in range(4):
        theta = (i + 0.46) * tau / 4
        n = cos(theta) * X + sin(theta) * Z
        box(
            f"receiver_rail_{i}",
            parent,
            n * 81 - Y * 129,
            (22, 88, 13),
            GUN,
            3.4,
            u=n.cross(Y),
            v=n,
            segments=1,
        )

    # The ceramic cowling leaves the charge indicator open along the flank.
    def jacket(name, x0, x1, lo, hi, radius, width, finish):
        sections = []
        for a in np.linspace(lo, hi, 7):
            n = X * cos(radians(a)) + Z * sin(radians(a))
            bevel = min(5, width * 0.4)
            loop = [
                (x0, radius - width),
                (x0, radius - bevel),
                (x0 + bevel, radius),
                (x1 - bevel, radius),
                (x1, radius - bevel),
                (x1, radius - width),
            ]
            sections.append([n * r - Y * y for y, r in loop])
        loft(name, parent, sections, finish, smooth=36)

    jacket("breech_shell", 19, 83, -47, 74, 99, 19, WHITE)
    jacket("breech_inset", 32, 68, -14, 21, 102, 7, AMBER)
    jacket("breech_return", 32, 97, 102, 191, 98, 17, WHITE)
    jacket("charge_socket", 97, 173, -29, 29, 86, 15, BLACK)
    light = pbr("Vent blue", "5bd9f5", 0.12, 0.25, 1.30).name
    for i, depth in enumerate((111, 138, 165)):
        jacket(f"charge_{i}", depth - 3.1, depth + 3.1, -19, 18, 89, 6, light)
    panel(
        "sight",
        parent,
        (0, -132, 90),
        [(-50, -16), (-47, 1), (24, 17), (55, 6), (62, -12)],
        72,
        DARK,
        4.0,
        u=Y,
        segments=1,
    )
    panel(
        "sight_trim",
        parent,
        (0, -138, 94),
        [(-43, -7), (-40, 2), (22, 15), (39, 7), (48, -7)],
        50,
        GUN,
        3,
        u=Y,
        segments=1,
    )
    box(
        "sight_marker",
        parent,
        (0, -138, 104),
        (31, 71, 7),
        ORANGE,
        1.8,
        v=Vector((0, -0.17, 1)).normalized(),
        segments=1,
    )
    mount(node, "Palm.R", frame)


def grid():
    # Packed RGBA stores a real repeating hexagonal lattice on the shield surface.
    y, x = np.mgrid[-273:273:1024j, -192:192:512j]

    def distance(dx, dy):
        a = abs((x + dx + 24) % 48 - 24)
        b = abs((y + dy + 24 * 3**0.5) % (48 * 3**0.5) - 24 * 3**0.5)
        return np.maximum(a, 0.5 * a + 3**0.5 * 0.5 * b)

    cell = np.minimum(distance(0, 0), distance(24, 24 * 3**0.5))
    line = np.clip((cell - 22.95) / 1.00, 0, 1)
    tint = np.clip(0.15 + 0.65 * (1 - (x / 190) ** 2) + 0.18 * np.cos(y * 0.038), 0, 1)
    one = np.ones_like(tint)
    film = np.stack((one * 0.025, 0.134 + 0.055 * tint, 0.203 + 0.071 * tint, 0.174 + 0.124 * tint), 2)
    light = np.stack((one * 0.125, one * 0.66, one * 0.87, line * 0.52), 2)
    return (
        coating("Hex field", (0.025, 0.16, 0.28), 0.41, film),
        coating("Hex light", (0.14, 0.74, 1), 1.75, light),
    )


def barrier():
    parent = "Barrier"
    node = socket(parent)
    grip = grip_frame("L")
    axes = (
        Matrix.Rotation(radians(27), 3, Z)
        @ Matrix.Rotation(radians(-16), 3, Y)
        @ Matrix.Rotation(radians(17), 3, X)
    )
    frame = transform(grip.translation * 1000, axes)
    socket_shell("barrier", parent, grip, frame)
    turned(
        "field_hub",
        parent,
        (0, -70.81, 0),
        Y,
        [(-37, 45), (-32, 53), (-20, 53), (-15, 49), (31, 49), (36, 44)],
        GUN,
        n=12,
    )
    for i, z in enumerate((-26, 11)):
        knuckle = [(-91, -13), (-95, -3), (-91, 13), (-72, 18), (-49, 16), (-30, -10), (-45, -17)]
        panel(f"barrier_finger_{i}", parent, (-42, 0, z), knuckle, 37, GUN, 4, u=Y)
        panel(
            f"barrier_pad_{i}",
            parent,
            (-61, 0, z),
            [(-85, -8), (-87, 7), (-77, 12), (-50, 10), (-45, -7), (-63, -13)],
            6,
            DARK,
            2,
            u=Y,
        )
    panel(
        "barrier_thumb",
        parent,
        (-28, 0, 0),
        [(-91, 23), (-92, 47), (-71, 64), (-40, 71), (-16, 52), (-35, 27)],
        56,
        WHITE,
        4,
        u=Y,
    )
    # A shallow, wraparound projection. Glazing follows the rim at the ends too.
    outline = [(122, 306), (176, 236), (191, 131), (179, -66), (133, -179), (58, -297), (10, -320)]

    def glass(x, z, dy):
        return Vector((x, -113 + 0.00097 * x * x + dy, z))

    field, trace = grid()
    for name, front, back, finish in [("shield", -2, 2, field), ("shield_lattice", -3.22, -2.36, trace)]:
        # Match the diagonal on both faces of each curved pane. Independent
        # quad triangulation can cut across the sub-millimeter trace layer.
        columns = 8
        points = [
            glass(x, z, offset)
            for offset in (front, back)
            for width, z in outline
            for x in np.linspace(-width, width, columns)
        ]
        count = len(points) // 2
        faces = []
        for i in range(len(outline) - 1):
            for j in range(columns - 1):
                a = i * columns + j
                b = a + columns
                for indices in [(a, b, b + 1), (a, b + 1, a + 1)]:
                    faces.extend((indices, tuple(count + k for k in reversed(indices))))
        rim = [
            *range(columns),
            *range(2 * columns - 1, count, columns),
            *range(count - 2, count - columns - 1, -1),
            *range(count - 2 * columns, 0, -columns),
        ]
        for a, b in zip(rim, rim[1:] + rim[:1]):
            faces.append((a, b, b + count, a + count))
        part(name, parent, points, faces, finish, smooth=24)
        project(bpy.data.objects[name], lambda p: (p.x / 402 + 0.5, (p.z + 12) / 672 + 0.5))
    side = [(x, 306) for x in (0, 41, 82)] + outline + [(0, -320)]
    border = side + [(-x, z) for x, z in reversed(side[1:-1])]
    ice = pbr("Ice edge", "bcfeff", 0.17, 0.23, 7.8).name
    for name, size, width, depth, mat in [
        ("shield_edge", 1.005, 0.021, 7, ice),
        ("shield_trace", 0.967, 0.007, 6, CYAN),
    ]:
        loops = [
            [glass(f * x, f * z, d) for x, z in border]
            for f, d in [
                (size, -depth * 0.5),
                (size, depth * 0.5),
                (size - width, depth * 0.5),
                (size - width, -depth * 0.5),
            ]
        ]
        loft(name, parent, loops, mat, closed=True, smooth=24)
    # Each clip follows its own edge tangent, including the curvature in depth.
    for i, (side, span, fac, width, length) in enumerate(
        [
            (-1, 2, 0.42, 36, 82),
            (-1, 3, 0.6, 23, 61),
            (1, 1, 0.41, 12, 48),
            (1, 2, 0.7, 16, 71),
            (1, 3, 0.84, 15, 58),
        ]
    ):
        a, b = outline[span : span + 2]
        x = side * (a[0] * (1 - fac) + b[0] * fac)
        z = a[1] * (1 - fac) + b[1] * fac
        dx = Vector((1, 0.00194 * x, 0))
        v = (dx * (side * (a[0] - b[0])) + Z * (a[1] - b[1])).normalized()
        u = (dx - v * dx.dot(v)).normalized()
        center = glass(x, z, 0)
        box(f"rim_clip_{i}", parent, center, (width, 14, length), GUN, 2.4, u=u, v=v, segments=1)
        box(
            f"rim_amber_{i}",
            parent,
            center + u.cross(v) * 7.5,
            (width * 0.85 if i == 0 else width * 0.46, 5.5, length * 0.89),
            ORANGE if i == 0 else AMBER,
            1.6,
            u=u,
            v=v,
            segments=1,
        )
    mount(node, "Palm.L", frame)


def combat():
    cannon()
    barrier()
