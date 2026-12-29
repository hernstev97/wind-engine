"""Offline negative controls for the fixed-light PBR readback contract."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from pbr_checks import fixed_lighting


class FixedLighting(unittest.TestCase):
    def setUp(self):
        self.report = dict(gi=False, fog=False, clouds=False, bloom=False, auto_exposure=False,
                           views=[dict(gi_pixels=0, fog_froxels=0, bloom_levels=0,
                                       exposure_samples=0, exposure=1.) for _ in range(3)])

    def test_require_inactive_modes(self):
        fixed_lighting(self.report)
        for key in ("gi", "fog", "clouds", "bloom", "auto_exposure"):
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                fixed_lighting(dict(self.report, **{key: True}))
        with self.assertRaises(RuntimeError):
            fixed_lighting(dict(self.report, views=[]))

    def test_reject_effects_even_when_flags_are_off(self):
        for key, value in (("gi_pixels", 1), ("fog_froxels", 128), ("bloom_levels", 4),
                           ("exposure_samples", 32), ("exposure", .99999),
                           ("exposure", True), ("fog_froxels", False)):
            with self.subTest(key=key, value=value), self.assertRaises(RuntimeError):
                views = list(self.report["views"])
                views[-1] = dict(views[-1], **{key: value})
                fixed_lighting(dict(self.report, views=views))


if __name__ == "__main__":
    unittest.main()
