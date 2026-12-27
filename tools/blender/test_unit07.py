"""Regression cases mutate copies of the shipped binary, never the source scene."""

import json
import struct
import tempfile
import unittest
from pathlib import Path

import numpy as np
from unit07_intervals import PartMotion, certify_pair, fraction
from verify_unit07 import (
    DEFAULT,
    GLB,
    SPEC,
    check_axes,
    clearance,
    floor_bound,
    journal_fit,
    pivots,
    verify,
)


class ExportTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.file = Path(folder.name) / "unit-07.glb"
        source = GLB(DEFAULT)
        self.doc = source.doc
        self.binary = bytearray(source.binary)
        self.by_name = dict(zip(source.names, self.doc["nodes"]))
        self.joints = pivots(json.loads(SPEC.read_text()))

    def write(self):
        header = json.dumps(self.doc).encode()
        header += b" " * (-len(header) % 4)
        blob = struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(self.binary), len(header), b"JSON")
        self.file.write_bytes(blob + header + struct.pack("<I4s", len(self.binary), b"BIN\0") + self.binary)
        return GLB(self.file)

    def test_delivery(self):
        result = verify(DEFAULT)
        self.assertEqual(result["total_pivots"], 23)
        self.assertGreater(result["motion"]["continuous_cuff_mm"], 0)
        self.assertGreaterEqual(result["motion"]["journal_depth_mm"], 6)
        self.assertGreater(result["motion"]["journal_gap_mm"], 0.6)

    def test_journal_requires_engagement(self):
        # A centered but axially disconnected shaft must not pass.
        self.by_name["bearing_outer.L"]["translation"][2] -= 0.0075
        with self.assertRaisesRegex(ValueError, "insufficient shaft engagement"):
            journal_fit(self.write())

    def test_bearing_cap_cuts_through_axis(self):
        asset = GLB(DEFAULT)
        part = "bearing_inner.R"
        points = asset.points[part]
        # All three vertices remain outside the cylinder but the face crosses its center.
        face = np.argmax(points[:, [0, 2]] @ np.array([[1, 0], [-1, 1], [-1, -1]]).T, axis=0)
        asset.faces[part][0] = face
        with self.assertRaisesRegex(ValueError, "blocked bearing bore"):
            journal_fit(asset)

    def test_half_turn_on_locked_axis(self):
        flip = np.diag([-1.0, -1.0, 1.0])[None]
        for name in ("Knee.L", "Boom.R", "Antenna"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "locked"):
                check_axes(name, flip, self.joints[name][2])

    def test_subframe_floor_crossing(self):
        asset = GLB(DEFAULT)
        rotations = asset.motion(self.joints)
        lift = rotations.pop("Root")
        # A rigid heel sweeps down between samples even with both endpoints clear.
        asset.points = {"sole_heel.L": np.array([[0, 0, -70.0]])}
        asset.offset["sole_heel.L"] = np.zeros(3)
        r = rotations["Ankle.L"]
        r[:] = np.eye(3)
        for frame, angle in enumerate([-0.4, 0.4]):
            c, s = np.cos(angle), np.sin(angle)
            r[frame] = [[1, 0, 0], [0, c, -s], [0, s, c]]
            self.assertGreater(67 - 70 * c, 0)
        r[2:] = r[1]
        with self.assertRaisesRegex(ValueError, "floor not certified after frame 1$"):
            floor_bound(asset, rotations, {"Root": lift})

    def test_right_pivot_drift(self):
        self.by_name["Palm.R"]["translation"][0] += 0.0011
        with self.assertRaisesRegex(ValueError, "Palm.R: pivot error"):
            self.write().bind(self.joints)

    def test_reparent(self):
        jaw = self.doc["nodes"].index(self.by_name["JawInner.L"])
        self.by_name["Palm.L"]["children"].remove(jaw)
        self.by_name["Elbow.L"]["children"].append(jaw)
        with self.assertRaisesRegex(ValueError, "wrong parent"):
            self.write().bind(self.joints)

    def test_skin(self):
        self.by_name["head_shell"]["skin"] = 0
        with self.assertRaisesRegex(ValueError, "non-rigid"):
            self.write()

    def test_bad_up_axis(self):
        xyz = self.by_name["Chest"]["translation"]
        xyz[1], xyz[2] = xyz[2], xyz[1]
        with self.assertRaisesRegex(ValueError, "Chest: pivot error"):
            self.write().bind(self.joints)

    def test_floating_sole(self):
        for side in "LR":
            self.by_name[f"sole_heel.{side}"]["translation"][1] += 0.003
        with self.assertRaisesRegex(ValueError, "sole contact"):
            self.write().bind(self.joints)

    def test_missing_uv(self):
        mesh = self.doc["meshes"][self.by_name["head_shell"]["mesh"]]
        del mesh["primitives"][0]["attributes"]["TEXCOORD_0"]
        with self.assertRaisesRegex(ValueError, "missing UVs"):
            self.write()

    def test_reversed_normals(self):
        mesh = self.doc["meshes"][self.by_name["visor"]["mesh"]]
        index = self.doc["accessors"][mesh["primitives"][0]["attributes"]["NORMAL"]]
        view = self.doc["bufferViews"][index["bufferView"]]
        start = view.get("byteOffset", 0) + index.get("byteOffset", 0)
        for offset in (3, 7, 11):
            self.binary[start + offset] ^= 128
        with self.assertRaisesRegex(ValueError, "reversed normal"):
            self.write()

    def test_degenerate(self):
        mesh = self.doc["meshes"][self.by_name["visor"]["mesh"]]
        index = self.doc["accessors"][mesh["primitives"][0]["indices"]]
        view = self.doc["bufferViews"][index["bufferView"]]
        start = view.get("byteOffset", 0) + index.get("byteOffset", 0)
        width = {5121: 1, 5123: 2, 5125: 4}[index["componentType"]]
        self.binary[start : start + width] = self.binary[start + width : start + 2 * width]
        with self.assertRaisesRegex(ValueError, "degenerate triangle"):
            self.write()

    def test_reversed_thrust(self):
        clip = self.doc["animations"][0]
        node = self.doc["nodes"].index(self.by_name["JawOuter.R"])
        channel = next(c for c in clip["channels"] if c["target"].get("node") == node)
        q = self.doc["accessors"][clip["samplers"][channel["sampler"]]["output"]]
        view = self.doc["bufferViews"][q["bufferView"]]
        start = view.get("byteOffset", 0) + q.get("byteOffset", 0) + 55 * 16 + 8
        self.binary[start + 3] ^= 128
        with self.assertRaisesRegex(ValueError, "signed GRIP"):
            self.write().motion(self.joints)

    def test_jaw_hits_cuff_during_fold(self):
        # Move the blade rearward in engine Y (negative glTF Z) into the cuff.
        self.by_name["claw_outer.L"]["translation"][2] -= 0.04
        with self.assertRaisesRegex(ValueError, "claw_outer.L vs cuff.L"):
            clearance(self.write())

    def test_intermediate_cuff_contact(self):
        # Collapse the outer jaw's fold into a single glTF interpolation interval.
        # Put the cuff in the arc of the hook, clear of the two end positions.
        asset = GLB(DEFAULT)
        tracks = asset.motion(self.joints)
        for key, samples in tracks.items():
            if key == "JawOuter.L":
                samples[1:] = samples[55].copy()
            else:
                samples[:] = samples[0].copy()
        asset.offset["cuff.L"] += [180, -79, -89]
        with self.assertRaisesRegex(ValueError, "claw_outer.L vs cuff.L: no separation at degree"):
            clearance(asset)
        with self.assertRaisesRegex(ValueError, "unproven interval after frame 1"):
            clearance(asset, tracks)
        claw = PartMotion(asset, tracks, "Elbow.L", "claw_outer.L")
        cuff = PartMotion(asset, tracks, "Elbow.L", "cuff.L")
        endpoints = np.maximum(claw.box[0] - cuff.box[1], cuff.box[0] - claw.box[1])
        self.assertTrue(np.all(endpoints[:2].max(axis=1) > 5))
        with self.assertRaisesRegex(ValueError, "no interval separation after frame 1"):
            certify_pair(claw, cuff)

    def test_interpolated_jaws(self):
        rotations = GLB(DEFAULT).motion(self.joints)
        for side, sign in (("L", -1), ("R", 1)):
            outer = rotations[f"JawOuter.{side}"]
            start = outer[[0, 35, 55]]
            end = outer[[0, 55, 95]]
            halfway = fraction(start, end, np.full(3, 0.5))
            angles = np.degrees(np.arctan2(halfway[:, 0, 2], halfway[:, 0, 0]))
            np.testing.assert_allclose(angles, sign * np.array([0, 99.5, 73.5]), atol=1e-4)
            np.testing.assert_allclose(halfway @ halfway, start @ end, atol=1e-6)

    def test_tinted_paint(self):
        orange = next(m for m in self.doc["materials"] if m["name"] == "Safety orange")
        orange["pbrMetallicRoughness"]["baseColorFactor"] = [1, 1, 1, 1]
        with self.assertRaisesRegex(ValueError, "orange tint"):
            self.write().materials()

    def test_eccentric_hinge_caps(self):
        for side in "LR":
            self.by_name[f"pin_outer.{side}"]["translation"][1] -= 0.005
        with self.assertRaisesRegex(ValueError, "eccentric hinge detail"):
            self.write().bind(self.joints)

    def test_missing_nozzle_track(self):
        clip = self.doc["animations"][0]
        clip["channels"] = [c for c in clip["channels"] if c["target"]["path"] != "pointer"]
        with self.assertRaisesRegex(ValueError, "missing nozzle animation"):
            self.write().motion(self.joints)

    def test_unrelated_material_animation(self):
        clip = self.doc["animations"][0]
        target = next(c["target"] for c in clip["channels"] if c["target"]["path"] == "pointer")
        target["extensions"]["KHR_animation_pointer"]["pointer"] = "/materials/0/alphaCutoff"
        with self.assertRaisesRegex(ValueError, "light target"):
            self.write().motion(self.joints)

    def test_lit_nozzle_in_grip(self):
        clip = self.doc["animations"][0]
        for channel in clip["channels"]:
            target = channel["target"]
            if target["path"] == "pointer" and target["extensions"]["KHR_animation_pointer"][
                "pointer"
            ].endswith("/emissiveFactor"):
                colors = self.doc["accessors"][clip["samplers"][channel["sampler"]]["output"]]
                view = self.doc["bufferViews"][colors["bufferView"]]
                start = view.get("byteOffset", 0) + colors.get("byteOffset", 0)
                struct.pack_into("<3f", self.binary, start, 0, 0.8, 1)
        with self.assertRaisesRegex(ValueError, "nozzle ignition"):
            self.write().motion(self.joints)


if __name__ == "__main__":
    unittest.main()
