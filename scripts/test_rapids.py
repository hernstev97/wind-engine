"""Offline negative controls for timestamp accounting and raw 60 Hz films."""
import unittest
from unittest.mock import patch

import numpy as np

from check_rapids import black_reversals, foam_recurrence, performance, spray_trails
from gpu_timing import FOG_P95_LIMIT, partition


class Rapids(unittest.TestCase):
    def test_rapids_partition(self):
        # SPH (1.5 ms) is nested in water. The remaining cull work and
        # resolve, each .125 ms, must contribute once to the direct frame.
        n = 1800
        samples = np.tile([5., 5., 2., .5, .25, 1.5, 1., .5], (n, 1))
        post = dict(gtao=[.125]*n, compose=[.125]*n, taa_display=[.25]*n)
        report = dict(mode="benchmark", frames=2101, taa_frames=2100, width=1920, height=1080,
                      samples=1, validation=False, budget_checks=2101, setup_calls=1, heap=0,
                      active_bands=2000, active_foam=500, fps=200, headroom=2**31, peak_bytes=2**31,
                      timings_ms=samples, post_breakdown_ms=post, gi=True, fog=True, gi_ms=[.25]*n,
                      contact_ms=[.125]*n, cull_ms=[.125]*n, resolve_ms=[.125]*n, fog_ms=[.375]*n)
        with patch("check_rapids.read", return_value=report):
            self.assertTrue(performance(None)["passed"])
            samples[41, 1] += samples[41, 5]
            with self.assertRaisesRegex(RuntimeError, "entire frame"):
                performance(None)
            samples[41, 1] -= samples[41, 5]
            report["fog_ms"][:91] = [.875]*91
            samples[:91, 1] += .5
            self.assertFalse(performance(None)["passed"])

    def test_partition(self):
        base = np.full(1800, 3.2)
        fog = np.full(1800, FOG_P95_LIMIT)
        fog[:90] += .2
        self.assertEqual(partition(base+fog, [base], fog, True), FOG_P95_LIMIT)
        self.assertEqual(partition(base, [base], np.zeros(1800), False), 0)
        fog[90] += .2
        self.assertGreater(partition(base+fog, [base], fog, True), FOG_P95_LIMIT)
        # A one-frame shift preserves every percentile but breaks accounting.
        with self.assertRaisesRegex(RuntimeError, "entire frame"):
            partition(base+fog, [base], np.roll(fog, 1), True)
        with self.assertRaisesRegex(RuntimeError, "Invalid fog"):
            partition(base+fog, [base], fog, False)
        with self.assertRaisesRegex(RuntimeError, "Invalid fog"):
            partition(base, [base], np.zeros(1800), True)

    def test_repeated_texture_on_static_background(self):
        rng = np.random.default_rng(42)
        frames = rng.integers(0, 60, (240, 8, 8, 3), dtype=np.uint8)
        frames[:, :4] += 150
        self.assertLess(foam_recurrence(frames)["10"], .1)
        with self.assertRaisesRegex(ValueError, "Repeating foam"):
            foam_recurrence(np.tile(frames[:10], (24, 1, 1, 1)))
        with self.assertRaisesRegex(ValueError, "Inactive foam"):
            foam_recurrence(np.tile(frames[:1], (240, 1, 1, 1)))

    def test_sustained_nyquist_burst(self):
        images = np.full((16, 8, 8, 3), 50, np.uint8)
        images[1::2, 1, 2] = 180
        with self.assertRaisesRegex(ValueError, "30 Hz"):
            black_reversals(images)
        images[8:, 1, 2] = 50
        self.assertEqual(black_reversals(images)["flicker_30hz_px"], 0)

    def test_spray_departure(self):
        images = np.full((6, 12, 12, 3), 28, np.uint8)
        masks = np.full(images.shape[:3], 6, np.uint8)
        images[0] = 185
        masks[0] = 10
        images[1:3, 0, 0] = 92
        with self.assertRaisesRegex(ValueError, "Persistent spray"):
            spray_trails(images, masks)
        # Another live droplet is not a trail.
        masks[1:3, 0, 0] = 10
        self.assertEqual(spray_trails(images, masks)["persistent"], 0)
        masks.fill(6)
        with self.assertRaisesRegex(ValueError, "No spray"):
            spray_trails(images, masks)


if __name__ == "__main__":
    unittest.main()
