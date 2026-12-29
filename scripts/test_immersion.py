"""Offline negative controls for near-plane classification and field reconstruction."""
import unittest

import numpy as np

from check_dive import H, W, LEVEL, boundary
from check_river_dive import local_head


class Immersion(unittest.TestCase):
    def split(self):
        pose = dict(eye_m=[0., 0., LEVEL], target_m=[0., 1., LEVEL], near_m=.1, vertical_fov_deg=90)
        return dict(camera_pose=pose, water_level_m=LEVEL, wet_per_row=[0]*(H//2)+[W]*(H//2),
                    submerged_pixels=0, guarded_pixels=W*H, accepted_pixels=0)

    def test_partial_row_and_double_boundary(self):
        row = self.split()
        self.assertEqual(boundary(row), (False, True, H//2, 0))
        for value in (1, W):
            row["wet_per_row"][12] = value
            with self.assertRaisesRegex(RuntimeError, "Broken or doubled"):
                boundary(row)

    def test_leaked_history_missing_guard_and_wrong_medium(self):
        for key, value in (("accepted_pixels", 1), ("guarded_pixels", 0), ("submerged_pixels", W*H)):
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                boundary({**self.split(), key: value})

    def test_submerged_near_plane(self):
        row = self.split()
        row["camera_pose"].update(eye_m=[0., 0., LEVEL-.05], target_m=[0., 1., LEVEL-.05])
        row.update(wet_per_row=[0]*(H//4)+[W]*(3*H//4), submerged_pixels=W*H)
        under, guard, edge, error = boundary(row)
        self.assertTrue(under and guard)
        self.assertEqual(edge, H//4)
        self.assertAlmostEqual(error, 0.)

    def test_alternate_crest_at_a_saddle(self):
        # The centre lies on either diagonal. One spans water at z=1 m,
        # the other water at z=2 m, so a bilinear sample would miss both.
        field = np.zeros((238, 238, 4))
        field[118:120, 118:120, 1] = [[1., 2.], [2., 1.]]
        eye = np.array([0., 0., .5])
        for adaptive in (False, True):
            level, flipped = local_head(field, eye, adaptive)
            self.assertEqual(flipped, adaptive)
            self.assertAlmostEqual(level, 2. if adaptive else 1.)
        self.assertEqual(local_head(field, np.array([5., 0., .5]), True), (None, False))


if __name__ == "__main__":
    unittest.main()
