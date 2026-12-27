"""Observe and exercise only the mapped X11 client owned by the launched editor."""

from pathlib import Path
import subprocess
import time

import numpy as np
from PIL import Image

from headless_window import require_nested


class FrameSource:
    def wait(self, predicate, timeout=5.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            image = self.pixels()
            if image is not None and predicate(image):
                return image
            time.sleep(0.002)
        raise TimeoutError("Expected pixels never appeared in the editor frame")


class Window(FrameSource):
    def __init__(self, process):
        from Xlib import display
        self.process = process
        self.display = display.Display()
        self.window = None
        self.root = self.display.screen().root
        self.clients = self.display.intern_atom("_NET_CLIENT_LIST")
        self.pid = self.display.intern_atom("_NET_WM_PID")
        self.state = self.display.intern_atom("_NET_WM_STATE")
        self.hidden = self.display.intern_atom("_NET_WM_STATE_HIDDEN")

    def find(self):
        from Xlib import X, error
        names = self.root.get_full_property(self.clients, X.AnyPropertyType)
        # gamescope's XWM does not publish an EWMH client list. The private
        # root still exposes the SDL client and its process ID.
        clients = names.value if names else (w.id for w in self.root.query_tree().children)
        for xid in clients:
            try:
                client = self.display.create_resource_object("window", int(xid))
                pid = client.get_full_property(self.pid, X.AnyPropertyType)
                if pid and pid.value[0] == self.process.pid and client.get_wm_name() == "Wind Engine":
                    self.window = client
                    return
            except error.BadWindow:
                continue

    def pixels(self):
        from Xlib import X
        if self.process.poll() is not None:
            out, err = self.process.communicate()
            raise RuntimeError(f"Editor exited before window verification: {out} {err}")
        if self.window is None:
            self.find()
        if self.window is None or self.window.get_attributes().map_state != X.IsViewable:
            return None
        states = self.window.get_full_property(self.state, X.AnyPropertyType)
        if states and self.hidden in states.value:
            return None
        size = self.window.get_geometry()
        if (size.width, size.height) != (960, 540):
            return None
        image = self.window.get_image(0, 0, size.width, size.height, X.ZPixmap, 0xffffffff)
        if not image or image.depth not in (24, 32):
            raise RuntimeError("Need a 24/32-bit X11 drawable")
        frame = np.frombuffer(image.data, np.uint8).reshape(540, 960, 4)[:, :, 2::-1]
        # A newly mapped X11 client may still be sliding into view. Both
        # calibration shots have a lit sky edge and a lit terrain edge.
        if not frame[0].any() or not frame[-1].any():
            return None
        return frame

    def shortcut(self, *names):
        from Xlib import X, XK, protocol
        # Send directly to this client's own event queue, never to the desktop focus.
        if self.window is None or self.process.poll() is not None:
            raise RuntimeError("Editor shortcut requires a live client")
        keys = [self.display.keysym_to_keycode(XK.string_to_keysym(n)) for n in names]
        if not all(keys):
            raise RuntimeError(f"Unmapped X11 shortcut: {names}")
        for event, order, mask in [(protocol.event.KeyPress, keys, X.KeyPressMask),
                                   (protocol.event.KeyRelease, keys[::-1], X.KeyReleaseMask)]:
            for key in order:
                self.window.send_event(event(time=X.CurrentTime, root=self.root, window=self.window,
                                             child=X.NONE, root_x=1, root_y=1, event_x=1, event_y=1,
                                             state=0, same_screen=1, detail=key), event_mask=mask)
        self.display.sync()

    def close(self):
        from Xlib import X, protocol
        if self.window and self.process.poll() is None:
            event = protocol.event.ClientMessage(
                window=self.window,
                client_type=self.display.intern_atom("WM_PROTOCOLS"),
                data=(32, [self.display.intern_atom("WM_DELETE_WINDOW"), X.CurrentTime, 0, 0, 0]),
            )
            self.window.send_event(event, event_mask=X.NoEventMask)
            # Complete a round trip before closing the X connection.
            self.display.sync()
        self.display.close()


def record(bin_dir, folder, env, *args):
    """Early 2 s visual check. FFmpeg only encodes CPU copies of the mapped window."""
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=False)
    command = [Path(bin_dir) / "wind_editor", *args, "--validate", "--frames", "600"]
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=require_nested(env)) as editor:
        window = Window(editor)
        try:
            window.wait(lambda p: np.ptp(p) > 160 and np.max(p[500:520, 20:220]) > 180)
            start = time.perf_counter()
            frames = []
            for index in range(48):
                remaining = start + index / 24 - time.perf_counter()
                if remaining > 0:
                    time.sleep(remaining)
                frame = window.wait(lambda _: True, timeout=.25)
                frames.append(frame.tobytes())
        finally:
            window.close()
            try:
                out, err = editor.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                editor.terminate()
                raise
            (folder / "window.json").write_bytes(out)
            (folder / "window.stderr").write_bytes(err)
            if editor.returncode != 0:
                raise RuntimeError(err.decode())
    if len(set(frames)) < 36:
        raise RuntimeError("Window animation is inactive")
    Image.frombytes("RGB", (960, 540), frames[0]).save(folder / "first.png")
    Image.frombytes("RGB", (960, 540), frames[24]).save(folder / "middle.png")
    subprocess.run(["ffmpeg", "-v", "error", "-hwaccel", "none", "-f", "rawvideo", "-pixel_format", "rgb24",
                    "-video_size", "960x540", "-framerate", "24", "-i", "-",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "17", folder / "window.mp4"],
                   input=b"".join(frames), check=True)
    print(f"{len(set(frames))} distinct displayed frames")
