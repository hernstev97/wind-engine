#!/usr/bin/env python3
"""Run a swapchain test in private gamescope Xwayland, or audit a display-free command."""

import argparse
from contextlib import contextmanager, suppress
import json
import os
from pathlib import Path
import re
import signal
import socket
import struct
import subprocess as sp
import sys
import tempfile

GAMESCOPE = Path("/usr/bin/gamescope")
BWRAP = Path("/usr/bin/bwrap")
LAVAPIPE = Path("/usr/share/vulkan/icd.d/lvp_icd.json")


def without_display(source):
    env = source.copy()
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XAUTHORITY", "XDG_SESSION_TYPE",
                "SDL_VIDEODRIVER", "SDL_VIDEO_DRIVER", "DBUS_SESSION_BUS_ADDRESS", "GAMESCOPE_WAYLAND_DISPLAY",
                "WIND_NESTED_X11", "WIND_OUTER_DISPLAY_IDS", "XDG_ACTIVATION_TOKEN", "DESKTOP_STARTUP_ID"):
        env.pop(key, None)
    return env


def display_ids():
    # X11 can also connect through an abstract Unix socket. A private mount
    # alone cannot hide those sockets. They belong to the network namespace.
    ids = {"network": os.stat("/proc/self/ns/net").st_ino}
    for key, path in (("x11", "/tmp/.X11-unix"), ("runtime", "/run/user")):
        ids[key] = os.stat(path).st_dev if os.path.isdir(path) else None
    return ids


def check_isolation(outer, inner):
    if (not isinstance(outer, dict) or outer.keys() != inner.keys() or
            any(inner[k] is None or outer[k] == inner[k] for k in inner)):
        raise RuntimeError("Host display sockets are not isolated")


def require_nested(env):
    """Check the actual X listener before spawning any window, even for imported helpers."""
    name = env.get("DISPLAY", "")
    if not re.fullmatch(r":[0-9]+", name) or env.get("WAYLAND_DISPLAY") or env.get("WAYLAND_SOCKET"):
        raise RuntimeError("Need a private gamescope X11 display")
    with socket.socket(socket.AF_UNIX) as peer:
        peer.settimeout(2)
        peer.connect("/tmp/.X11-unix/X" + name[1:])
        pid = struct.unpack("3i", peer.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))[0]
    process = Path("/proc") / str(pid)
    args = (process / "cmdline").read_bytes().split(b"\0")
    if (not (process / "exe").samefile(GAMESCOPE) or args[1:3] != [b"--backend", b"headless"]
            or env.get("SDL_VIDEO_DRIVER") != "x11"):
        raise RuntimeError("Refusing to start a window outside gamescope --backend headless")
    check_isolation(json.loads(env.get("WIND_OUTER_DISPLAY_IDS", "{}")), display_ids())
    return env


def wind_process(pid, launcher):
    """Classify a client without keeping captions, foreign executable names or PIDs."""
    if type(pid) is not int or not 0 < pid <= 0x7fffffff:
        return None
    proc = Path("/proc") / str(pid)
    with suppress(OSError):
        name = (proc / "exe").readlink().name.removesuffix(" (deleted)")
        if name == "wind_editor":
            return "wind_editor"
        if name.startswith("rendercheck"):
            return "rendercheck"
    if launcher is not None:
        # run() starts a new session. Include helpers, even direct children
        # that have detached into their own process group.
        with suppress(OSError):
            if pid == launcher or os.getpgid(pid) == launcher:
                return "test"
            if f"PPid:\t{launcher}" in (proc / "status").read_text(errors="replace").splitlines():
                return "test"
    return None


