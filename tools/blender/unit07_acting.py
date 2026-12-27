"""Timed character beats for the three actions, in local joint degrees at 24 fps."""

from itertools import pairwise
from math import radians

import bpy


def play(joint, poses):
    obj = bpy.data.objects[joint]
    for frame, *angles in poses:
        if len(angles) == 1:
            angles += [0, 0]
        obj.rotation_euler = tuple(map(radians, angles))
        obj.keyframe_insert(data_path="rotation_euler", frame=frame)


def guard():
    # The head leads the turn. Wrists stay clear while the greaves and collar
    # are in flight. Drop the shoulders on the last click, then raise the shield.
    play(
        "Head",
        [
            (1, -3, -5, 9),
            (5, -7, -3, 14),
            (11, 6, 6, -6),
            (17, 8, 7, -10),
            (22, 4, 4, -7),
            (28, -5, -5, 9),
            (32, -4, -1, 6),
            (36, 8, 3, -4),
            (40, 2.2, 3.1, 0.9),
            (47, 1.3, 6.8, 5.3),
            (52, 1, 6.4, 4.5),
            (56, -0.3, 3.4, -0.8),
            (59, 4.7, 5.6, 1.3),
            (64, -0.6, 6.4, 2.5),
            (69, 1.4, 5.4, 3.5),
            (71, -1.3, 2.4, -0.8),
            (75, 4.7, 4.6, 1.3),
            (82, 0.8, 4.7, 5.1),
            (87, -1.7, -2.9, 13.6),
            (92, 1.4, -0.4, 7.5),
            (96, 2.5, 0.5, 2.9),
        ],
    )
    play(
        "Antenna",
        [
            (1, 5),
            (7, 15),
            (14, -13),
            (19, 5),
            (23, -4),
            (31, 12),
            (37, -21),
            (41, 12),
            (46, -8),
            (49, -12),
            (55, -6),
            (58, 14),
            (61, -11),
            (65, 3),
            (70, 2),
            (72, 14),
            (76, -12),
            (81, 4),
            (88, 12),
            (93, -7),
            (96, 0),
        ],
    )
    play(
        "Chest",
        [
            (1, 2, -2, -18),
            (7, 1, -3, -16),
            (16, 4, 1, -21),
            (23, 3, 0, -20),
            (31, 1, 0, -12),
            (36, 5, 2, -8),
            (42, 2, 0.3, 0.9),
            (50, 1.7, 0.7, 5.4),
            (55, 1.7, 0.7, 5.4),
            (57, -2.3, -0.7, 8.8),
            (62, 1.7, -0.3, 4.4),
            (69, 1.7, 0.7, 5.4),
            (71, -2.3, -0.7, 8.8),
            (75, 1.7, 0.7, 3.4),
            (85, 0.9, 2.3, 7.2),
            (91, 0, -1, -0.1),
            (96, 3, 1.3, 2.2),
        ],
    )
    play(
        "Boom.R",
        [
            (1, -16, 24, 0),
            (7, -16, 26, 0),
            (14, -19, 24, 0),
            (24, -20, 24, 0),
            (32, -22, 23, 0),
            (37, -15.9, 22.8, 0),
            (44, -19.1, 18.7, 0),
            (51, -21.6, 13.2, 0),
            (55, -20.6, 13.2, 0),
            (57, -16.2, 15.3, 0),
            (62, -22.1, 13.7, 0),
            (69, -23.8, 16.3, 0),
            (71, -19.8, 17.8, 0),
            (76, -24.8, 16.3, 0),
            (82, -23.8, 16.6, 0),
            (91, -20.1, 17.3, 0),
            (96, -22.4, 16.8, 0),
        ],
    )
    play(
        "Boom.L",
        [
            (1, -10, -20, 0),
            (9, -14, -22, 0),
            (17, -19, -24, 0),
            (26, -21, -23, 0),
            (31, -24, -23, 0),
            (37, -13.8, -20.6, 0),
            (44, -19.7, -13.1, 0),
            (51, -21.4, -8, 0),
            (57, -19.1, -9.5, 0),
            (66, -21.4, -8, 0),
            (71, -20.1, -9.5, 0),
            (80, -21.8, -7.8, 0),
            (90, -17.1, -11.9, 0),
            (96, -20.8, -11.1, 0),
        ],
    )
    play(
        "Elbow.R",
        [
            (1, -33),
            (6, -37),
            (13, -43),
            (19, -40),
            (25, -42),
            (32, -43),
            (38, -32.3),
            (44, -34.7),
            (51, -38.7),
            (55, -38.7),
            (56, -44.4),
            (58, -43.4),
            (62, -36.1),
            (65, -36.1),
            (69, -34.9),
            (70, -43.2),
            (72, -42.1),
            (76, -31.9),
            (80, -34.8),
            (85, -31),
            (92, -25.6),
            (96, -29.5),
        ],
    )
    play(
        "Elbow.L",
        [
            (1, -41),
            (8, -43),
            (16, -43),
            (22, -41),
            (30, -43),
            (37, -39),
            (43, -38.5),
            (49, -34.3),
            (56, -35.1),
            (61, -33.3),
            (67, -39),
            (71, -40.6),
            (75, -34.8),
            (81, -33),
            (88, -38.5),
            (96, -39.2),
        ],
    )
    play(
        "Palm.R",
        [
            (1, -20, 0, -12),
            (10, -12, 0, -8),
            (22, -13, 0, -20),
            (31, -16, 0, -9),
            (38, -20.6, 0, -9),
            (46, -30.3, 0, -22.6),
            (53, -35.8, 0, -26.2),
            (56, -36.1, 0, -26.7),
            (62, -34.5, 0, -25.6),
            (69, -35.5, 0, -28.6),
            (70, -37.1, 0, -27.7),
            (76, -33.5, 0, -27.6),
            (86, -30.1, 0, -20.9),
            (96, -21.4, 0, -7.4),
        ],
    )
    play(
        "Palm.L",
        [
            (1, -14, 0, 1),
            (15, -7, 0, -11),
            (28, -8, 0, 10),
            (36, -16, 0, 5),
            (42, -9.8, 0, -2),
            (50, -23.2, 0, -4.3),
            (59, -25.2, 0, -3.3),
            (66, -24.2, 0, -0.3),
            (70, -19.7, 0, -7.4),
            (74, -23.2, 0, -3.3),
            (84, -20.5, 0, -8),
            (96, -12.5, 0, 1),
        ],
    )


