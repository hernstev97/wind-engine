"""Small deterministic corruption controls for the offline WIND-29 measurements."""

from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from check_atmosphere import against_sky, clouds, exposure, layers, shafts, spray, spray_edge, spread
from check_shadows import contact_receivers


class Atmosphere(unittest.TestCase):
    def test_only_solid_contacts_behind_spray(self):
        mask, visible = np.array([254, 255]), np.array([10, 2])
        self.assertEqual(contact_receivers(mask, visible, np.array([6, 2])), 1)
        for material in (0, 2, 8, 9):
            with self.assertRaisesRegex(RuntimeError, "sky or liquid"):
                contact_receivers(mask, visible, np.array([material, 2]))
        for ids in ([10, 2], [6, 1]):
            with self.assertRaisesRegex(RuntimeError, "receivers"):
                contact_receivers(mask, visible, np.array(ids))

    def test_light_shafts_require_direction_and_depth(self):
        depth = np.full((300, 300), 10.)
        depth[:4] = 2
        y, x = np.indices(depth.shape)
        pattern = 10 + 3*np.cos((4*x - 3*y)*.02)
        delta = np.where(depth > 5, pattern*.001, 0)
        sun = np.array([3., 4.])
        self.assertLess(shafts(depth, delta, pattern, sun)["along"], .01)
        with self.assertRaisesRegex(RuntimeError, "directional"):
            shafts(depth, delta, np.full_like(pattern, 10), sun)
        with self.assertRaisesRegex(RuntimeError, "leaked"):
            shafts(depth, delta+.001, pattern, sun)

    def test_spray_rim_must_fade_before_the_silhouette(self):
        y, x = np.indices((384, 384))
        radius = np.hypot(x-192, y-192)
        mask = radius < 150
        light = np.clip(150-radius, 0, 25)
        self.assertLess(spray_edge(mask, light)["p99"], 2)
        with self.assertRaisesRegex(RuntimeError, "contour"):
            spray_edge(mask, light + mask*3)

    def test_depth_layers_and_foreground(self):
        depth = np.repeat([[2., 1200., 2400.]], 32, axis=1).repeat(32, axis=0)
        ids = np.where(depth < 5, 6, 11)
        clear = np.repeat((.1 + .2*(np.indices(depth.shape).sum(axis=0) % 2))[..., None], 3, axis=2)
        fog = clear.copy()
        for z, weight in ((1200, .4), (2400, .7)):
            fog[depth == z] = (1-weight)*clear[depth == z] + weight*np.array([.15, .20, .32])

        def measure(image):
            return layers(ids, depth, clear, image, 255*clear, 255*image)

        self.assertAlmostEqual(measure(fog)["far"]["contrast_hdr"], .3)
        with self.assertRaisesRegex(RuntimeError, "blue depth"):
            measure(fog.mean(axis=2, keepdims=True).repeat(3, axis=2))
        mist = fog.copy()
        mist[depth < 5] *= .7
        with self.assertRaisesRegex(RuntimeError, "near rock"):
            measure(mist)
        ids[0, -1] = 10
        with self.assertRaisesRegex(RuntimeError, "depth and ID"):
            measure(fog)

    def test_spray_depth_and_sign(self):
        ids = np.full((40, 40), 10)
        ids[0] = 6
        delta = (ids == 10)[..., None] * np.full((40, 40, 3), .05)
        display = delta * 100
        self.assertEqual(spray(ids, delta, display)["outside_pixels"], 0)
        delta[0, 0, 0] = .0002
        for kind in (6, 1, 2):
            ids[0, 0] = kind
            with self.assertRaisesRegex(RuntimeError, "leaked"):
                spray(ids, delta, display)
        ids[0, 0] = 6
        for value, error in ((-.01, "darkening"), (.03, "leaked")):
            delta[0, 0, 0] = value
            with self.assertRaisesRegex(RuntimeError, error):
                spray(ids, delta, display)
        with self.assertRaisesRegex(RuntimeError, "Insufficient spray"):
            spray(ids, np.zeros_like(delta), display)

    def test_near_spray_over_sky_and_ridge(self):
        ids = np.zeros((3, 11000), dtype=np.uint32)
        ids[:2] = 10
        z = np.where(ids == 10, .7, 0.)
        opaque = np.zeros_like(z)
        opaque[1] = 1800.
        gain = (ids == 10)*.02

        def measure():
            return against_sky(ids, z, opaque, opaque == 0, gain)

        self.assertEqual(measure()["sky_pixels"], 11000)
        for row, depth in ((0, 0.), (1, 1800.)):
            z[row, 0] = depth
            with self.assertRaisesRegex(RuntimeError, "separated spray"):
                measure()
            z[row, 0] = .7
        gain[2, 0] = .01
        with self.assertRaisesRegex(RuntimeError, "over sky"):
            measure()

    def test_halo_must_reach_neighbours(self):
        ids = np.full((64, 64), 6)
        ids[:, :32] = 2
        source = np.full(ids.shape, .05)
        source[24:32, 12:20] = source[24:32, 44:52] = 2.
        gain = np.zeros_like(source)
        gain[16:40, 4:28] = gain[16:40, 36:60] = 2.
        gain[source > 1] = -1.
        self.assertEqual(spread(ids, source, gain)["water"]["highlights"], 64)
        gain[(source < 1) & (ids == 6)] = 0
        with self.assertRaisesRegex(RuntimeError, "rock"):
            spread(ids, source, gain)
        gain[source < 1] = 2.
        with self.assertRaisesRegex(RuntimeError, "water"):
            spread(ids, source, gain)

    def test_clouds_must_vary_and_leave_foreground_clear(self):
        depth = np.array([3., 1200., 1500., 2400.])
        ids = np.array([6, 11, 11, 11])
        self.assertAlmostEqual(clouds(ids, depth, np.array([0, .01, .02, .03]))["horizon_mean"], .02)
        for values in ([0., .02, .02, .02], [.02, .01, .02, .03]):
            with self.assertRaisesRegex(RuntimeError, "cloud"):
                clouds(ids, depth, np.array(values))

    def test_adaptation_rejects_jumps_overshoot_and_frozen_response(self):
        ramp = np.linspace(.016, .004, 60)
        ev = np.cumsum(np.r_[ramp, -ramp, ramp])
        self.assertAlmostEqual(exposure(np.exp2(ev))["end_ev"][2], .6)
        for value, error in ((-.1, "step"), (-.002, "reversed")):
            changed = ev.copy()
            changed[37] = changed[36] + value
            with self.assertRaisesRegex(RuntimeError, error):
                exposure(np.exp2(changed))
        with self.assertRaisesRegex(RuntimeError, "stalled"):
            exposure(np.ones(180))


if __name__ == "__main__":
    unittest.main()
