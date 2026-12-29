"""Fault injection for the offline cliff visibility and transition gates."""
from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from check_meshlets import compare, counters, equal_depth_ties, transition


class Meshlets(unittest.TestCase):
    def test_occluded_rock_behind_rock_is_still_a_hole(self):
        labels = np.array([0, 6, 6])
        z = np.array([0., 4., 7.])
        compare(labels, z, labels, z)
        with self.assertRaisesRegex(RuntimeError, "Missing visibility"):
            compare(labels, np.array([0., 4.001, 7.]), labels, z)
        with self.assertRaisesRegex(RuntimeError, "Missing visibility"):
            compare(np.array([0, 0, 6]), np.array([0., 0., 7.]), labels, z)
        with self.assertRaisesRegex(RuntimeError, "ID or depth"):
            compare(np.array([0, 1, 6]), z, labels, z)

    def test_d32_tie_requires_different_instances(self):
        a = np.array([1, 10, 0])
        self.assertEqual(equal_depth_ties(a, np.array([5, 10, 0])), 0)
        self.assertEqual(equal_depth_ties(a, np.array([5, 17, 0])), 1)
        with self.assertRaisesRegex(RuntimeError, "LOD changed"):
            equal_depth_ties(a, np.array([5, 9, 0]))

    def test_recovered_is_counted_once(self):
        row = dict(candidates=26, lod_rejected=6, lod0=10, lod1=8, lod2=2, transitions=7,
                   visible=12, deferred=5, recovered=2, frustum=4, cone=1,
                   source_triangles=5_000_000, triangles=1200)
        self.assertEqual(counters(row), 20)
        for key, value in (("visible", 14), ("recovered", 6), ("source_triangles", 4_999_999),
                           ("lod2", 0), ("triangles", 1489), ("transitions", -1)):
            with self.assertRaises(RuntimeError):
                counters({**row, key: value})

    def test_single_frame_pop_or_inactive_lod(self):
        fractions = np.linspace(0, 1, 48)
        changes = np.ones(47)
        transition(fractions, changes)
        for broken in (np.round(fractions), np.zeros(48), np.ones(48), fractions[::-1]):
            with self.assertRaisesRegex(RuntimeError, "Abrupt LOD"):
                transition(broken, changes)
        changes[23] = 45
        with self.assertRaisesRegex(RuntimeError, "Abrupt LOD"):
            transition(fractions, changes)
