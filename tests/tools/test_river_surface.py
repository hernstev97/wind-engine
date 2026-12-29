"""Offline corruption controls for the gallery's hydraulic and optical readbacks."""

from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from check_river_surface import curtain, fins, submerged


class RiverSurface(unittest.TestCase):
    def test_faded_fringe_inside_the_sheet_keeps_its_water_id(self):
        image = np.full((80, 120, 3), 205, dtype=np.uint8)
        sheet = np.ones(image.shape[:2], dtype=bool)
        # A feathered outer margin is valid. The same dark wedge between
        # two bright strands is a break even when depth still selects water.
        for y in range(40):
            image[10+y, :1+y//6] = 45
        self.assertEqual(curtain(image, sheet)["trace_rows"], 0)
        for y in range(40):
            x = 32-y//2
            image[10+y, x:x+1+y//6] = 45
        self.assertEqual(curtain(image, sheet)["trace_rows"], 40)

    def test_curved_gap_with_rock_id_and_open_bank(self):
        image = np.zeros((60, 300, 3), dtype=np.uint8)
        sheet = np.zeros(image.shape[:2], dtype=bool)
        sheet[:, 90:270] = True
        image[sheet] = 220
        self.assertEqual(curtain(image, sheet)["trace_rows"], 0)
        y = np.arange(60)
        sheet[y, 100+2*y] = False
        image[y, 100+2*y] = 30
        self.assertEqual(curtain(image, sheet)["trace_rows"], 60)

    def test_transmission_separated_by_total_reflection_and_terrain_blue(self):
        ids = np.full((100, 200), 2)
        ids[70:] = 1
        flags = np.full(ids.shape, 1 << 26)
        flags[:, 10:180] |= 1 << 27
        image = np.full((*ids.shape, 3), 190, dtype=np.uint8)
        clean = submerged(image, ids, flags, True)
        self.assertEqual(clean["side_rows"], [0, 0])
        self.assertEqual(clean["blue_pixels"], 0)
        flags[:, 20:40] = 1 << 26
        image[80, 190, 2] += 10
        failed = submerged(image, ids, flags, True)
        self.assertEqual(failed["side_rows"], [70, 0])
        self.assertEqual(failed["blue_pixels"], 1)

    def test_downstream_height_uses_linear_depth_and_water_id(self):
        pose = dict(eye_m=[2., 0., -2.6], target_m=[1., 0., -2.6], vertical_fov_deg=90)
        water = np.ones((3, 3), dtype=bool)
        water[0, 1] = False
        depth = np.ones(water.shape)
        depth[0, 2] = 3  # upstream
        self.assertEqual(fins(depth, water, pose), dict(pool_pixels=7, above_sill=1))
