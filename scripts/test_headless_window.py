"""Exercise the real audit loop against deterministic client metadata, without a display."""

from contextlib import redirect_stderr
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import headless_window as guard


class WindowAudit(unittest.TestCase):
    def audit(self, name, title, *, abort=False, is_window=True):
        # A new row appears only after Desktop has taken its baseline.
        with patch.dict(os.environ, {}, clear=True):
            desktop = guard.Desktop()
        desktop.sources.append("KWin/Wayland")
        desktop.peak["KWin/Wayland"] = 0
        desktop.app = Mock()
        desktop.model = Mock()
        desktop.model.rowCount.return_value = 1
        desktop.roles = dict(AppPid=1, WinIdList=2, IsWindow=3, IsStartup=4)
        row = {None: title, 1: os.getpid(), 2: ["private-window-id"], 3: is_window, 4: not is_window}
        desktop.model.index.return_value.data.side_effect = lambda role=None: row[role]
        with tempfile.TemporaryDirectory() as directory, patch.object(guard, "Desktop", return_value=desktop), \
                redirect_stderr(io.StringIO()):
            # A real /proc/<pid>/exe with the requested basename. This process
            # is outside the launcher's group and never opens a window.
            binary = Path(directory) / name
            shutil.copy("/usr/bin/sleep", binary)
            owner = subprocess.Popen([binary, "15"])
            self.addCleanup(owner.wait)
            self.addCleanup(owner.terminate)
            row[1] = owner.pid
            report = Path(directory) / "audit.json"
            command = [sys.executable, "-c", "import time; time.sleep(2)" if abort else "pass"]
            # The observer's Qt model is simulated, including its teardown.
            with patch.dict(sys.modules, {"PySide6.QtCore": Mock()}):
                if abort:
                    with self.assertRaisesRegex(RuntimeError, "window appeared"):
                        guard.run(command, report, native=True)
                else:
                    self.assertEqual(guard.run(command, report, native=True), 0)
            raw = report.read_text()
            self.assertNotIn(title, raw)
            self.assertNotIn("private-window-id", raw)
            result = json.loads(raw)
            self.assertEqual(result["new_wind_windows"], int(abort))
            self.assertEqual(result["launcher_exit"] < 0, abort)
            return result["kwin_matches"]

    def test_foreign_pr_title(self):
        self.assertEqual(self.audit("browser", "Wind Engine – PR #21"), [])

    def test_editor_aborts_despite_unrelated_title(self):
        self.assertEqual(self.audit("wind_editor", "Untitled", abort=True)[0]["process"], "wind_editor")

    def test_rendercheck_variant_and_startup(self):
        self.audit("rendercheck-debug", "Capture", abort=True)
        self.audit("wind_editor", "Wind Engine", is_window=False)

    def test_missing_and_exited_pid(self):
        for pid in (None, 0, True, -1, 2**32, 2**31-1):
            self.assertIsNone(guard.wind_process(pid, os.getpid()))

    def test_x11_uses_pid_property_only(self):
        with patch.dict(os.environ, {}, clear=True):
            desktop = guard.Desktop()
        desktop.x = Mock()
        desktop.root = Mock()
        desktop.clients, desktop.client_pid = 31, 32
        desktop.root.get_full_property.return_value.value = [123]
        desktop.x.pending_events.return_value = 0
        win = desktop.x.create_resource_object.return_value
        win.get_wm_name.return_value = "Wind Engine – PR #21"
        win.get_full_property.return_value.format = 32
        win.get_full_property.return_value.value = [os.getpid()]
        with patch.dict(sys.modules, {"Xlib": Mock()}):
            self.assertEqual(desktop.windows(), set())
            desktop.launcher = os.getpid()
            self.assertEqual(desktop.windows(), {("X11", 123)})
            win.get_full_property.return_value = None
            self.assertEqual(desktop.windows(), set())
        win.get_wm_name.assert_not_called()

    def test_detached_direct_child(self):
        with subprocess.Popen([sys.executable, "-c", "import time; time.sleep(3)"],
                              start_new_session=True) as child:
            try:
                self.assertEqual(guard.wind_process(child.pid, os.getpid()), "test")
                self.assertIsNone(guard.wind_process(child.pid, None))
            finally:
                child.terminate()


if __name__ == "__main__":
    unittest.main()
