"""One monotonic edit clock through native client pixels, lock handoff and independent PNG decode."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess as sp
import time

import numpy as np
from PIL import Image

from editor_window import (CLOCK, EXAMPLE, POND, Editor, changed, check, exact, ms,
                           revision, save)
from terrain_pixels import planes
from wind_doctor import LOCK


def capture_owner(binary, future):
    """Wait for the actual kernel lock, not the longer PNG encoding phase."""
    stat = Path(LOCK).stat()
    key = f"{os.major(stat.st_dev):02x}:{os.minor(stat.st_dev):02x}:{stat.st_ino}"
    until = time.monotonic() + 2
    while not future.done() and time.monotonic() < until:
        for line in Path("/proc/locks").read_text().splitlines():
            fields = line.split()
            if fields[1:4] == ["FLOCK", "ADVISORY", "WRITE"] and fields[5] == key:
                check(Path(f"/proc/{fields[4]}/exe").samefile(binary), "Unexpected GPU owner")
                return {"pid": int(fields[4]), "lock_observed_ns": CLOCK()}
        time.sleep(.002)
    if future.done():
        future.result()
    raise RuntimeError("Did not observe rendercheck holding the GPU lock")


def wire(address, payload):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
        peer.settimeout(4)
        peer.connect(str(address))
        peer.sendall(payload)
        return json.loads(peer.recv(65536))


def live(proof):
    root = proof.out/"ipc"
    root.mkdir()
    scene, detached = root/"draft.json", root/"other.json"
    initial, edit = EXAMPLE/"scene.json", EXAMPLE/"island.json"
    shutil.copyfile(initial, scene)
    shutil.copyfile(initial, detached)
    base, before = proof.capture(scene, root/"before")
    old_ids, old_z = planes(root/"before/view-0")
    result = {}
    with Editor(proof, root, scene, "--tick", "0") as app:
        w = app.window
        w.shortcut("b")
        w.pointer(109, 35)
        old = app.stable("window-before", lambda p: exact(p, before))
        start_state = app.state()
        check(revision(base) == revision(start_state) and base["tick"] == base["motion_tick"] == 0,
              "Window and capture have different starting states")

        def busy(label):
            destination = root/label
            response = proof.run("rendercheck", "capture", scene, "--out", destination,
                                 timeout=2, expected=5, code="GPU_BUSY")
            elapsed = proof.events[-1]["ms"]
            check(elapsed < 2000 and not response["device"] and not destination.exists(),
                  "Second process got the GPU")
            return elapsed

        result["unpaused_busy_ms"] = busy("refused")
        other = proof.run("worldctl", "apply", detached, EXAMPLE/"bank.json")
        check(revision(start_state) != revision(other) and revision(app.state()) == revision(base),
              "Unconnected file interfered with a live editor")
        proof.run("worldctl", "--ipc", root/"other.sock", "status", expected=5, code="IPC_UNAVAILABLE")
        app.command(edit, None, 2, "REVISION_REQUIRED")
        # No partial or ambiguous packet may reach World::apply.
        for payload in (b'{"schema":1,"query":"status","query":"status"}', b'{"bad":',
                        b'{"schema":1,"query":"status"}\0', b" "*65537):
            rejection = wire(app.ipc, payload)
            check(rejection["code"] == "IPC_PROTOCOL" and revision(rejection) == revision(base),
                  "Malformed IPC packet changed state")
        # Keep an accepted but idle connection around during the actual edit.
        with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as idle:
            idle.connect(str(app.ipc))
            start = CLOCK()
            accepted = app.command(edit, base["revision"])
            new = w.wait(lambda p: changed(p, old, POND) > 4000, timeout=1.5)
            visible = CLOCK()
            w.shortcut("Control_L", "s")
            saved = app.wait(lambda d: not d["dirty"])
            w.click(854, 37, delay=.022)
            stopped = app.wait(lambda d: d["gpu_paused"])
            after_state, after = proof.capture(scene, root/"after")
            changed_window = changed(old, new, POND)
            changed_png = changed(before, after, POND)
            check(changed_png == changed_window > 4000 and exact(new, after) and
                  revision(accepted) == revision(saved) == revision(stopped) == revision(after_state),
                  "Saved edit is stale or differs from displayed pixels")
            decoded = CLOCK()
        result.update(e2e_change_to_window_ms=(visible-start)/1e6,
                      e2e_change_to_png_ms=(decoded-start)/1e6,
                      monotonic_ns=[start, visible, decoded], tick=after_state["motion_tick"],
                      changed_pond_pixels=changed_png, before=revision(base), after=revision(accepted))
        print("End-to-end", result, flush=True)
        Image.fromarray(new).save(root/"window-after.png")
        save(root/"accepted.json", accepted)
        new_ids, new_z = planes(root/"after/view-0")
        lifted = (old_ids == 2) & (new_ids == 1)
        result["water_to_land_pixels"] = int(lifted.sum())
        result["depth_delta_m"] = float(np.median(old_z[lifted] - new_z[lifted]))
        check(lifted.sum() > 1500 and result["depth_delta_m"] > .3 and
              after_state["motion_tick"] == base["motion_tick"] == 0 and
              base["camera_pose"] == after_state["camera_pose"], "No registered geometry change")
        disk = proof.run("worldctl", "validate", scene)
        check(revision(disk) == revision(accepted) and disk["revision"] == base["revision"]+1,
              "CLI, client and PNG disagree")
        check(exact(app.stable("paused"), after), "Standstill pixels lost on release")
        # ImGui activates this button on release. Hold it until rendercheck
        # owns the lock, so a fast capture cannot finish before the click.
        w.pointer(850, 37)
        w.pointer(850, 37, "down")
        time.sleep(.06)
        with ThreadPoolExecutor(max_workers=1) as workers:
            concurrent = workers.submit(proof.capture, scene, root/"during-pause")
            owner = capture_owner(proof.bin/"rendercheck", concurrent)
            w.pointer(850, 37, "up", held=True)
            owner["release_ns"] = w.inputs[-1]["ns"]
            held = app.wait(lambda d: d["busy_resumes"] == 1)
            owner["rejection_ns"] = CLOCK()
            check(held["gpu_paused"] and held["diagnostic"] == "GPU_BUSY" and
                  held["presented_frames"] == stopped["presented_frames"], "Resumed through lock")
            save(root/"lock-owner.json", owner)
            app.stable("blocked-resume")
            co_state, co_image = concurrent.result()
            check(revision(co_state) == revision(accepted) and np.array_equal(co_image, after),
                  "Paused capture not repeatable")
        # Return from another window and press at the identical location.
        # There is deliberately no motion notification to restore ImGui's
        # pointer after focus loss. SDL provides the position on the press.
        w.focus_cycle()
        w.pointer(850, 37, "down")
        time.sleep(.07)
        w.pointer(850, 37, "up", held=True)
        resumed = app.wait(lambda d: not d["gpu_paused"] and
                           d["presented_frames"] > stopped["presented_frames"]+4)
        check(not resumed["diagnostic"] and exact(app.stable("resumed"), after),
              "Resume did not restore the accepted scene")
        result["resumed_busy_ms"] = busy("refused-again")
        w.shortcut("Control_L", "z")
        undo = app.wait(lambda d: d["world_hash"] == base["world_hash"])
        check(exact(app.stable("undo"), before), "Undo of IPC did not restore pixels")
        w.shortcut("Control_L", "y")
        redo = app.wait(lambda d: d["world_hash"] == accepted["world_hash"])
        check(exact(app.stable("redo"), after) and redo["revision"] == undo["revision"]+1,
              "Redo of IPC did not restore pixels")
        # Undo and redo while no Vulkan instance, device or queue exists.
        w.click(848, 36)
        pause_two = app.wait(lambda d: d["gpu_paused"])
        w.shortcut("Control_L", "z")
        unpainted = app.wait(lambda d: d["world_hash"] == base["world_hash"])
        check(exact(app.stable("frozen-after-undo"), after) and
              unpainted["presented_frames"] == pause_two["presented_frames"],
              "Paused undo rendered a 3D frame")
        w.click(846, 38)
        app.wait(lambda d: not d["gpu_paused"] and d["gpu_resumes"] == 2)
        check(exact(app.stable("resumed-undo"), before), "Resumed into a stale draft")
        w.shortcut("Control_L", "y")
        current = app.wait(lambda d: d["world_hash"] == accepted["world_hash"])
        stale = app.command(EXAMPLE/"bank.json", base["revision"], 2, "REVISION_CONFLICT")
        check(revision(stale) == revision(current), "Revision conflict modified history")

        def race(path):
            cmd = [proof.bin/"worldctl", "--ipc", app.ipc, "apply", EXAMPLE/path,
                   "--if-revision", str(current["revision"])]
            start_ns = CLOCK()
            proc = sp.run(cmd, capture_output=True, env=proof.env, text=True, timeout=5)
            return {"command": list(map(str, cmd)), "exit": proc.returncode, "ms": ms(start_ns),
                    "response": json.loads(proc.stdout)}

        with ThreadPoolExecutor(max_workers=2) as workers:
            concurrent_edits = list(workers.map(race, ("bank.json", "basin.json")))
        save(root/"simultaneous.json", concurrent_edits)
        winner = app.state()
        check(sorted(x["exit"] for x in concurrent_edits) == [0, 2] and
              sorted(x["response"]["code"] for x in concurrent_edits) == ["OK", "REVISION_CONFLICT"]
              and all(revision(x["response"]) == revision(winner) for x in concurrent_edits)
              and winner["revision"] == current["revision"]+1 and winner["ipc_changes"] == 2,
              "Simultaneous writers overwrote each other")
        # An out-of-process saved change cannot overwrite a dirty draft, or vice versa.
        outside = proof.run("worldctl", "apply", scene, EXAMPLE/"bank.json")
        app.wait(lambda d: d["rejected_reloads"] > 0)
        w.shortcut("Control_L", "s")
        time.sleep(.2)
        check(revision(app.state()) == revision(winner) and
              revision(proof.run("worldctl", "validate", scene)) == revision(outside),
              "Save did not preserve the concurrent writer")
        result.update(undo=revision(undo), redo=revision(redo), pauses=pause_two["gpu_pauses"],
                      resumes=current["gpu_resumes"], rejected_resume=held["diagnostic"],
                      camera=base["camera_pose"], concurrent_conflicts=winner["ipc_conflicts"])
    save(root/"feedback.json", result)
    check(result["e2e_change_to_window_ms"] <= 250 and result["e2e_change_to_png_ms"] < 2000,
          "End-to-end deadline exceeded")
    return result


def rewrite(proof):
    """Replacing a scene with another command log of equal length must invalidate old clients."""
    root = proof.out/"replacement"
    root.mkdir()
    scene, a, b = root/"live.json", root/"a.json", root/"b.json"
    initial = EXAMPLE/"scene.json"
    for target, command in ((a, "bank"), (b, "basin")):
        proof.run("worldctl", "apply", initial, EXAMPLE/(command+".json"), "--out", target)
    shutil.copyfile(a, scene)
    # A full worktree path can exceed Linux sun_path even with a short basename.
    directory = root/("parallel-worktree-"*6)
    directory.mkdir()
    endpoint = directory/"live.sock"
    check(len(str(endpoint)) > 108, "Short socket test path")
    with Editor(proof, root, scene, "--tick", "0", endpoint=endpoint) as app:
        old = app.state()
        proof.run("worldctl", "--ipc", directory/("s"*120), "status", expected=2, code="INVALID_SOCKET")
        update = root/"update.json"
        shutil.copyfile(b, update)
        update.replace(scene)
        new = app.wait(lambda d: d["world_hash"] != old["world_hash"])
        check(old["revision"] == new["revision"] and old["generation"] == 0 and
              new["generation"] == 1, "Reused revision did not retire the old generation")
        command = EXAMPLE/"island.json"
        stale = app.command(command, old["revision"], 2, "REVISION_CONFLICT")
        check(revision(new) == revision(stale), "Lost an external rewrite")
        args = ("--ipc", app.ipc, "apply", command)
        proof.run("worldctl", *args, "--if-generation", old["generation"],
                  "--if-revision", old["revision"], expected=2, code="REVISION_CONFLICT")
        ok = proof.run("worldctl", *args, "--if-revision", new["revision"],
                       "--if-generation", new["generation"])
        app.window.shortcut("Control_L", "s")
        own_save = app.wait(lambda d: not d["dirty"] and d["presented_frames"] > ok["presented_frames"]+6)
        check(own_save["scene_reloads"] == own_save["generation"] == 1 and
              own_save["last_command"] == ok["last_command"] and revision(own_save) == revision(ok),
              "Echo of editor save replaced the command history")
        app.window.shortcut("Control_L", "z")
        undone = app.wait(lambda d: d["world_hash"] == new["world_hash"])
        save(root/"states.json", [old, new, stale, ok, own_save, undone])


def unsaved(proof):
    root = proof.out/"close"
    root.mkdir()
    scene = root/"draft.json"
    shutil.copyfile(EXAMPLE/"scene.json", scene)
    with Editor(proof, root, scene) as app:
        w = app.window
        initial = app.state()
        edit = app.command(EXAMPLE/"bank.json", initial["revision"])
        w.shortcut("Escape")
        app.wait(lambda d: d["close_pending"])
        app.stable("unsaved")
        app.command(EXAMPLE/"basin.json", edit["revision"], 2, "REVISION_CONFLICT")
        w.shortcut("Escape")
        restored = app.wait(lambda d: not d["close_pending"])
        check(restored["dirty"] and revision(restored) == revision(edit) and
              scene.read_bytes() == (EXAMPLE/"scene.json").read_bytes(), "Close cancelled data loss")
        w.shortcut("space")
        app.wait(lambda d: d["playing"] and d["ball_tick"] > 4)
        w.shortcut("Escape")
        app.wait(lambda d: d["close_pending"])
        w.click(351, 295, delay=.06)
        app.process.wait(timeout=8)
    saved = proof.run("worldctl", "validate", scene)
    check(revision(saved) == revision(edit) and not saved["playing"], "Saved the runtime copy")
    with Editor(proof, root/"discard", scene) as app:
        w = app.window
        app.command(EXAMPLE/"basin.json", saved["revision"])
        w.click(850, 37)
        app.wait(lambda d: d["gpu_paused"])
        w.shortcut("Escape")
        app.wait(lambda d: d["close_pending"])
        app.stable("unsaved-paused")
        # The context manager discards through the visible button.
    check(revision(proof.run("worldctl", "validate", scene)) == revision(edit),
          "Discard overwrote the last saved scene")
