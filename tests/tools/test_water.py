"""Corrupt individual optical samples and poses, without a graphics runtime."""

import math
from pathlib import Path
import sys
import tempfile
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/"scripts"))
from check_rapids import black_reversals
from check_water_evidence import intervals
from water_pixels import BENT, LEVEL, REJECTED, extinction, footprint, plane, rays, submerged


def sample(bit, dx, dy):
    return bit | 2 | ((dx+15) << 16) | ((dy+15) << 21)


class RapidsTemporal(unittest.TestCase):
    def test_silhouette_reversals_above_black(self):
        frames = np.full((22, 3, 4, 4), 27, dtype=np.uint8)
        frames[1::2, 1, 2, :3] = 77
        with self.assertRaisesRegex(ValueError, "30 Hz"):
            black_reversals(frames[:-1])
        # Split the bursts with a held sample so the sustained 30 Hz
        # rejection cannot mask the independent aggregate threshold.
        bursts = np.concatenate((frames[:11], frames[:13]))
        self.assertEqual(black_reversals(bursts[:-1])["peak_turns_50"], 19)
        with self.assertRaisesRegex(ValueError, "silhouette reversal"):
            black_reversals(bursts)
        frames[1::2, 1, 2, :3] = 76
        self.assertEqual(black_reversals(frames)["peak_turns_50"], 0)
        frames[11:] = 255
        self.assertEqual(black_reversals(frames)["peak_turns_50"], 0)

    def test_repeated_black_flash(self):
        frames = np.full((7, 2, 2, 4), 170, dtype=np.uint8)
        frames[1::2, 1, 1, :3] = 5
        with self.assertRaisesRegex(ValueError, "black dropout"):
            black_reversals(frames)


class WaterOptics(unittest.TestCase):
    def setUp(self):
        self.op = np.zeros((7, 9), dtype="<u4")
        self.heights = np.full(self.op.shape, LEVEL-.15)
        self.objects = np.ones_like(self.op)
        self.op[3, 5] = sample(BENT, -3, 1)

    def verify(self):
        return footprint(self.op, self.heights, self.objects)

    def test_all_four_taps_have_to_pass(self):
        self.assertEqual(self.verify()[0]["tested_taps"], 4)
        for y, x in ((4, 2), (4, 3), (5, 2), (5, 3)):
            with self.subTest(y=y, x=x):
                self.heights[y, x] = LEVEL+.01
                with self.assertRaisesRegex(RuntimeError, "Above-water"):
                    self.verify()
                self.heights[y, x] = LEVEL-.15

    def test_incomplete_filter_at_each_edge(self):
        for dx, dy in ((-6, 0), (3, 0), (0, -4), (0, 3)):
            self.op[3, 5] = sample(BENT, dx, dy)
            with self.assertRaisesRegex(RuntimeError, "outside"):
                self.verify()
            self.op[3, 5] = sample(REJECTED, dx, dy)
            self.assertEqual(self.verify()[0]["outside"], 1)

    def test_footprint_with_grass_or_plank(self):
        self.op[3, 5] = sample(REJECTED, -3, 1)
        with self.assertRaisesRegex(RuntimeError, "Valid water"):
            self.verify()
        self.objects[4, 2:4] = [5, 0xC0123456]
        self.heights[4, 2:4] = LEVEL+.01
        self.assertCountEqual(self.verify()[1], [5, 0xC0123456])

    def test_rejected_color_cannot_be_sampled(self):
        self.op[3, 5] |= REJECTED
        with self.assertRaisesRegex(RuntimeError, "was sampled"):
            self.verify()

    def test_upper_pixel_edge_is_more_conservative_than_center(self):
        cam = dict(eye_m=(0, 0, 2), target_m=(0, 3, 1), vertical_fov_deg=50)
        center, high, cosine = rays(cam, (9, 15))
        self.assertAlmostEqual(cosine[4, 7], 1/math.sqrt(10))
        self.assertLess(cosine[4, 0], cosine[4, 7])
        z = (LEVEL-.015-2)/center[4, 0]
        self.assertGreater(2+high[4, 0]*z, LEVEL)
        self.heights[4, 2] = 2+high[4, 0]*z
        with self.assertRaisesRegex(RuntimeError, "Above-water"):
            self.verify()

    def test_rotated_plank_corner_can_break_surface(self):
        flat = dict(position_m=(0, 0, LEVEL-.4), rotation_xyzw=(0, 0, 0, 1))
        ball = (0, 0, LEVEL-1)
        self.assertAlmostEqual(submerged(flat, ball)["plank"], .36)
        tipped = dict(flat, rotation_xyzw=(0, math.sin(.09), 0, math.cos(.09)))
        with self.assertRaisesRegex(RuntimeError, "intersects"):
            submerged(tipped, ball)
        with self.assertRaisesRegex(RuntimeError, "intersects"):
            submerged(flat, (0, 0, LEVEL-.45))

    def test_missing_or_nonfinite_depth_cannot_pass(self):
        with tempfile.TemporaryDirectory() as tmp:
            for bad in ([1., 2., 3.], [1., 2., 3., np.inf], [1., np.nan, 3., 4.]):
                np.array(bad, dtype="<f4").tofile(Path(tmp)/"opaque-depth.f32.bin")
                with self.assertRaisesRegex(RuntimeError, "Invalid"):
                    plane(Path(tmp), "opaque-depth", (2, 2))

    def test_resolves_are_charged_once_in_every_frame(self):
        bench = {"frames": 2, "field_upload_ms": [.05, .1],
                 "scene_intervals_ms": {"snapshot": [.1, .2], "surface": [.2, .1],
                                        "opaque": [1., 1.1], "resolve": [.3, .2]},
                 "passes_ms": {"scene": [1.3, 1.3], "reflection": [.2, .6], "water": [.3, .3]}}
        self.assertAlmostEqual(intervals(bench)["lake_plus_frame_resolve_p95_ms"], 1.2)
        for key in ("snapshot", "surface", "opaque", "resolve"):
            group = bench["scene_intervals_ms"][key]
            group.reverse()
            with self.assertRaisesRegex(RuntimeError, "Unaccounted GPU work"):
                intervals(bench)
            group.reverse()

    def test_extinction_rejects_flat_tint_or_swapped_spectrum(self):
        y, x = np.indices((96, 96))
        lengths = .35 + y*.01
        mask = np.ones_like(x, dtype=bool)
        bed = (.21 + .05*(x%2))[:, :, None] * np.array([1., .8, .7])
        haze = (.02 + .0002*x)[:, :, None]
        sigma = np.array([.93, .442, .316])
        wet = bed*np.exp(-lengths[:, :, None]*sigma) + haze
        recovered = extinction(wet, bed, lengths, mask)
        np.testing.assert_allclose([r["median"] for r in recovered], sigma, atol=1e-8)
        for bad in (bed, bed*.5+haze, bed*np.exp(-lengths[:, :, None]*sigma[::-1])+haze):
            with self.assertRaisesRegex(RuntimeError, "Incorrect optical extinction"):
                extinction(bad, bed, lengths, mask)


if __name__ == "__main__":
    unittest.main()
