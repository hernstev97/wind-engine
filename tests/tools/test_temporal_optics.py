"""Inject depth collisions, leaked history and isolated glints into the offline gate."""
from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from check_temporal_optics import held_ridge, history, spikes


class TemporalOptics(unittest.TestCase):
    def test_jittered_ridge_requires_coverage_and_stable_colour(self):
        depth = np.full((32, 8, 8), 1024.)
        depth[1::2] += 1200
        ids = np.full(depth.shape, 11)
        codes = np.full(depth.shape, 64, np.uint8)
        frames = np.full((*depth.shape, 4), 130, np.uint8)
        self.assertEqual(held_ridge(ids, depth, frames, codes)["seam_pixels"], 64)
        frames[6, 1, 1, 2] += 9
        with self.assertRaisesRegex(RuntimeError, "silhouette"):
            held_ridge(ids, depth, frames, codes)
        frames.fill(130)
        codes[0, 0, 0] = 0
        with self.assertRaisesRegex(RuntimeError, "silhouette"):
            held_ridge(ids, depth, frames, codes)

    def test_exact_boundary_and_departures(self):
        ids = np.array([11, 11, 10, 6, 9, 2])
        depth = np.array([1024, 3072, 1, 5, 3, 2])
        tags = np.array([64, 64, 2, 2 << 3, 3, 3], np.uint8)
        prior = np.array([0, 0, 0, 2, 0, 0])
        self.assertEqual(history(ids, depth, tags, prior), (2, 2, 1))
        for index, wrong, problem in ((0, 2, "surface class"), (1, 0, "distant"),
                                      (2, 66, "Reused"), (3, 80, "Reused"), (3, 0, "previous")):
            bad = tags.copy()
            bad[index] = wrong
            with self.assertRaisesRegex(RuntimeError, problem):
                history(ids, depth, bad, prior)
        depth[0] = 1023
        with self.assertRaisesRegex(RuntimeError, "1024"):
            history(ids, depth, tags)

    def test_spatial_and_temporal_support_including_edges(self):
        dark = np.zeros((5, 7), np.int16)
        mask = dark == 0
        hot = dark.copy()
        hot[0, 0] = hot[-1, -1] = hot[2, 2] = 226
        self.assertEqual(spikes(dark, hot, dark, mask), 3)
        self.assertEqual(spikes(hot, hot, dark, mask), 0)
        self.assertEqual(spikes(dark, hot, hot, mask), 0)
        hot[3, 3] = 220
        mask[0, 0] = False
        self.assertEqual(spikes(dark, hot, dark, mask), 1)