def display(combat):
    """Three symmetric LED banks shutter each rigid capsule down to a slit.
    A second, slanted bank on the same display lights up when the casque seats.
    """
    from mathutils import Vector
    from unit07_mesh import CYAN, loft

    bands = [CYAN]
    for name in ("Iris near", "Iris middle", "Iris tips", "Focus"):
        if name == "Focus" and not combat:
            continue
        pigment = bpy.data.materials[CYAN].copy()
        pigment.name = name
        bands.append(name)
    half = [(2.6, 11.3), (9, 11.3), (17, 11.3), (21.3, 10.45), (25, 8), (27.5, 4.35), (28.2, 1.05)]
    rows = [(-z, x) for z, x in half[::-1]] + half
    for side, sign in (("L", 1), ("R", -1)):
        origin = Vector((sign * 45, -187.6, 748))

        def pixel(x, z, depth, sign=sign, origin=origin):
            y = sign * 0.167 * x + z * z * 0.0038 + x * x * 0.0023 + depth
            return origin + Vector((x, y, z))

        loops = [[pixel(x, z, d) for x, d in [(-w, -1.69), (w, -1.69), (w, 2.4), (-w, 2.4)]] for z, w in rows]
        loft("eye." + side, "Head", loops, lambda i, j: bands[min(3, abs(i - 6))], smooth=38, origin=origin)
        if combat:
            loops = []
            for pos, rad in [(-22, 1), (-19, 4.6), (-11, 6.1), (0, 6.8), (15, 5.9), (23, 4.7), (25, 2.2)]:
                # The eyes slope up toward the outside of the visor.
                loops.append(
                    [
                        pixel(sign * pos, pos * 0.36 + z - 2, d)
                        for z, d in [(-rad, -3.3), (rad, -3.3), (rad, -2.5), (-rad, -2.5)]
                    ]
                )
            loft("focus." + side, "Head", loops, "Focus", origin=origin, smooth=38)
            bpy.data.objects["focus." + side]["effect"] = "display"


