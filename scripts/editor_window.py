"""Use native offscreen frames by default. Only an explicit manual session may use X11."""
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess as sp
import sys
import tempfile
import time

import numpy as np
from PIL import Image

from headless_window import require_nested, without_display
from verify_gpu import check, save, sha
from window_probe import FrameSource, Window

CLOCK = time.monotonic_ns
EXAMPLE = Path("examples/editor")
AREA = np.s_[82:470, 225:925]
POND = np.s_[180:347, 549:848]


def ms(start):
    return (CLOCK() - start) / 1e6


def decoded(path):
    with Image.open(path) as image:
        return np.array(image.convert("RGB"))


def changed(a, b, region=AREA):
    return int(np.count_nonzero(np.any(a[region] != b[region], axis=2)))


def revision(state):
    return state["revision"], state["world_hash"]


def exact(a, b):
    return np.array_equal(a[AREA], b[AREA])


def safe_gpu(report, validated=True):
    check(report["validation_errors"] == report["validation_warnings"] == report["sync_errors"] == 0,
          "Graphics validation failure")
    check(report["validate_sync"] == validated and report["budget_checks"] > 0 and
          report["vram_peak_bytes"] <= 4 * 1024**3 and
          report["vram_budget_bytes"] - report["vram_used_bytes"] >= 1024**3 and
          report["budget_source"] == "VK_EXT_memory_budget", "Inactive guards or VRAM overrun")


class Gestures:
    def drag(self, path, button=1, delay=.073, before_release=None):
        self.pointer(*path[0])
        time.sleep(delay)
        self.pointer(*path[0], "down", button)
        for point in path[1:]:
            time.sleep(delay)
            self.pointer(*point, button=button, held=True)
        time.sleep(delay)
        if before_release:
            before_release()
        self.pointer(*path[-1], "up", button, True)


class Client(Window, Gestures):
    """X11 core events are delivered via SDL's native X11 driver, including during CPU presentation."""
    def __init__(self, process, height):
        super().__init__(process)
        self.height = height
        self.width = height * 16 // 9
        self.inputs = []

    def raw(self):
        from Xlib import X
        check(self.process.poll() is None, "Editor exited before window verification")
        if self.window is None:
            self.find()
        if self.window is None or self.window.get_attributes().map_state != X.IsViewable:
            return None
        states = self.window.get_full_property(self.state, X.AnyPropertyType)
        if states and self.hidden in states.value:
            return None
        size = self.window.get_geometry()
        if (size.width, size.height) != (self.width, self.height) or size.depth not in (24, 32):
            return None
        image = self.window.get_image(0, 0, self.width, self.height, X.ZPixmap, 0xffffffff)
        check(image and image.depth in (24, 32) and len(image.data) == 4*self.width*self.height,
              "Window must be a mapped 24/32 bit drawable")
        return image.data

    def pixels(self):
        data = self.raw()
        if data is not None:
            rgb = np.frombuffer(data, np.uint8).reshape(self.height, self.width, 4)[:, :, 2::-1]
            if rgb[0].any() and rgb[-1].any():
                return rgb
        return None

    def shortcut(self, *names):
        self.inputs.append({"ns": CLOCK(), "keys": list(names)})
        super().shortcut(*names)

    def focus_cycle(self):
        from Xlib import X, protocol
        # Notify only our client. Never move the desktop pointer or change
        # the user's keyboard focus to exercise a repeated click.
        for event in (protocol.event.FocusOut, protocol.event.FocusIn):
            self.inputs.append({"ns": CLOCK(), "focus": event is protocol.event.FocusIn})
            self.window.send_event(event(window=self.window, mode=X.NotifyNormal,
                                         detail=X.NotifyNonlinear), event_mask=X.FocusChangeMask)
            self.display.sync()
            time.sleep(.105)

    def pointer(self, x, y, action="move", button=1, held=False):
        from Xlib import X, protocol
        x, y = round(x * self.height / 540), round(y * self.height / 540)
        self.inputs.append({"ns": CLOCK(), "pointer": [x, y], "action": action,
                            "button": button, "held": held})
        event, mask = {"move": (protocol.event.MotionNotify, X.PointerMotionMask),
                       "down": (protocol.event.ButtonPress, X.ButtonPressMask),
                       "up": (protocol.event.ButtonRelease, X.ButtonReleaseMask)}[action]
        self.window.send_event(event(time=X.CurrentTime, root=self.root, window=self.window,
                                     child=X.NONE, root_x=x, root_y=y, event_x=x, event_y=y,
                                     state=(X.Button1Mask << (button-1)) if held else 0,
                                     same_screen=1, detail=0 if action == "move" else button),
                               event_mask=mask)
        self.display.sync()

    def click(self, x, y, button=1, delay=.036):
        self.pointer(x, y)
        time.sleep(delay)
        self.pointer(x, y, "down", button)
        time.sleep(delay)
        self.pointer(x, y, "up", button, True)
        time.sleep(delay)


