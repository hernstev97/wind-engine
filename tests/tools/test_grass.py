"""Offline corruption controls for the same decoders used by the live Vulkan test."""

import json
from pathlib import Path
import sys
import tempfile
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from grass_bench import budgets
from grass_evidence import audit_roots, list_ids, packed, wind_pair
from verify_grass import GrassProof


class GrassReadback(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_proof_pins_both_probes_before_running(self):
        names = {"worldctl", "rendercheck", "wind_editor", "ball_tests",
                 "grass_field_tests", "rendercheck_allocations"}
        for name in names:
            (self.root/name).write_bytes(name.encode())
        proof = GrassProof(self.root/"stable", self.root)
        self.assertEqual(set(proof.hashes), names)
        proof.finish()
        for name in ("grass_field_tests", "rendercheck_allocations"):
            with self.subTest(name=name):
                proof = GrassProof(self.root/(name+"-changed"), self.root)
                (self.root/name).write_bytes(b"relinked")
                with self.assertRaisesRegex(RuntimeError, "Binaries changed"):
                    proof.finish()

    def test_equal_counts_are_insufficient(self):
        def lists(reference, draw):
            np.array(reference, "<u4").tofile(self.root/"grass-cpu.u32.bin")
            np.array(draw, "<u4").tofile(self.root/"grass-draw.u32.bin")
        lists([1, 3], [1, 3])
        self.assertEqual(list_ids(self.root, "grass", 2).tolist(), [1, 3])
        for reference, draw in [([1, 3], [1, 4]), ([1, 3], [3, 1]), ([3, 3], [3, 3]),
                                ([1, 2, 3], [1, 2, 3])]:
            lists(reference, draw)
            with self.assertRaisesRegex(RuntimeError, "ID mismatch"):
                list_ids(self.root, "grass", 2)
        lists([1, 3], [1, 3])
        with (self.root/"grass-draw.u32.bin").open("ab") as stream:
            stream.write(b"\0")
        with self.assertRaisesRegex(RuntimeError, "Partial word"):
            list_ids(self.root, "grass", 2)

    def capture(self, name, bend):
        root = self.root/name
        root.mkdir()
        # One visible, one occluded and one culled root. Repeated samples
        # of root 7 still count as just one visible blade.
        raw = np.zeros((3, 16), "<u4")
        raw[:, 14] = [7, 9, 12]
        rows = raw.view("<f4")
        rows[:, 0] = [0, 1, 2]
        rows[:, 6:9] = [1, .3, bend]
        raw.tofile(root/"grass.std430.bin")
        for suffix in ("cpu", "draw"):
            raw[:2, 14].tofile(root/f"grass-{suffix}.u32.bin")
            raw[:1, 14].tofile(root/f"tillers-{suffix}.u32.bin")
        tips = np.array([[bend, 0, .3, bend], [1+bend, 0, .3, bend]], "<f4")
        tips.tofile(root/"grass-tips.f32.bin")
        ids = np.zeros((540, 960), "<u4")
        ids[20:40, 35:95] = 7
        ids.tofile(root/"grass-id.u32.bin")
        (ids != 0).astype("<f4").tofile(root/"depth.f32.bin")
        np.where(ids == 0, 0, 5).astype("<u4").tofile(root/"id.u32.bin")
        report = dict(grass=dict(valid=3, drawn=2, detail=1, sampled=1, untouched=1, pressed=0,
                                 deflected_1cm=int(bend >= .01)), camera_pose={}, motion_tick=60,
                      ball_position_m=[1, 2, 3], world_hash="same")
        (root/"report.json").write_text(json.dumps(report))
        return root, report

    def test_visible_wind_and_counterfeit_tips(self):
        wind, report = self.capture("wind", .02)
        calm, _ = self.capture("calm", 0)
        pair = wind_pair(wind, calm)
        self.assertEqual(pair["sampled"], 1)
        self.assertAlmostEqual(pair["median_mm"], 20, places=5)
        with self.assertRaisesRegex(RuntimeError, "still-air"):
            audit_roots(wind, report, wind=False)
        with self.assertRaisesRegex(RuntimeError, "Inactive wind"):
            wind_pair(calm, calm)
        # Keep the counter and .w channel, erase the actual 3D displacement.
        tips = np.fromfile(wind/"grass-tips.f32.bin", "<f4").reshape(-1, 4)
        tips[0, 0] = 0
        tips.tofile(wind/"grass-tips.f32.bin")
        with self.assertRaisesRegex(RuntimeError, "Measured tip motion"):
            wind_pair(wind, calm)

    def test_non_rendered_roots_and_wrong_stride(self):
        folder, state = self.capture("test", 0)
        audit_roots(folder, state, wind=False)
        with self.assertRaisesRegex(RuntimeError, "Insufficient drawn"):
            audit_roots(folder, state, minimum=2)
        ids = np.fromfile(folder/"grass-id.u32.bin", "<u4")
        ids[ids == 7] = 12
        ids.tofile(folder/"grass-id.u32.bin")
        with self.assertRaisesRegex(RuntimeError, "Insufficient drawn"):
            audit_roots(folder, state)
        ids.fill(0)
        ids.tofile(folder/"grass-id.u32.bin")
        with self.assertRaisesRegex(RuntimeError, "ID and depth"):
            audit_roots(folder, state)
        raw = (folder/"grass.std430.bin").read_bytes()
        (folder/"grass.std430.bin").write_bytes(raw[:-4])
        with self.assertRaisesRegex(RuntimeError, "Partial std430"):
            packed(folder)


class GrassBudgets(unittest.TestCase):
    @staticmethod
    def series(draw=1.5, post=.5, gi=.25, fog=.125):
        times = dict(cull=.25, shadows=.5, water=.25, reflection=.25, scene=1.,
                     grass_cull=.125, grass_draw=draw, gtao=post-.25, composite=.25)
        n = 1800
        b = dict(width=1920, height=1080, warmup=300, frames=n, moving_frames=n,
                 route_ticks=600, probe_ticks=[1, 300],
                 ball_x_m=np.interp(np.arange(600), [0, 239, 499, 599], [-8, 6, -5, -2]).tolist()*3,
                 ball_y_m=[-10.5]*n, ground_impulse_ns=[4.]*n,
                 min_headroom_bytes=2**31, displacement_m=4, changed_ball_pixels=400,
                 ball_pixels=[300, 240], fps=125, over_33_ms=0, frame_ms=[8.]*n, frame_p99_ms=8.,
                 field_upload_ms=[.125]*n, water_p95_ms=.625, main_view_p95_ms=1.25, passes_p95_ms=times,
                 passes_ms={k: [v]*n for k, v in times.items()}, grass_instances=[45000]*n,
                 grass_first=dict(valid=106000, drawn=45000, sampled=29000, pressed=1),
                 grass_last=dict(valid=106000, drawn=45000, sampled=29000, pressed=500,
                                 deflected_1cm=28000, untouched=28500),
                 bridge=dict(plank_pixels=[[240, 240]]*6, path_pixels=8000, min_clearance_m=8,
                             fracture_ticks=[0]*4))
        for key, value in dict(sim=1., prepare=.25, gpu=sum(times.values())+gi+.125+fog,
                               contact=.125, gi=gi, fog=fog, post=post, grass=draw+.125).items():
            b[key+"_ms"] = [value]*n
            b[key+"_p95_ms"] = value
        return dict(benchmark=b, contact_shadows=True, gi=gi>0, fog=fog>0,
                    validate_sync=False, validation_errors=0, validation_warnings=0,
                    sync_errors=0, budget_checks=n, vram_peak_bytes=2**30, vram_used_bytes=2**30,
                    vram_budget_bytes=3*2**30, budget_source="VK_EXT_memory_budget", grass_path="indirect",
                    wind=True, tracks=True, transmission=True, gtao=True, shadows=True, samples=4,
                    agx=True, reflections=True, water=True, triplanar=True)

    def test_post_limits_are_independent(self):
        for count, high, error in ((900, .75, None), (900, .78, "post P50"),
                                   (91, 1.1, None), (90, 1.2, None), (91, 1.2, "post P95")):
            data = self.series(post=.65)
            b = data["benchmark"]
            tail = self.series(post=high)["benchmark"]
            for key in ("post_ms", "gpu_ms"):
                b[key][:count] = tail[key][:count]
                b[key.replace("_ms", "_p95_ms")] = sorted(b[key])[1709]
            gtao = b["passes_ms"]["gtao"]
            gtao[:count] = tail["passes_ms"]["gtao"][:count]
            b["passes_p95_ms"]["gtao"] = sorted(gtao)[1709]
            if error:
                with self.assertRaisesRegex(RuntimeError, error):
                    budgets(data, False, True)
            else:
                result = budgets(data, False, True)
                self.assertEqual(result["post_p50_ms"], .7 if count == 900 else .65)

    def test_gi_interval_and_limit(self):
        for value in (0., .25, 1.2):
            self.assertEqual(budgets(self.series(gi=value), False, True)["gi_p95_ms"], value)
        with self.assertRaisesRegex(RuntimeError, "over-budget GI"):
            budgets(self.series(gi=1.21), False, True)
        data = self.series()
        data["gi"] = False
        with self.assertRaisesRegex(RuntimeError, "Invalid"):
            budgets(data, False, True)
        data = self.series()
        data["benchmark"]["gi_ms"][321] *= 2
        with self.assertRaisesRegex(RuntimeError, "entire frame"):
            budgets(data, False, True)

    def test_fog_timestamp(self):
        for value in (0., .125, .8):
            result = budgets(self.series(fog=value), False, True)
            self.assertEqual(result["fog_p95_ms"], value)
            self.assertEqual(result["post_p50_ms"], .5)
        with self.assertRaisesRegex(RuntimeError, "over-budget fog"):
            budgets(self.series(fog=.801), False, True)
        data = self.series()
        data["benchmark"]["fog_ms"][123] *= 2
        with self.assertRaisesRegex(RuntimeError, "entire frame"):
            budgets(data, False, True)

    def test_contact_timestamp(self):
        data = self.series()
        data["benchmark"]["contact_ms"][123] = 0
        with self.assertRaisesRegex(RuntimeError, "contact timing"):
            budgets(data, False, True)
        data = self.series()
        data["benchmark"]["contact_ms"][123] *= 2
        with self.assertRaisesRegex(RuntimeError, "entire frame"):
            budgets(data, False, True)
        data = self.series()
        data["benchmark"]["contact_ms"] = [.8]*1800
        with self.assertRaisesRegex(RuntimeError, "shadow budget"):
            budgets(data, False, True)

    def test_charge_water_upload_once(self):
        data = self.series()
        data["benchmark"]["water_p95_ms"] = .5
        with self.assertRaisesRegex(RuntimeError, "Wrong water aggregate"):
            budgets(data, False, True)
        data = self.series()
        data["benchmark"]["field_upload_ms"][0] = .26
        with self.assertRaisesRegex(RuntimeError, "Invalid water upload"):
            budgets(data, False, True)

    def test_sum_the_matched_timestamp_intervals(self):
        data = self.series()
        self.assertEqual(budgets(data, False, True)["grass_p95_ms"], 1.625)
        data["benchmark"]["grass_ms"][123] = 1.5
        with self.assertRaisesRegex(RuntimeError, "miscounted"):
            budgets(data, False, True)
        with self.assertRaisesRegex(RuntimeError, "grass P95"):
            budgets(self.series(draw=1.75), False, True)
        with self.assertRaisesRegex(RuntimeError, "post P50"):
            budgets(self.series(post=.75), False, True)

    def test_reject_one_stall_and_one_empty_draw(self):
        data = self.series()
        data["benchmark"]["frame_ms"][318] = 33.33
        with self.assertRaisesRegex(RuntimeError, "Frame exceeded"):
            budgets(data, False, True)
        data = self.series()
        data["benchmark"]["grass_instances"][427] = 0
        with self.assertRaisesRegex(RuntimeError, "miscounted"):
            budgets(data, False, True)

    def test_return_contacts_required_in_all_three_laps(self):
        data = self.series()
        data["benchmark"]["ground_impulse_ns"][600:1200] = [0.]*600
        with self.assertRaisesRegex(RuntimeError, "repeated terrain contacts"):
            budgets(data, False, True)
        data = self.series()
        data["benchmark"]["ball_x_m"] = list(range(600))*3
        with self.assertRaisesRegex(RuntimeError, "repeated terrain contacts"):
            budgets(data, False, True)


if __name__ == "__main__":
    unittest.main()