def expression(mode):
    from unit07_assembly import key_value, opacity

    blinks = {"combat": [9], "flight": [13, 63], "terraforming": [17, 47, 78]}
    for i, name in enumerate(("Iris tips", "Iris middle", "Iris near")):
        slot = opacity(bpy.data.materials[name])
        beats = [(1, 1)]
        for f in blinks[mode]:
            beats.extend(
                [(f - 2 + i * 0.55, 1), (f - 1 + i * 0.5, 0), (f + 1 - i * 0.45, 0), (f + 3 - i * 0.55, 1)]
            )
        if mode == "combat":
            beats.extend([(31 + i, 1), (32 + i, 0)])
        key_value(slot, beats + [(96, beats[-1][1])])
    if mode == "combat":
        key_value(opacity(bpy.data.materials["Cyan"]), [(1, 1), (34, 1), (35, 0), (96, 0)])
        intention = bpy.data.materials["Focus"]
        key_value(opacity(intention), [(1, 0), (35, 0), (36, 1), (96, 1)])
        intensity = intention.node_tree.nodes["Principled BSDF"].inputs["Emission Strength"]
        key_value(
            intensity,
            [
                (1, 2.1),
                (35, 2.1),
                (37, 5.6),
                (42, 2.1),
                (54, 2.1),
                (57, 3.8),
                (61, 2.1),
                (68, 2.1),
                (71, 4.1),
                (75, 2.1),
                (96, 2.1),
            ],
        )


def beat(samples, frame):
    """Ease into each anticipation, impact and settle without running past a stop."""
    for left, right in pairwise(samples):
        if frame <= right[0]:
            t = (frame - left[0]) / (right[0] - left[0])
            return left[1].lerp(right[1], t * t * (3 - 2 * t))
    raise ValueError(f"No pose for frame {frame}")


def brace():
    """Solve both three-link chains for fixed boot centers AND fixed sole normals.

    The knee follows from the hip-to-ankle distance by the cosine rule. Work
    back from the fixed foot. An ankle X rotation matches the Y coordinate,
    then a Y rotation aligns the remaining XZ components. The hip absorbs
    the residual orientation. Only the original rigid joints are keyed.
    """
    from math import acos, asin, atan2, hypot

    from mathutils import Matrix, Vector

    objects = bpy.data.objects
    pelvis = objects["Pelvis"].rotation_euler.to_matrix()
    # Lateral load, fore-aft travel and height above the braced pose, in mm.
    keys = [
        (1, -7, 0, 20),
        (7, -12, -5, 32),
        (16, -5, 0, 14),
        (21, -8, 0, 19),
        (25, -1, 2, 7),
        (31, -7, 0, 17),
        (36, 0, 0, 0),
        (41, -4, 2, 11),
        (47, 2, -3, 10),
        (54, 7, -2, 8),
        (59, -4, 5, 13),
        (63, 2, 1, 5),
        (67, 10, -5, 12),
        (70, 11, -3, 10),
        (73, 6, 4, 9),
        (76, 0, 7, 17),
        (81, -3, 0, 3),
        (86, 3, 1, 5),
        (92, -5, 2, 14),
        (96, -3, 2, 10),
    ]
    shifts = [(f, Vector((x, y, z))) for f, x, y, z in keys]
    ankles = {s: objects["Ankle." + s].matrix_world.copy() for s in "LR"}
    root = objects["Root"]
    rest = root.location.copy()
    poses = []
    for frame in range(1, 97):
        movement = beat(shifts, frame)
        root.location = rest + movement / 1000
        pose = {root.name: root.location.copy()}
        poses.append(pose)
        for side, plant in ankles.items():
            hip, knee, ankle = (objects[joint + "." + side] for joint in ("Hip", "Knee", "Ankle"))
            orientation = plant.to_3x3()
            origin = root.location + objects["Pelvis"].location + pelvis @ hip.location
            v = orientation.transposed() @ ((plant.translation - origin) * 1000)
            a, b = knee.location * 1000, ankle.location * 1000
            c = a.y * b.y + a.z * b.z
            s = a.z * b.y - a.y * b.z
            theta = atan2(s, c) + acos(
                (v.length_squared - a.length_squared - b.length_squared - 2 * a.x * b.x) / (2 * hypot(c, s))
            )
            hinge = Matrix.Rotation(theta, 3, "X")
            target = hinge.transposed() @ a + b
            pitch = asin(target.y / hypot(v.y, v.z)) - atan2(v.y, -v.z)
            swung = Matrix.Rotation(pitch, 3, "X") @ v
            roll = atan2(target.x * swung.z - target.z * swung.x, target.x * swung.x + target.z * swung.z)
            ankle.rotation_euler = (pitch, roll, 0)
            knee.rotation_euler = (theta, 0, 0)
            hip.rotation_euler = (
                pelvis.transposed()
                @ orientation
                @ ankle.rotation_euler.to_matrix().transposed()
                @ hinge.transposed()
            ).to_euler("XYZ")
            for joint in (hip, knee, ankle):
                joint.keyframe_insert(data_path="rotation_euler", frame=frame)
                pose[joint.name] = joint.rotation_euler.to_quaternion()
    compensate_chord(poses)


