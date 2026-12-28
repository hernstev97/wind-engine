"""Offline negative controls for the raw 60 Hz film checks."""
import unittest

import numpy as np

from check_rapids import black_reversals, spray_trails


class Rapids(unittest.TestCase):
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
