"""Offline diagnostic controls. No display, Vulkan driver or engine process required."""

import argparse
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
from PIL import Image

import wind_eyes as eyes


class WindEyes(unittest.TestCase):
    def test_alternating_vs_static_ramp_and_moving_step(self):
        static = np.full((32, 64, 3), 24, np.uint8)
        smooth = [static + 5*i for i in range(16)]
        moving = [static.copy() for _ in smooth]
        for i, frame in enumerate(moving):
            frame[:, :i*4] = 220
        for control in ([static]*16, smooth, moving):
            score, stats = eyes.shimmer(control)
            self.assertEqual(stats["peak_rgb8"], 0)
            self.assertFalse(score.any())
        frames = [static.copy() for _ in smooth]
        for frame in frames[1::2]:
            frame[4:12, 12:28, 2] += 96
        score, stats = eyes.shimmer(frames)
        self.assertEqual(stats["peak_rgb8"], 96)
        self.assertEqual(stats["peak_xy"], [12, 4])
        self.assertEqual(stats["red_fraction"], 1/16)
        self.assertEqual(stats["repeated_fraction"], 1/16)
        self.assertTrue(np.all(score[4:12, 12:28] == 96))
        ramp = eyes.colorize(score, eyes.RAMP)
        self.assertEqual(ramp.getpixel((12, 4)), (255, 50, 37))
        self.assertEqual(ramp.getpixel((11, 4)), (16, 37, 124))

    def test_wrong_frame_size_and_short_sequences(self):
        rgb = np.zeros((4, 8, 3), np.uint8)
        for frames in ([rgb, rgb], [rgb, rgb, rgb[:2]]):
            with self.assertRaises(ValueError):
                eyes.shimmer(frames)

    def test_opaque_sky_below_water_and_dark_land(self):
        ids = np.ones((10, 10), np.uint32)
        rgb = np.zeros((10, 10, 3), np.uint8)
        self.assertIsNone(eyes.anomalies(rgb, ids)["black_sky_fraction"])
        ids[:6] = 2
        opaque = ids.copy()
        opaque[:5] = 0
        stats = eyes.anomalies(rgb, ids, opaque)
        self.assertEqual(stats["sky_pixels"], 50)
        self.assertEqual(stats["black_sky_fraction"], 1)
        self.assertEqual(stats["alerts"], ["Black sky", "Dark frame"])
        rgb[:6] = 200
        self.assertEqual(eyes.anomalies(rgb, ids, opaque)["alerts"], [])
        ids[:5] = 0
        rgb[:1] = 0
        self.assertEqual(eyes.anomalies(rgb, ids)["black_sky_fraction"], .2)

    def test_loupe_selects_contact_and_repeats_pixels_exactly(self):
        ids = np.ones((160, 320), np.uint32)
        ids[20:100, 79:81] = ids[20:100, 240] = 7
        ids[10:20, 10] = 2
        ids[30:40, 10] = 5
        depth = np.full(ids.shape, 3, np.float32)
        depth[99, 79:81] = 2
        shadow = np.zeros(ids.shape, np.uint8)
        shadow[50:] = 255
        scores = eyes.edges(ids, depth, shadow)
        self.assertTrue(all(s.any() for s in scores.values()))
        rgb = np.random.default_rng(22).integers(256, size=(*ids.shape, 3), dtype=np.uint8)
        crop, box = eyes.crop_edge(Image.fromarray(rgb), scores["Robot / ground"])
        self.assertEqual(box, (168, 51, 312, 147))
        expected = rgb[51:147, 168:312].repeat(4, axis=0).repeat(4, axis=1)
        np.testing.assert_array_equal(np.asarray(crop), expected)
        self.assertIsNone(eyes.crop_edge(Image.fromarray(rgb), np.zeros_like(ids)))

    def test_reference_preserves_six_fields_and_linear_depth(self):
        image = Image.new("RGB", (512, 288), "red")
        depth = np.ones((288, 512), np.float32)
        depth[:, 256:] = 2
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            for i, name in enumerate(("albedo", "roughness", "normal", "id")):
                Image.new("RGB", image.size, (0, i+1, 0)).save(path/f"{name}.png")
            original = eyes.xray(path, image, depth, None)
            strip = eyes.xray(path, image, depth, image)
            np.testing.assert_array_equal(np.asarray(original), np.asarray(strip)[:, :original.width])
            self.assertEqual(strip.getpixel((original.width+10, 130)), (255, 0, 0))
            for i in range(6):
                pixel = original.getpixel((32 + i%3*524, 120 + i//3*340))
                self.assertEqual(pixel, [(255, 0, 0), (0, 1, 0), (0, 2, 0), (0, 3, 0),
                                         (0, 4, 0), (128, 128, 128)][i])
            self.assertEqual(original.getpixel((1500, 460)), (255, 255, 255))
            image.resize((64, 64)).save(path/"normal.png")
            with self.assertRaises(ValueError):
                eyes.xray(path, image, depth, None)

    def test_rig_and_fail_fast_without_display(self):
        poses = eyes.cameras()
        self.assertEqual(len(poses), 24)
        self.assertLess(poses[2]["eye_mm"][2], -960)
        self.assertGreater(poses[2]["target_mm"][2], -960)
        self.assertLessEqual(abs(poses[3]["eye_mm"][2]+960), 5)
        self.assertEqual(np.diff([p["eye_mm"][0] for p in poses[8:]]).tolist(), [1]*15)
        with tempfile.TemporaryDirectory() as temp:
            args = argparse.Namespace(bin=Path(temp), grass=True, validate=True, scene=Path(__file__),
                                           reference=None, character="robot")
            (args.bin/"rendercheck").write_bytes(b"fixture")
            for code in (4, 5):
                with patch.object(eyes.subprocess, "run", return_value=subprocess.CompletedProcess(
                        [], code, stdout="")) as run, self.assertRaises(subprocess.CalledProcessError) as error:
                    eyes.diagnose(args, Path(temp))
                self.assertEqual(error.exception.returncode, code)
                run.assert_called_once()
                self.assertFalse({"DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"} & run.call_args.kwargs["env"].keys())


if __name__ == "__main__":
    unittest.main()