class Desktop:
    """Observe the host only. Keep other applications' IDs and captions out of the report."""

    launcher = None

    def __init__(self):
        self.x = self.model = None
        self.sources = []
        self.nonempty = set()
        self.details = {}
        if os.environ.get("DISPLAY"):
            from Xlib import X, display
            self.x = display.Display()
            self.root = self.x.screen().root
            self.clients = self.x.intern_atom("_NET_CLIENT_LIST")
            self.client_pid = self.x.intern_atom("_NET_WM_PID")
            self.root.change_attributes(event_mask=X.SubstructureNotifyMask)
            self.sources.append("X11")
        if os.environ.get("WAYLAND_DISPLAY"):
            if "KDE" not in os.environ.get("XDG_CURRENT_DESKTOP", ""):
                raise RuntimeError("No Wayland window-list observer for this desktop")
            from PySide6.QtCore import QUrl
            from PySide6.QtGui import QGuiApplication
            from PySide6.QtQml import QQmlComponent, QQmlEngine
            # A model only, no QWindow, visible surface, KWin script or keyboard grab.
            self.app = QGuiApplication.instance() or QGuiApplication(["audit", "-platform", "wayland"])
            self.engine = QQmlEngine()
            self.component = QQmlComponent(self.engine)
            self.component.setData(b"import org.kde.taskmanager as Tasks\n"
                                   b"Tasks.TasksModel {groupMode: Tasks.TasksModel.GroupDisabled}", QUrl())
            self.model = self.component.create()
            if self.model is None:
                raise RuntimeError(self.component.errorString())
            self.roles = {v.data().decode(): k for k, v in self.model.roleNames().items()}
            self.sources.append("KWin/Wayland")
            self.app.sync()
        self.before = self.windows()
        self.seen = set()
        self.samples = 0
        self.peak = {source: 0 for source in self.sources}
        if self.model is not None:
            # Also observe clients created and removed between two periodic samples.
            self.model.rowsInserted.connect(self.inserted)
            self.model.dataChanged.connect(self.updated)

    def wayland_clients(self, start, stop):
        found = set()
        if stop > start:
            self.nonempty.add("KWin/Wayland")
        for row in range(start, stop):
            index = self.model.index(row, 0)
            window = bool(index.data(self.roles["IsWindow"]))
            startup = bool(index.data(self.roles["IsStartup"]))
            if not (window or startup):
                continue
            pid = index.data(self.roles["AppPid"])
            ids = index.data(self.roles["WinIdList"])
            key = ("KWin/Wayland", tuple(map(str, ids)) if ids else pid)
            found.add(key)
            self.details[key] = {"exact_title": index.data() == "Wind Engine",
                                 "window": window, "startup": startup,
                                 "process": wind_process(pid, self.launcher) or "other"}
        return found

    def wayland_windows(self, start, stop):
        # The task model includes launches and unrelated clients. Neither
        # counts as a Wind window, regardless of caption or subsequent renames.
        found = set()
        for key in self.wayland_clients(start, stop):
            info = self.details[key]
            if info["window"] and info["process"] != "other":
                found.add(key)
            else:
                del self.details[key]
        return found

    def inserted(self, parent, first, last):
        self.seen.update(self.wayland_windows(first, last+1) - self.before)

    def updated(self, first, last, roles):
        self.seen.update(self.wayland_windows(first.row(), last.row()+1) - self.before)

    def windows(self):
        found = set()
        if self.x:
            from Xlib import X, Xatom, error
            names = self.root.get_full_property(self.clients, X.AnyPropertyType)
            clients = set(map(int, names.value)) if names else {w.id for w in self.root.query_tree().children}
            if clients:
                self.nonempty.add("X11")
            while self.x.pending_events():
                event = self.x.next_event()
                if event.type == X.MapNotify:
                    clients.add(event.window.id)
            for xid in clients:
                try:
                    win = self.x.create_resource_object("window", xid)
                    prop = win.get_full_property(self.client_pid, Xatom.CARDINAL)
                    if (prop and prop.format == 32 and len(prop.value) == 1
                            and wind_process(int(prop.value[0]), self.launcher)):
                        found.add(("X11", xid))
                except error.BadWindow:
                    continue
        if self.model is not None:
            self.app.processEvents()
            found.update(self.wayland_windows(0, self.model.rowCount()))
        return found

    def sample(self):
        current = self.windows()
        self.seen.update(current - self.before)
        for source in self.sources:
            self.peak[source] = max(self.peak[source], sum(s == source for s, _ in current))
        self.samples += 1
        return current

    def finish(self):
        if self.model is not None:
            self.app.sync()
        during = self.samples
        after = self.windows()
        self.seen.update(after - self.before)
        if self.model is not None:
            from PySide6.QtCore import QThreadPool
            self.model.rowsInserted.disconnect(self.inserted)
            self.model.dataChanged.disconnect(self.updated)
            # Plasma decodes window icons asynchronously. Even on cancellation
            # those QPixmap jobs must finish before QGuiApplication goes away.
            QThreadPool.globalInstance().waitForDone()
        if self.x:
            self.x.close()
        counts = {name: {"before": sum(s == name for s, _ in self.before),
                         "during_max": self.peak[name], "after": sum(s == name for s, _ in after)}
                  for name in self.sources}
        return {"sources": self.sources, "during_samples": during, "wind_engine_windows": counts,
                "nonempty_client_lists": sorted(self.nonempty),
                "kwin_matches": list(self.details.values()),
                "before": len(self.before), "after": len(after), "new_wind_windows": len(self.seen)}


def child(command):
    """gamescope does not propagate its primary child's exit code."""
    env = dict(os.environ, SDL_VIDEO_DRIVER="x11", DISABLE_GAMESCOPE_WSI="1")
    env.pop("VK_DRIVER_FILES", None)
    if original := env.pop("WIND_VK_DRIVER_FILES", None):
        env["VK_DRIVER_FILES"] = original
    env.pop("WAYLAND_DISPLAY", None)
    env.pop("WAYLAND_SOCKET", None)
    env["WIND_NESTED_X11"] = env["DISPLAY"]
    result = sp.run(command, env=require_nested(env))
    (Path(env["XDG_RUNTIME_DIR"]) / "child.json").write_text(json.dumps({
        "display": env["DISPLAY"], "exit": result.returncode, "verified_listener": True,
        "isolated_display_sockets": True}))