def compensate_chord(poses):
    """Correct the tiny sag between exact foot plants under joint SLERP.

    Estimate the chord error from the sole at half time. The verifier then
    bounds the complete continuous interval independently of this estimate.
    """
    from mathutils import Matrix

    nodes = bpy.data.objects
    root = nodes["Root"]
    corners = {}
    for side in "LR":
        corners[side] = []
        for piece in ("fore", "heel"):
            part = nodes[f"sole_{piece}.{side}"]
            corners[side].extend(part.matrix_basis @ v.co for v in part.data.vertices)
    offsets = [0.0] * len(poses)
    for i, (a, b) in enumerate(pairwise(poses)):
        center = a["Root"].lerp(b["Root"], 0.5)
        for side in "LR":
            transform = Matrix.Translation(center) @ nodes["Pelvis"].matrix_basis
            for key in ("Hip.", "Knee.", "Ankle."):
                name = key + side
                mid = a[name].slerp(b[name], 0.5)
                transform = transform @ Matrix.Translation(nodes[name].location) @ mid.to_matrix().to_4x4()
            correction = 0.00000435 - min((transform @ point).z for point in corners[side])
            for f in (i, i + 1):
                offsets[f] = max(offsets[f], correction)
    for frame, (pose, offset) in enumerate(zip(poses, offsets), 1):
        root.location = pose["Root"]
        root.location.z += offset
        root.keyframe_insert(data_path="location", frame=frame)


