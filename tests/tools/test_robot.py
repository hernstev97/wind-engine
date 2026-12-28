"""Offline corruption controls for the same support, meadow and timing gates as the live run."""

import json
from pathlib import Path
import sys
import tempfile
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from check_robot_evidence import check_edits, desktop, import_rejections, series
from robot_editor import verify_repro
from robot_evidence import metric_rows, project, supports
from verify_robot import RobotProof


class RobotReadback(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_support_uses_per_tick_load_and_signed_gap(self):
        active = dict(impulse_ns=275*9.80665/60, gap_mm=-4.9, planted=True, plank=2,
                      on_path=False, terrain=False)
        lifted = dict(impulse_ns=0., gap_mm=85., planted=False, plank=-1, on_path=False, terrain=False)
        def sample(left, right):
            return supports([dict(tick=1, feet=[left, right])])
        self.assertEqual(sample(active, lifted), ([4.9], [active["impulse_ns"]], []))
        step = dict(active, impulse_ns=active["impulse_ns"]/2, terrain=True, on_path=True, plank=-1)
        self.assertEqual(sample(step, step), ([4.9, 4.9], [], [4.9, 4.9]))
        for bad in (dict(gap_mm=-5.01), dict(gap_mm=5.01), dict(impulse_ns=0.),
                    dict(plank=6), dict(on_path=True), dict(planted=False), dict(gap_mm=float("nan"))):
            with self.subTest(bad=bad), self.assertRaises(RuntimeError):
                sample(dict(active, **bad), lifted)
        with self.assertRaises(RuntimeError):
            sample(active, active)
        with self.assertRaises(RuntimeError):
            sample(active, dict(lifted, gap_mm=-6.))

    def test_meadow_upload_interpolates_in_metres(self):
        meadow = dict(rows=256, columns=256, origin_m=[-32, -32], cell_m=.25, tick=12)
        state = dict(motion_tick=12, meadow=meadow)
        depth = np.zeros((256, 256), "<f4")
        # A quarter of a cell east and half a cell north of the marked root.
        depth[132, 108] = .24
        depth.tofile(self.root/"meadow-depth.f32.bin")
        raw = np.zeros((1, 16), "<u4")
        raw[0, 14] = 9
        row = raw.view("<f4")[0]
        row[:2] = [-4.8125, 1.25]
        row[6:8] = [1., .3]
        row[12] = .24*.75*.5
        raw.tofile(self.root/"grass.std430.bin")
        self.assertEqual(metric_rows(self.root, state)[0].tolist(), [9])
        row[12] = 0.
        raw.tofile(self.root/"grass.std430.bin")
        with self.assertRaisesRegex(RuntimeError, "Non-metric"):
            metric_rows(self.root, state)
        for key, value in (("cell_m", .16), ("tick", 11)):
            with self.assertRaisesRegex(RuntimeError, "Rescaled or stale"):
                metric_rows(self.root, dict(state, meadow=dict(meadow, **{key: value})))

    def test_projection_uses_forward_depth_and_sample_zero(self):
        camera = dict(eye_m=[0., 0., 1.], target_m=[0., 1., 1.], vertical_fov_deg=90)
        mask = np.array([[True, False], [False, True]])
        xyz = project(camera, np.full((2, 2), 2.), mask)
        np.testing.assert_allclose(xyz, [[-1.25, 2., 2.75], [.75, 2., .75]])

    def test_all_robot_binaries_are_pinned(self):
        names = {"robot_import", "robot_tests", "rendercheck_allocations", "wind_editor",
                 "rendercheck", "worldctl", "ball_tests"}
        for name in names:
            (self.root/name).write_bytes(name.encode())
        proof = RobotProof(self.root/"run", self.root)
        self.assertEqual(set(proof.hashes), names)
        for name in ("robot_tests", "robot_import", "rendercheck_allocations"):
            path = self.root/name
            path.write_bytes(b"modified")
            with self.assertRaisesRegex(RuntimeError, "Binaries changed"):
                proof.finish()
            path.write_bytes(name.encode())

    def test_import_controls_are_distinct_and_checkout_relative(self):
        def rejected(folder, spec):
            return dict(rejection="ASSET_HASH", exit=2, command=["bin/robot_import", folder, spec])
        a = rejected("runs/test", "runs/test/rig.json")
        b = rejected("runs/test", "docs/agents/default-robot-spec.json")
        import_rejections([a, b])
        for invalid in ([a], [b, b], [a, a], [dict(a, exit=0), b], [a, dict(b, exit=1)],
                        [rejected(str(self.root), str(self.root/"rig.json")),
                         rejected(str(self.root), b["command"][2])]):
            with self.assertRaises(RuntimeError):
                import_rejections(invalid)

    def test_replay_rejects_missing_or_inconsistent_contact_history(self):
        def sample(tick):
            foot = dict(planted=True, gap_mm=-tick/100, impulse_ns=22.47)
            return dict(tick=tick, feet=[foot, dict(foot)])
        record = dict(samples=[sample(tick) for tick in range(90, 151)], motion_tick=120,
                      robot_inputs=dict(ticks=120), robot=dict(speed_m_s=2.25),
                      contacts=122, peak_mm=1.5, peak_tick=150)
        verify_repro(record)
        for override in (dict(contacts=121), dict(peak_tick=149), dict(peak_mm=1.4),
                         dict(samples=record["samples"][::-1]), dict(robot_inputs=dict(ticks=119))):
            with self.assertRaises(RuntimeError):
                verify_repro(dict(record, **override))
        for bad in (dict(impulse_ns=0.), dict(gap_mm=None), dict(gap_mm=float("nan")), dict(gap_mm=5.1)):
            record["samples"][4] = sample(94)
            record["samples"][4]["feet"][1].update(bad)
            with self.assertRaises(RuntimeError):
                verify_repro(record)

    def test_warm_edits_match_individual_ipc_events_and_return_to_base(self):
        applied, samples = [], []
        for i in range(30):
            digest = "base" if i % 2 else f"edit-{i}"
            applied.append(dict(op_id=f"spawn-{i}", ipc_changes=i+1, revision=23+i,
                                code="OK", world_hash=digest))
            samples.append(dict(kind="undo" if i % 2 else "place", revision=[23+i, digest], pixels=21000))
        check_edits(samples, (22, "base"), applied)
        for key, value in (("revision", 24), ("world_hash", "base"), ("ipc_changes", 0), ("op_id", "x")):
            with self.assertRaises(RuntimeError):
                check_edits(samples, (22, "base"), [dict(applied[0], **{key: value})]+applied[1:])
        for index, digest in ((0, "edit-2"), (1, "edit-0")):
            records, events = samples.copy(), applied.copy()
            records[index] = dict(records[index], revision=[23+index, digest])
            events[index] = dict(events[index], world_hash=digest)
            with self.assertRaises(RuntimeError):
                check_edits(records, (22, "base"), events)

    def test_p95_requires_complete_finite_sample_set(self):
        data = dict(samples=[dict(ms=n) for n in range(1, 31)], p95_ms=29)
        def save_and_check(report):
            (self.root/"results.json").write_text(json.dumps(report))
            return series(self.root, "ms", 30)
        self.assertEqual(save_and_check(data), data)
        for report in (dict(data, p95_ms=28), dict(data, samples=data["samples"][:-1]),
                       dict(data, samples=[dict(ms=0)]+data["samples"][1:])):
            with self.assertRaisesRegex(RuntimeError, "Timing failure"):
                save_and_check(report)

    def test_desktop_requires_both_observers_and_zero_transient_windows(self):
        names = ["X11", "KWin/Wayland"]
        counts = {name: dict(before=0, during_max=0, after=0) for name in names}
        audit = dict(backend="native", during_samples=1, new_wind_windows=0, launcher_exit=0,
                     sources=names, wind_engine_windows=counts, nonempty_client_lists=names)
        desktop(audit)
        for update in (dict(during_samples=0), dict(nonempty_client_lists=names[:1]),
                       dict(backend="nested"), dict(launcher_exit=3)):
            with self.assertRaises(RuntimeError):
                desktop(dict(audit, **update))
        counts[names[1]]["during_max"] = 1
        with self.assertRaises(RuntimeError):
            desktop(audit)


if __name__ == "__main__":
    unittest.main()