@contextmanager
def cancellation():
    # The child has its own process group. A signal to the launcher must
    # still stop it and leave an explicitly incomplete host audit.
    pending = []

    def request(number, frame):
        if not pending:
            pending.append(number)

    previous = {s: signal.signal(s, request) for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)}
    try:
        yield pending
    finally:
        for number, handler in previous.items():
            signal.signal(number, handler)


def run(command, report, *, native=False):
    if not command:
        raise ValueError("Missing test command after --")
    if report and report.exists():
        raise ValueError("Use a fresh audit path")
    desktop = Desktop()
    data = {"schema": 1, "backend": "native" if native else "gamescope --backend headless"}
    with cancellation() as interrupted, tempfile.TemporaryDirectory(prefix="wind-display-", dir="/tmp") as directory:
        # A compositor must neither load personal scripts nor log the host's config path.
        config = Path(directory)/"config"
        config.mkdir(mode=0o700)
        env = dict(without_display(os.environ), XDG_RUNTIME_DIR=directory,
                   XDG_CONFIG_HOME=str(config), SDL_VIDEO_DRIVER="dummy")
        if not native:
            # Keep the compositor off the device under test. Restore the original
            # Vulkan driver selection for SDL and rendercheck in child().
            env["WIND_VK_DRIVER_FILES"] = env.get("VK_DRIVER_FILES", "")
            if LAVAPIPE.is_file():
                env["VK_DRIVER_FILES"] = str(LAVAPIPE)
            env.pop("SDL_VIDEO_DRIVER")
            env["WIND_OUTER_DISPLAY_IDS"] = json.dumps(display_ids())
            # Mask host display endpoints for the compositor and all descendants.
            # Leave /dev and the machine-wide GPU lock on their original mounts.
            command = [BWRAP, "--die-with-parent", "--unshare-net", "--bind", "/", "/",
                       "--dev-bind", "/dev", "/dev", "--perms", "1777", "--tmpfs", "/tmp/.X11-unix",
                       "--tmpfs", "/run/user", "--",
                       GAMESCOPE, "--backend", "headless", "-w", "1280", "-h", "720",
                       "-W", "1280", "-H", "720", "--", sys.executable, "-B", Path(__file__).resolve(),
                       "--child", *command]
        process = sp.Popen(command, env=env, start_new_session=True)
        desktop.launcher = process.pid
        try:
            while not interrupted:
                desktop.sample()
                if desktop.seen:
                    raise RuntimeError("A Wind Engine window appeared on the host")
                try:
                    code = process.wait(timeout=.025)
                    break
                except sp.TimeoutExpired:
                    continue
        finally:
            if interrupted or process.poll() is None:
                with suppress(ProcessLookupError):
                    os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=4)
                except sp.TimeoutExpired:
                    pass
                # The command may have exited before one of its subprocesses.
                with suppress(ProcessLookupError):
                    os.killpg(process.pid, signal.SIGKILL)
                process.wait()
            data.update(desktop.finish(), launcher_exit=process.returncode)
            if interrupted:
                data["interrupted_by"] = interrupted[0]
            receipt = Path(directory) / "child.json"
            if not native and receipt.exists():
                data["child"] = json.loads(receipt.read_text())
            if report:
                report.parent.mkdir(parents=True, exist_ok=True)
                report.write_text(json.dumps(data, indent=2) + "\n")
            print(json.dumps(data), file=sys.stderr)
        if desktop.seen:
            raise RuntimeError("Host window audit failed")
        if interrupted:
            return 128 + interrupted[0]
        if not native:
            if code or "child" not in data:
                raise RuntimeError(f"gamescope failed (exit {code}) or missing child receipt")
            code = data["child"]["exit"]
        return code if code >= 0 else 128-code


def isolate_window_tests(output):
    """Re-enter legacy command-line tests once, preserving all arguments."""
    if "WIND_NESTED_X11" in os.environ:
        require_nested(os.environ)
    else:
        command = [sys.executable, "-B", *sys.argv]
        if not any(arg == "--out" or arg.startswith("--out=") for arg in sys.argv):
            command.extend(["--out", output])
        raise SystemExit(run(command, output / "desktop.json"))


def audit_native_tests(output):
    """Only the observer keeps the host environment. The test inherits no display."""
    if os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY") or os.environ.get("WAYLAND_SOCKET"):
        raise SystemExit(run([sys.executable, "-B", *sys.argv], output / "desktop.json", native=True))


def main():
    if sys.argv[1:2] == ["--child"]:
        child(sys.argv[2:])
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--native", action="store_true", help="remove all display connections, no gamescope")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    return run(args.command[1:] if args.command[:1] == ["--"] else args.command,
               args.report, native=args.native)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ImportError, OSError, RuntimeError, ValueError) as error:
        print(error, file=sys.stderr)
        sys.exit(5)