class NativeClient(FrameSource, Gestures):
    """Feed the same editor gestures over stdin. No X connection or desktop image reads."""
    def __init__(self, process, height, output):
        self.process, self.height, self.output = process, height, output
        self.width = height * 16 // 9
        self.inputs = []
        self.sequence = 0
        self.offset = 0

    def frame(self):
        check(self.process.poll() is None, f"Editor exited before frame read: {self.process.returncode}")
        try:
            data = (self.output/"frame.rgba").read_bytes()
        except FileNotFoundError:
            return None
        check(len(data) == 8 + 4*self.width*self.height, "Incomplete offscreen frame")
        return int.from_bytes(data[:8], sys.byteorder), memoryview(data)[8:]

    def pixels(self):
        frame = self.frame()
        if frame is not None:
            return np.frombuffer(frame[1], np.uint8).reshape(self.height, self.width, 4)[:, :, :3]
        return None

    def send(self, gesture=None, **event):
        self.inputs.append({"ns": CLOCK(), "sent": event, **(gesture or {})})
        self.process.stdin.write(json.dumps(event)+"\n")
        self.process.stdin.flush()
        # Acknowledge actual processing, including the frame that applied any
        # deferred ImGui action. Never use a guessed sleep as a success signal.
        deadline = time.monotonic() + 8
        with (self.output/"events.jsonl").open("rb") as events:
            events.seek(self.offset)
            while time.monotonic() < deadline:
                line = events.readline()
                if line.endswith(b"\n"):
                    self.offset = events.tell()
                    row = json.loads(line)
                    if row.get("step") == self.sequence:
                        self.sequence += 1
                        check(row["input"] == event and row["code"] == "OK", f"Failed input: {row}")
                        return row
                else:
                    events.seek(self.offset)
                    check(self.process.poll() is None, "Editor exited before input receipt")
                    time.sleep(.002)
        raise TimeoutError(f"Missing editor receipt for {event}")

    def shortcut(self, *names):
        key = "+".join({"Control_L": "ctrl", "Shift_L": "shift"}.get(k, k.lower()) for k in names)
        self.send({"keys": list(names)}, event="key", key=key)

    def focus_cycle(self):
        for focused in (False, True):
            self.send({"focus": focused}, event="focus", focused=focused)

    def point(self, x, y):
        return {"x": round(x * self.height / 540), "y": round(y * self.height / 540)}

    def pointer(self, x, y, action="move", button=1, held=False):
        pos = self.point(x, y)
        gesture = {"pointer": list(pos.values()), "action": action, "button": button, "held": held}
        if action != "move":
            pos["button"] = button
        self.send(gesture, event=action, **pos)

    def click(self, x, y, button=1, delay=.036):
        pos = self.point(x, y)
        gesture = {"pointer": list(pos.values()), "action": "click", "button": button}
        if button in (4, 5):
            self.send(gesture, event="wheel", **pos, delta=1 if button == 4 else -1)
        else:
            self.send(gesture, event="click", **pos, button=button)

    def close(self):
        if self.process.poll() is None:
            self.send(event="end")


class Proof:
    def __init__(self, folder, binaries, *, visible=False, swapchain=False):
        self.native = not (visible or swapchain)
        self.swapchain = swapchain
        self.out, self.bin = folder, binaries
        self.out.mkdir(parents=True, exist_ok=False)
        self.events = []
        self.hashes = self.binaries()
        self.env = dict(os.environ, SDL_VIDEO_DRIVER="x11", SDL_VIDEO_X11_XINPUT2="0",
                        VK_LAYER_PATH=str(Path(".cache/deps/validation/share/vulkan/explicit_layer.d").resolve()))

        if self.native:
            self.env = dict(without_display(self.env), SDL_VIDEO_DRIVER="dummy")
        elif swapchain:
            require_nested(self.env)

    def binaries(self):
        return {name: sha(self.bin/name) for name in ("wind_editor", "rendercheck", "worldctl", "ball_tests")}

    def run(self, tool, *args, expected=0, code=None, timeout=15):
        check(tool != "wind_editor" or "--headless" in args, "Missing --headless")
        env = dict(without_display(self.env), SDL_VIDEO_DRIVER="dummy") if tool == "wind_editor" else self.env
        cmd = [str(self.bin/tool), *map(str, args)]
        start = CLOCK()
        result = sp.run(cmd, capture_output=True, text=True, env=env, timeout=timeout)
        elapsed = ms(start)
        entry = {"command": cmd, "exit": result.returncode, "ms": elapsed, "start_ns": start}
        self.events.append(entry)
        if result.returncode == 4 and expected != 4:
            entry["stdout"] = result.stdout
            raise SystemExit(4)
        check(result.returncode == expected, f"{cmd} exited {result.returncode}: {result.stderr[:480]}")
        if tool == "ball_tests":
            entry.update(stdout=result.stdout, stderr=result.stderr)
            return entry
        data = json.loads(result.stdout)
        entry.update({k: data[k] for k in ("code", "revision", "world_hash") if k in data})
        check(data["exit_code"] == expected and (not code or data["code"] == code), str(entry))
        return data

    def capture(self, scene, folder, *args, tick=0):
        report = self.run("rendercheck", "capture", scene, "--tick", tick, "--validate",
                          "--out", folder, *args)
        check(report == json.loads((folder/"report.json").read_text()), "Stale rendercheck report")
        safe_gpu(report)
        check(report["tick"] == tick and len(report["views"]) == 3, "Missing fixed-tick views")
        return report, decoded(folder/"view-0/rgb.png")

    def finish(self):
        save(self.out/"commands.json", {"binary_sha256": self.hashes, "commands": self.events})
        check(self.hashes == self.binaries(), "Binaries changed during the proof")


