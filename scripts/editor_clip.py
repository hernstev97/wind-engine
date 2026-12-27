"""Record real SDL window pixels at wall-clock speed, with input and state receipts."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import ctypes as c
import hashlib
import json
import shutil
import subprocess as sp
import time

import numpy as np
from Xlib import X

from editor_asset import marker, publish, replace
from editor_window import CLOCK, EXAMPLE, Client, Editor, check, ms, save, sha

RATE, WIDTH, HEIGHT = 30, 1280, 720


def until(start, seconds):
    remaining = seconds - ms(start)/1000
    if remaining > 0:
        time.sleep(remaining)


@contextmanager
def recorder():
    """Read each large ZPixmap in one native reply, avoiding Python socket buffer copies."""
    class Cookie(c.Structure):
        _fields_ = [("sequence", c.c_uint)]

    xcb = c.CDLL("libxcb.so.1")
    free = c.CDLL(None).free
    free.argtypes, free.restype = [c.c_void_p], None
    xcb.xcb_connect.argtypes, xcb.xcb_connect.restype = [c.c_char_p, c.c_void_p], c.c_void_p
    xcb.xcb_disconnect.argtypes, xcb.xcb_disconnect.restype = [c.c_void_p], None
    xcb.xcb_get_image.argtypes = [c.c_void_p, c.c_uint8, c.c_uint32, c.c_int16, c.c_int16,
                                  c.c_uint16, c.c_uint16, c.c_uint32]
    xcb.xcb_get_image.restype = Cookie
    xcb.xcb_get_image_reply.argtypes = [c.c_void_p, Cookie, c.c_void_p]
    xcb.xcb_get_image_reply.restype = c.c_void_p
    xcb.xcb_get_image_data_length.argtypes, xcb.xcb_get_image_data_length.restype = [c.c_void_p], c.c_int
    xcb.xcb_get_image_data.argtypes, xcb.xcb_get_image_data.restype = [c.c_void_p], c.c_void_p
    connection = xcb.xcb_connect(None, None)
    check(connection, "Cannot open the recording display")

    def read(window):
        request = xcb.xcb_get_image(connection, X.ZPixmap, window, 0, 0, WIDTH, HEIGHT, 0xffffffff)
        reply = xcb.xcb_get_image_reply(connection, request, None)
        check(reply, "Cannot read the editor window")
        try:
            length = xcb.xcb_get_image_data_length(reply)
            check(length == 4*WIDTH*HEIGHT, "Unexpected recording dimensions")
            return c.string_at(xcb.xcb_get_image_data(reply), length)
        finally:
            free(reply)

    try:
        yield read
    finally:
        xcb.xcb_disconnect(connection)


def observe(process, count, start):
    observer = Client(process, HEIGHT)
    samples, frames = [], []
    try:
        observer.find()
        with recorder() as read:
            for index in range(count):
                until(start, index/RATE)
                before = CLOCK()
                frame = observer.raw(read)
                after = CLOCK()
                check(frame is not None, "Window hidden during recording")
                frames.append(frame)
                samples.append({"read_ns": [before, after], "time_ms": ((before + after)/2-start)/1e6})
    finally:
        observer.display.close()
    return samples, frames


def encode(path, frames):
    command = ["ffmpeg", "-v", "error", "-f", "rawvideo", "-pixel_format", "bgra",
               "-video_size", f"{WIDTH}x{HEIGHT}", "-framerate", str(RATE), "-i", "-",
               "-c:v", "libx264", "-preset", "fast", "-crf", "16", "-pix_fmt", "yuv420p",
               "-movflags", "+faststart", str(path)]
    with sp.Popen(command, stdin=sp.PIPE) as encoder:
        for frame in frames:
            encoder.stdin.write(frame)
        encoder.stdin.close()
        check(encoder.wait(timeout=45) == 0, "Encoder failure")
    probe = json.loads(sp.check_output(["ffprobe", "-v", "error", "-select_streams", "v:0",
                                        "-count_frames", "-show_streams", "-of", "json", path]))
    stream = probe["streams"][0]
    check(stream["codec_name"] == "h264" and stream["avg_frame_rate"] == f"{RATE}/1" and
          (stream["width"], stream["height"]) == (WIDTH, HEIGHT) and
          int(stream["nb_read_frames"]) == len(frames) and path.stat().st_size < 15000000 and
          abs(float(stream["duration"])-len(frames)/RATE) < .001, "Invalid clip")
    return {"encoder": command, "probe": stream, "sha256": sha(path), "bytes": path.stat().st_size}


def record(proof, name, seconds, prepare, actions):
    folder = proof.out/(name+"-recording")
    folder.mkdir()
    events = []
    with Editor(proof, folder, *prepare(proof, folder), height=HEIGHT, validate=False) as app:
        app.window.pointer(108, 36)
        app.stable("opening")
        with ThreadPoolExecutor(max_workers=1) as pool:
            start = CLOCK()+150000000
            future = pool.submit(observe, app.process, seconds*RATE, start)

            def at(instant, label, action, predicate):
                until(start, instant)
                trigger = ms(start)
                action()
                state = app.wait(predicate, timeout=4)
                events.append({"label": label, "trigger_ms": trigger,
                               "observed_ms": ms(start), "state": state})
                save(folder/"events.json", events)
            actions(app, folder, at)
            samples, frames = future.result()
        check(events[-1]["observed_ms"] < seconds*1000-100, "Action outside recording")
    errors = []
    for index, (sample, frame) in enumerate(zip(samples, frames)):
        pixels = np.frombuffer(frame, np.uint8).reshape(HEIGHT, WIDTH, 4)
        check(np.ptp(pixels[102:636:6, 300:1080:6, :3]) > 50, "Blank viewport")
        sample["raw_sha256"] = hashlib.sha256(frame).hexdigest()
        errors.append(abs(sample["time_ms"] - index*1000/RATE))
    evidence = {"start_ns": start, "samples": samples, "events": events,
                "max_error_ms": max(errors), "p95_error_ms": float(np.percentile(errors, 95))}
    save(folder/"sampling.json", evidence)
    check(max(errors) < 70 and np.percentile(errors, 95) < 1000/RATE,
          f"Capture fell behind at frame {errors.index(max(errors))}: {max(errors):.2f} ms")
    if name in ("window", "basin"):
        # The red cap must visibly roll across the slope. Ignore the HUD and beacon.
        path = []
        for frame in frames[2*RATE:round(6.7*RATE)]:
            rgb = np.frombuffer(frame, np.uint8).reshape(HEIGHT, WIDTH, 4)[150:630, 300:1000, 2::-1]
            red = (rgb[:, :, 0] > 155) & (rgb[:, :, 0] > rgb[:, :, 1]*1.4)
            y, x = np.where(red)
            check(len(x) > 40, "Ball disappeared in motion")
            path.append([float(np.median(x)+300), float(np.median(y)+150)])
        check(np.ptp(np.array(path)[:, 0]) > 160, "Insufficient visible travel")
        evidence["red_cap_centers_from_frame_60"] = path
    evidence.update(encode(proof.out/(name+".mp4"), frames))
    save(folder/"receipt.json", evidence)
    print(name, evidence["bytes"], "bytes, max sampling error", round(max(errors), 2), "ms", flush=True)


def draft(_proof, folder):
    scene = folder/"scene.json"
    shutil.copyfile(EXAMPLE/"scene.json", scene)
    return (scene,)


def playback(w, at):
    at(1.54, "play", lambda: w.click(127, 37), lambda d: d["playing"] and d["ball_tick"] > 0)
    at(6.74, "roll", lambda: None, lambda d: d["ball_at_300_m"] is not None)
    at(6.94, "stop", lambda: w.shortcut("space"), lambda d: not d["playing"])


def sculpt(app, folder, at):
    w = app.window
    line = [(472+i*3, 308-round(.67*i)) for i in range(15)]
    at(.20, "brush", lambda: w.pointer(*line[0]), lambda d: d["revision"] == 6)
    at(.38, "raise", lambda: w.drag(line, delay=.057), lambda d: d["revision"] == 7)
    bank = app.state()
    save(folder/"stroke.json", json.loads(bank["last_command"]))
    playback(w, at)
    at(7.23, "ipc", lambda: app.command(EXAMPLE/"island.json", 7), lambda d: d["ipc_changes"] == 1)
    at(8.13, "undo", lambda: w.shortcut("Control_L", "z"),
       lambda d: d["world_hash"] == bank["world_hash"] and d["revision"] == 9)
    at(8.64, "pause", lambda: w.click(853, 38), lambda d: d["gpu_paused"])
    at(9.30, "resume", lambda: w.click(853, 38), lambda d: d["gpu_resumes"] == 1)


def bank_draft(proof, folder):
    scene = folder/"scene.json"
    proof.run("worldctl", "apply", EXAMPLE/"scene.json", proof.out/"window-recording/stroke.json",
              "--out", scene)
    return (scene,)


def excavate(app, folder, at):
    # Match the first recording's camera, stroke and playback interval.
    w = app.window
    bank = app.state()
    at(.20, "bank", lambda: w.click(150, 94), lambda d: d["revision"] == 7)
    at(.46, "brush", lambda: w.pointer(530, 305), lambda d: d["brush_visible"])
    at(.88, "lake", lambda: w.click(530, 305), lambda d: d["revision"] == 8)
    basin = app.state()
    save(folder/"lake.json", json.loads(basin["last_command"]))
    playback(w, at)
    at(7.75, "undo", lambda: w.shortcut("Control_L", "z"),
       lambda d: d["world_hash"] == bank["world_hash"] and d["revision"] == 9)
    at(8.82, "redo", lambda: w.shortcut("Control_L", "y"),
       lambda d: d["world_hash"] == basin["world_hash"] and d["revision"] == 10)


def model(proof, folder):
    before, scene = folder/"before.json", folder/"watched.json"
    proof.run("worldctl", "apply", EXAMPLE/"scene.json", EXAMPLE/"model.json", "--out", before)
    proof.run("worldctl", "apply", before, EXAMPLE/"island.json", "--out", folder/"island.json")
    shutil.copyfile(before, scene)
    shader = folder/"composite.slang"
    shutil.copyfile("engine/render_vk/shaders/composite.slang", shader)
    publish(folder/"asset", marker())
    return scene, "--tick", "0", "--watch-shader", shader, "--live-asset", folder/"asset"


def reloads(app, folder, at):
    scene, shader, asset = folder/"watched.json", folder/"composite.slang", folder/"asset"
    clear, blue = shader.read_bytes(), marker(True, True)
    dim = clear.replace(b"agx(hdr)", b"agx(hdr * .38)")
    wrong = clear.replace(b"binding(19,0)", b"binding(31,0)")
    check(dim != clear and wrong != clear, "Shader edit site missing")
    app.window.shortcut("b")
    at(.45, "scene", lambda: replace(scene, (folder/"island.json").read_bytes()),
       lambda d: d["scene_reloads"] == 1)
    at(1.2, "invalid scene", lambda: replace(scene, b"{"), lambda d: d["diagnostic"] == "INVALID_JSON")
    at(1.95, "restore scene", lambda: replace(scene, (folder/"before.json").read_bytes()),
       lambda d: d["scene_reloads"] == 2)
    at(2.5, "glTF", lambda: publish(asset, marker(True)), lambda d: d["asset_reloads"] == 1)
    at(3.2, "texture", lambda: publish(asset, blue), lambda d: d["asset_reloads"] == 2)
    at(3.95, "invalid PNG", lambda: publish(asset, {**blue, "color.png": b"invalid"}),
       lambda d: d["diagnostic"] == "INVALID_TEXTURE")
    at(4.72, "restore model", lambda: publish(asset, marker()), lambda d: d["asset_reloads"] == 3)
    at(5.15, "shader", lambda: replace(shader, dim), lambda d: d["shader_reloads"] == 2)
    at(6.27, "invalid shader", lambda: replace(shader, dim+b"\nfloat value = ;\n"),
       lambda d: d["diagnostic"] == "SHADER_COMPILE")
    at(7.37, "descriptor", lambda: replace(shader, wrong),
       lambda d: d["diagnostic"] == "SHADER_LAYOUT")
    at(8.53, "restore shader", lambda: replace(shader, clear),
       lambda d: d["shader_reloads"] == 3 and not d["diagnostic"])


def clips(proof):
    record(proof, "window", 10, draft, sculpt)
    record(proof, "basin", 10, bank_draft, excavate)
    record(proof, "reload", 10, model, reloads)