def fly():
    """Brake the forward dash with both palms, then drift back into hover.

    The flight path is sampled in mm. At each key the resultant of the two
    nozzles must point along acceleration minus gravity. Equal, opposite
    lateral deflections preserve the balance even as the wrists turn.
    """
    from math import atan, atan2, cos, pi, tan

    from mathutils import Matrix, Vector

    objects = bpy.data.objects
    levels = [(f, Vector((0, 0, z))) for f, z in ((1, 220), (24, 246), (48, 220), (72, 202), (96, 220))]
    body = [
        (f, Vector((lean, yaw, spread)))
        for f, lean, yaw, spread in [
            (1, 3, 28, 18),
            (9, 2, 24, 17),
            (17, 9, 29, 19),
            (25, 12, 35, 20),
            (31, 8, 36, 23),
            (44, 4, 30, 19),
            (56, 7, 23, 17),
            (65, 8, 20, 22),
            (76, 2, 27, 22),
            (88, 5, 32, 20),
            (96, 3, 28, 18),
        ]
    ]
    gesture = [
        (f, Vector((swing, twist, 0)))
        for f, swing, twist in [
            (1, 2, 42),
            (11, 4, 32),
            (17, 3, 33),
            (25, -4, 46),
            (33, 0, 41),
            (45, 4, 36),
            (55, 6, 42),
            (67, 4, 26),
            (76, 6, 19),
            (85, 3, 36),
            (96, 2, 42),
        ]
    ]

    def impulse(f, center, width):
        return cos(min(1, abs(f - center) / width) * pi / 2) ** 4

    def position(frame):
        if frame < 1:
            frame += 95
        if frame > 96:
            frame -= 95
        p = beat(levels, frame)
        p.y = -188 * impulse(frame, 25, 18) + 73 * impulse(frame, 64, 17)
        return p

    for frame in range(1, 97):
        p = position(frame)
        a = (position(frame - 1) + position(frame + 1) - 2 * p) * 24**2
        lean, yaw, spread = map(radians, beat(body, frame))
        swing, twist, _ = map(radians, beat(gesture, frame))
        pitch = atan2(-a.y, 9810 + a.z)
        elbow = atan(tan(pitch - lean) * cos(spread)) - swing
        root = objects["Root"]
        root.location = p / 1000
        root.keyframe_insert(data_path="location", frame=frame)
        pelvis = Matrix.Rotation(lean * 0.53, 3, "X") @ Matrix.Rotation(yaw, 3, "Z")
        chest = Matrix.Rotation(-yaw, 3, "Z") @ Matrix.Rotation(lean * 0.47, 3, "X")
        joints = {"Pelvis": pelvis.to_euler("XYZ"), "Chest": chest.to_euler("XYZ")}
        for sign, side in ((1, ".L"), (-1, ".R")):
            joints["Boom" + side] = (swing, -sign * spread, 0)
            joints["Elbow" + side] = (elbow, 0, 0)
            joints["Palm" + side] = (0, 0, sign * twist)
        for name, value in joints.items():
            obj = objects[name]
            obj.rotation_euler = value
            obj.keyframe_insert(data_path="rotation_euler", frame=frame)
    play(
        "Head",
        [
            (1, -5, -5, 6),
            (8, 1, 1, -1),
            (15, -5, 4, -8),
            (23, -6, -5, 2),
            (30, -5, -9, 11),
            (39, -6, -3, 8),
            (50, -2, 4, 1),
            (57, 1, 6, -6),
            (64, -5, 2, -9),
            (72, -1, -5, 4),
            (77, 3, -4, 7),
            (84, -5, -7, 11),
            (96, -5, -5, 6),
        ],
    )
    play(
        "Antenna",
        [
            (1, 9),
            (9, -9),
            (20, -19),
            (27, 19),
            (34, -9),
            (45, 12),
            (56, -12),
            (68, -19),
            (74, 13),
            (79, 19),
            (86, 1),
            (90, 13),
            (96, 9),
        ],
    )
    play(
        "Hip.L",
        [
            (1, 17, -5, 0),
            (12, 9, -7, 0),
            (21, 26, -6, 3),
            (29, 21, -4, 1),
            (40, 9, -5, 0),
            (56, 19, -6, 3),
            (70, 23, -7, 1),
            (84, 13, -5, 0),
            (96, 17, -5, 0),
        ],
    )
    play(
        "Hip.R",
        [
            (1, 8, 5, 0),
            (12, 17, 7, 0),
            (23, 11, 5, -3),
            (31, 8, 4, -1),
            (44, 15, 7, 0),
            (58, 17, 6, -1),
            (68, 12, 4, -3),
            (81, 12, 6, 0),
            (96, 8, 5, 0),
        ],
    )
    play("Knee.L", [(1, 49), (13, 42), (22, 59), (31, 54), (44, 40), (56, 50), (72, 59), (85, 42), (96, 49)])
    play("Knee.R", [(1, 37), (14, 51), (25, 33), (34, 31), (47, 50), (58, 46), (71, 36), (83, 48), (96, 37)])
    play("Ankle.L", [(1, -6), (15, 0), (24, -7), (33, -6), (45, 1), (59, -8), (74, -7), (85, 0), (96, -6)])
    play("Ankle.R", [(1, -6), (15, -8), (28, 1), (35, -4), (47, -8), (60, -6), (74, 0), (86, -7), (96, -6)])


def plant():
    """Track the outlet, brace during discharge and inspect the deposit."""
    load = [(1, -2, 1, 7), (9, -3, 2, 9), (16, 1, 1, -2), (21, -1, -1, -1), (25, 0, 0, 0)]
    play(
        "Chest",
        load
        + [(46, 0, 0, 0), (53, -6, 3, -7), (63, -2, 0, -2), (72, 3, -2, 2), (83, -4, 2, 7), (96, -2, 1, 4)],
    )
    # The queue follows the same motion up to the shot. Leave it in world
    # space once the last grain has come to rest, even when the tool tilts.
    play("Discharge", load + [(96, 0, 0, 0)])
    play(
        "Head",
        [
            (1, -2, -2, 3),
            (7, -4, -4, 6),
            (15, 6, 6, -9),
            (21, 4, 4, -13),
            (27, 7, 5, -11),
            (31, 3, 7, -9),
            (35, 6, 6, -12),
            (41, 5, 5, -10),
            (45, 7, 4, -12),
            (52, -2, -3, -5),
            (58, 6, 4, -9),
            (67, 9, 7, -13),
            (75, 5, 7, -9),
            (82, -4, -6, 4),
            (86, -1, -4, 8),
            (90, 5, -3, 6),
            (96, -3, -1, 5),
        ],
    )
    play(
        "Antenna",
        [
            (1, 8),
            (10, -9),
            (18, 14),
            (24, -6),
            (28, -16),
            (32, 13),
            (36, -7),
            (40, 9),
            (44, -8),
            (48, 4),
            (54, 14),
            (60, -15),
            (67, 6),
            (73, -5),
            (81, 14),
            (87, -12),
            (92, 9),
            (96, 1),
        ],
    )