class Editor:
    def __init__(self, proof, folder, scene, *args, height=540, validate=True, endpoint=None):
        self.proof, self.directory = proof, folder
        self.validate = validate
        self.ipc = endpoint or folder/"editor.sock"
        self.height = height
        self.cmd = list(map(str, (proof.bin/"wind_editor", scene, "--watch", "--ipc", self.ipc,
                                  "--height", height, *args)))
        if validate:
            self.cmd.append("--validate")

    def __enter__(self):
        self.directory.mkdir(exist_ok=True, parents=True)
        self.stderr = (self.directory/"editor.stderr").open("w")
        self.live = None
        if self.proof.native:
            self.live = tempfile.TemporaryDirectory(prefix="wind-frames-", dir="/dev/shm")
            self.output = Path(self.live.name)/"native"
            self.cmd.extend(["--headless", "--script", "-", "--out", str(self.output)])
        self.start = CLOCK()
        env = require_nested(self.proof.env) if self.proof.swapchain else self.proof.env
        self.process = sp.Popen(self.cmd, env=env, stdout=sp.PIPE, stderr=self.stderr,
                                stdin=sp.PIPE if self.live else sp.DEVNULL, text=True)
        self.window = (NativeClient(self.process, self.height, self.output) if self.live
                       else Client(self.process, self.height))
        try:
            self.window.wait(lambda p: np.ptp(p) > 160, timeout=20)
            check(stat.S_IMODE(self.ipc.stat().st_mode) == 0o600, "IPC is not private")
            self.wait(lambda d: d["presented_frames"] >= 3)
            return self
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise

    def state(self):
        cmd = [self.proof.bin/"worldctl", "--ipc", self.ipc, "status"]
        return json.loads(sp.check_output(cmd, env=self.proof.env, timeout=6))

    def wait(self, predicate, timeout=7):
        until = time.monotonic()+timeout
        last = None
        while time.monotonic() < until:
            last = self.state()
            if predicate(last):
                return last
            time.sleep(.007)
        raise TimeoutError(f"Unmet editor condition, last state {last}")

    def command(self, name, rev, expected=0, code=None):
        args = [] if rev is None else ["--if-revision", rev]
        return self.proof.run("worldctl", "--ipc", self.ipc, "apply", name, *args,
                              expected=expected, code=code)

    def stable(self, name, predicate=lambda p: True):
        # A status response can precede presentation of that same frame.
        state = self.state()
        if state["gpu_paused"]:
            time.sleep(.085)
        else:
            self.wait(lambda d: d["presented_frames"] >= state["presented_frames"] + 3)
        frame = self.window.wait(predicate)
        Image.fromarray(frame).save(self.directory/f"{name}.png")
        save(self.directory/f"{name}.json", self.state())
        return frame

    def __exit__(self, kind, value, tb):
        try:
            if self.process.poll() is None and self.ipc.exists() and (self.live or self.window.window):
                status = self.state()
                if status["dirty"]:
                    if not status["close_pending"]:
                        self.window.shortcut("Escape")
                        self.wait(lambda d: d["close_pending"])
                    # The normal close prompt owns input, including in software mode.
                    self.window.click(480, 294, delay=.056)
                    self.process.wait(timeout=8)
            if kind is None or not self.live:
                self.window.close()
            try:
                out, _ = self.process.communicate(timeout=10)
            except sp.TimeoutExpired:
                self.process.terminate()
                self.process.wait(timeout=5)
                raise
            entry = {"command": self.cmd, "exit": self.process.returncode, "start_ns": self.start,
                     "ms": ms(self.start), "inputs": self.window.inputs}
            self.proof.events.append(entry)
            check(self.process.returncode == 0, f"Editor failed, see {self.directory}/editor.stderr")
            report = json.loads(out)
            save(self.directory/"editor.json", report)
            safe_gpu(report, self.validate)
            if self.live:
                check(report["render_target"] == "offscreen" and report["clipped"] == 0 and
                      report["script_steps"] == self.window.sequence, "Incomplete native editor run")
            check(not self.ipc.exists(), "Leaked Unix socket")
        finally:
            if self.process.poll() is None:
                self.process.terminate()
                self.process.wait(timeout=5)
            self.stderr.close()
            if self.live:
                try:
                    if self.output.exists():
                        (self.output/"frame.rgba").unlink(missing_ok=True)
                        shutil.copytree(self.output, self.directory/"native")
                finally:
                    self.live.cleanup()
