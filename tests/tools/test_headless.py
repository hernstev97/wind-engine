"""Offline geometry, desktop isolation and failure propagation. No graphics library or display."""

import json
import os
from pathlib import Path
import signal
import subprocess as sp
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/"scripts"))
from editor_layout import inspect_layout, verify_traces
from headless_window import Desktop, check_isolation, require_nested, without_display


class Headless(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.layout = self.root/"layout.json"
        self.item = {"id": 71, "type": "tile", "label": "Holzsteg (6 Bohlen)",
                     "rect": [24, 195, 234, 236], "text_rect": [66, 208, 218, 223], "clipped": False}
        self.panel = {"id": 61, "label": "Bauwerkzeuge", "rect": [14, 71, 246, 328],
                      "clip_rect": [15, 72, 245, 327], "widgets": [self.item]}
        self.frame = {"frame": 0, "clipped": 0, "panels": [self.panel]}
        self.data = {"schema": 1, "width": 960, "height": 540, "frames": [self.frame],
                     "status": "PASS", "clipped": 0}

    def gate(self, code):
        self.layout.write_text(json.dumps(self.data))
        run = sp.run([sys.executable, "-B", ROOT/"scripts/preflight_visual.py", "--layout", self.layout],
                     capture_output=True, text=True, timeout=15)
        self.assertEqual(run.returncode, code, run.stdout+run.stderr)
        result = json.loads(run.stdout)
        self.assertEqual(result["exit_code"], code)
        return result

    def test_right_and_bottom_clipping_then_intact(self):
        self.item["clipped"] = True
        self.frame["clipped"] = self.data["clipped"] = 1
        self.data["status"] = "FAIL"
        for right, bottom in ((217, 327), (245, 222)):
            self.panel["clip_rect"][2:] = [right, bottom]
            result = self.gate(3)
            self.assertEqual(result["layout"]["examples"][0]["label"], self.item["label"])
        self.panel["clip_rect"][2:] = [245, 327]
        self.item["clipped"] = False
        self.frame["clipped"] = self.data["clipped"] = 0
        self.data["status"] = "PASS"
        self.assertEqual(self.gate(0)["layout"]["widgets"], 1)

    def test_recompute_instead_of_trusting_pass(self):
        # The panel fits but the tile itself clips one pixel of text.
        self.item["rect"][2] = 217
        self.assertIn("clipping flag", self.gate(2)["error"])

    def test_reject_stale_frames_invalid_geometry_and_missing_ids(self):
        for target, key, invalid in ((self.frame, "frame", 1), (self.item, "id", 0),
                                     (self.item, "text_rect", None), (self.data, "clipped", 1),
                                     (self.panel, "widgets", [self.item, self.item]),
                                     (self.item, "rect", [24, 0, float("nan"), 236]),
                                     (self.panel, "rect", [0, 0, 246, 541])):
            with self.subTest(key=key):
                original = target[key]
                target[key] = invalid
                self.layout.write_text(json.dumps(self.data))
                with self.assertRaises(ValueError):
                    inspect_layout(self.layout)
                target[key] = original

    def test_host_display_and_fake_markers_cannot_authorize_sdl(self):
        env = dict(DISPLAY="localhost:99", WIND_NESTED_X11="localhost:99", SDL_VIDEO_DRIVER="x11",
                   WAYLAND_DISPLAY="wayland-fake", WAYLAND_SOCKET="3", XAUTHORITY="unused",
                   XDG_ACTIVATION_TOKEN="unused", DBUS_SESSION_BUS_ADDRESS="unused", VK_LAYER_PATH="layers")
        self.assertEqual(without_display(env), {"VK_LAYER_PATH": "layers"})
        with self.assertRaises(RuntimeError):
            require_nested(env)
        env.pop("WAYLAND_DISPLAY")
        env.pop("WAYLAND_SOCKET")
        with self.assertRaises(RuntimeError):
            require_nested(env)
        env.update(DISPLAY=":999999999", WIND_NESTED_X11=":999999999")
        with self.assertRaises(OSError):
            require_nested(env)

    def test_require_separate_abstract_x11_files_and_runtime_sockets(self):
        outer = {"network": 1, "x11": 2, "runtime": 3}
        inner = {"network": 4, "x11": 5, "runtime": 6}
        check_isolation(outer, inner)
        for key in outer:
            for value in (outer[key], None):
                with self.subTest(key=key, value=value), self.assertRaises(RuntimeError):
                    check_isolation(outer, {**inner, key: value})
        with self.assertRaises(RuntimeError):
            check_isolation({}, inner)

    def test_kwin_remembers_distinct_clients_without_private_titles(self):
        # Two tasks from the same process, including a non-window startup item.
        # Both must trip the title guard. Only anonymous details may be logged.
        rows = [{None: "Wind Engine", "WinIdList": ["first"], "IsWindow": True},
                {None: "Wind Engine private caption", "WinIdList": ["second"], "IsStartup": True},
                {None: "Unrelated task"}]

        class Tasks:
            def index(self, row, column):
                self.row = row
                return self

            def data(self, role=None):
                return os.getpid() if role == "AppPid" else rows[self.row].get(role)

        audit = Desktop.__new__(Desktop)
        audit.model, audit.details, audit.nonempty = Tasks(), {}, set()
        audit.roles = {key: key for key in ("AppPid", "WinIdList", "IsStartup", "IsWindow")}
        found = audit.wayland_clients(0, len(rows))
        self.assertEqual(len(found), 2)
        self.assertEqual(list(audit.details.values()), [
            {"exact_title": True, "window": True, "startup": False, "process": "other"},
            {"exact_title": False, "window": False, "startup": True, "process": "other"}])

    def test_receipt_must_match_the_sent_input_and_frame(self):
        native = self.root/"native"
        native.mkdir()
        second = dict(self.frame, frame=1)
        (native/"layout.json").write_text(json.dumps(dict(self.data, frames=[self.frame, second])))
        report = {"output": "trace", "render_target": "offscreen", "exit_code": 0, "editor_frames": 2,
                  "script_steps": 1, "width": 960, "height": 540}
        for path in (native/"report.json", self.root/"editor.json"):
            path.write_text(json.dumps(report))
        event = {"event": "key", "key": "w"}
        commands = [{"command": ["wind_editor", "--headless", "--out", "trace"], "exit": 0,
                     "inputs": [{"sent": event}]}]
        row = {"step": 0, "input": event, "event": "key", "world_hash": "draft", "code": "OK",
               "action": "panel_path", "frame": 1, "action_frame": 1}
        log = native/"events.jsonl"
        log.write_text(json.dumps(row)+"\n")
        verify_traces(self.root, commands)
        for change in ({"input": dict(event, key="e")}, {"frame": 2}, {"action_frame": 0},
                       {"action": "miss"}):
            with self.subTest(change=change):
                log.write_text(json.dumps(dict(row, **change))+"\n")
                with self.assertRaises(ValueError):
                    verify_traces(self.root, commands)
        log.write_text("")
        with self.assertRaises(ValueError):
            verify_traces(self.root, commands)

    def test_native_child_has_no_display_and_propagates_exit(self):
        report = self.root/"audit.json"
        child = """import os, sys
from pathlib import Path
assert not {'WAYLAND_SOCKET', 'WAYLAND_DISPLAY', 'DISPLAY', 'XAUTHORITY'} & os.environ.keys()
assert os.environ['SDL_VIDEO_DRIVER'] == 'dummy'
assert os.stat(os.environ['XDG_RUNTIME_DIR']).st_mode & 0o777 == 0o700
config = Path(os.environ["XDG_CONFIG_HOME"])
assert config.parent == Path(os.environ["XDG_RUNTIME_DIR"])
assert config.stat().st_mode & 0o777 == 0o700 and not any(config.iterdir())
print(config)
sys.exit(7)
"""
        env = dict(without_display(os.environ), XDG_CONFIG_HOME=str(self.root))
        result = sp.run([sys.executable, "-B", ROOT/"scripts/headless_window.py", "--native",
                         "--report", report, "--", sys.executable, "-c", child], env=env,
                        capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 7, result.stderr)
        self.assertFalse(Path(result.stdout.splitlines()[0]).exists())
        audit = json.loads(report.read_text())
        self.assertEqual(audit["launcher_exit"], 7)
        self.assertEqual(audit["sources"], [])
        self.assertGreater(audit["during_samples"], 0)

    def test_interrupted_audit_stops_the_isolated_process(self):
        report = self.root/"audit.json"
        ready = self.root/"started"
        child = """import os, sys, time
from pathlib import Path
Path(sys.argv[1]).write_text(f"{os.getpid()} {os.environ['XDG_RUNTIME_DIR']}")
time.sleep(12)
"""
        with sp.Popen([sys.executable, "-B", ROOT/"scripts/headless_window.py", "--native",
                       "--report", report, "--", sys.executable, "-c", child, ready],
                      env=without_display(os.environ), stderr=sp.PIPE, text=True) as wrapper:
            try:
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and not (ready.exists() and ready.stat().st_size):
                    time.sleep(.01)
                pid, runtime = ready.read_text().split(" ", 1)
            finally:
                wrapper.terminate()
                _, log = wrapper.communicate(timeout=6)
            self.assertEqual(wrapper.returncode, 128 + signal.SIGTERM, log)
        audit = json.loads(report.read_text())
        self.assertEqual(audit["interrupted_by"], signal.SIGTERM)
        self.assertEqual(audit["launcher_exit"], -signal.SIGTERM)
        self.assertFalse((Path("/proc")/pid).exists())
        self.assertFalse(Path(runtime).exists())


if __name__ == "__main__":
    unittest.main()
