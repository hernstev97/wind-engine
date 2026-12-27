"""Independent changes to scene, full Slang set, glTF and texture in one native window."""
import shutil

import numpy as np

from editor_asset import marker, publish, replace
from editor_window import (CLOCK, EXAMPLE, POND, Editor, changed, check, exact, ms,
                           revision, save)
from terrain_pixels import planes


def reloads(proof):
    root = proof.out/"reload"
    root.mkdir()
    original, edited, scene = root/"before.json", root/"after.json", root/"watched.json"
    shaders, assets = root/"shaders", root/"asset"
    source = proof.run("worldctl", "apply", EXAMPLE/"scene.json", EXAMPLE/"model.json",
                       "--out", original)
    after = proof.run("worldctl", "apply", original, EXAMPLE/"island.json", "--out", edited)
    shutil.copyfile(original, scene)
    shutil.copytree("engine/render_vk/shaders", shaders)
    include = shaders/"tonemap_agx.slang"
    vertex = shaders/"scene.slang"
    clean = include.read_bytes()
    dim = clean.replace(b"max(scene, 0)", b"max(scene * .415, 0)")
    layout = vertex.read_bytes()
    wrong = layout.replace(b"binding(25,0)", b"binding(31,0)")
    check(dim != clean and layout != wrong, "Missing shader edit sites")
    variants = [marker(), marker(True), marker(True, True)]
    pins = [publish(root/name, variant) for name, variant in zip(("short", "tall", "blue"), variants)]
    publish(assets, variants[0])
    _, baseline = proof.capture(original, root/"source", "--live-asset", root/"short")
    history = []

    with Editor(proof, root, scene, "--tick", "0", "--watch-shader", shaders,
                "--live-asset", assets) as app:
        w = app.window
        w.shortcut("b")
        w.pointer(106, 35)
        initial = app.wait(lambda d: d["shader_reloads"] == 1)
        check(initial["asset_sha256"] == pins[0] and revision(initial) == revision(source),
              "Wrong initial generation")
        old = app.stable("window-source", lambda p: exact(p, baseline))

        def change(label, counter, edit, previous, code="", minimum=500):
            state = app.state()
            start = CLOCK()
            edit()
            updated = app.wait(lambda d: d[counter] > state[counter], 15)
            elapsed = ms(start)
            frames = updated["presented_frames"]-state["presented_frames"]
            check(updated["diagnostic"] == code and updated["motion_tick"] == 0 and
                  updated["camera_pose"] == initial["camera_pose"], f"Wrong status for {label}")
            current = app.stable(label)
            diff = changed(previous, current)
            if code:
                check(diff == 0 and revision(state) == revision(updated) and
                      state["asset_sha256"] == updated["asset_sha256"], f"{label} damaged active state")
                app.wait(lambda d: d["presented_frames"] > updated["presented_frames"]+8)
                check(exact(w.wait(lambda _: True), previous), f"Late damage after {label}")
            else:
                check(diff >= minimum, f"Insufficient visual evidence for {label}: {diff}")
            if counter.startswith("shader"):
                check(frames >= 3, "Editor blocked while compiling")
            history.append({"name": label, "status": code or "OK", "changed_pixels": diff,
                            "frame_count_during_job": frames, "notify_to_result_ms": elapsed,
                            "revision": revision(updated), "asset": updated["asset_sha256"]})
            save(root/"history.json", history)
            return current, updated

        island, new = change("window-scene", "scene_reloads",
                             lambda: replace(scene, edited.read_bytes()), old)
        check(revision(new) == revision(after) and changed(old, island, POND) > 4000,
              "Scene reload without island")
        change("broken-scene", "rejected_reloads", lambda: replace(scene, b'{"schema":'),
               island, "INVALID_JSON")
        restored, _ = change("scene-restored", "scene_reloads",
                             lambda: replace(scene, original.read_bytes()), island)
        check(exact(restored, old), "Scene not restored")

        shaded, _ = change("window-shader", "shader_reloads", lambda: replace(include, dim),
                           old, minimum=150000)
        change("broken-syntax", "shader_rejections",
               lambda: replace(include, dim + b"\nfloat broken = ;\n"), shaded, "SHADER_COMPILE")
        replace(vertex, wrong)
        change("broken-layout", "shader_rejections", lambda: replace(include, clean), shaded,
               "SHADER_LAYOUT")
        w.click(858, 36)
        app.wait(lambda d: d["gpu_paused"])
        check(exact(app.stable("paused-shader"), shaded), "Pause lost the last good shader")
        w.click(858, 36)
        app.wait(lambda d: not d["gpu_paused"])
        check(exact(app.stable("resumed-shader"), shaded), "Resume loaded invalid code")
        clear, _ = change("shader-restored", "shader_reloads", lambda: replace(vertex, layout), shaded)
        check(exact(clear, old), "Could not restore reflected shader set")

        tall, high = change("window-tall", "asset_reloads", lambda: publish(assets, variants[1]), old)
        check(high["asset_sha256"] == pins[1] and high["texture_sha256"] == initial["texture_sha256"]
              and high["model_sha256"] != initial["model_sha256"], "glTF was not isolated")
        blue, color = change("window-blue", "asset_reloads",
                            lambda: publish(assets, variants[2]), tall)
        check(color["asset_sha256"] == pins[2] and color["model_sha256"] == high["model_sha256"] and
              color["texture_sha256"] != high["texture_sha256"], "PNG was not isolated")
        for label, name, content, error in (
                ("broken-gltf", "model.gltf", b'{"model"', "INVALID_ASSET"),
                ("broken-binary", "model.bin", b"truncated", "INVALID_GLTF"),
                ("broken-texture", "color.png", variants[2]["color.png"][:43], "INVALID_TEXTURE")):
            change(label, "asset_rejections",
                   lambda: publish(assets, {**variants[2], name: content}), blue, error)
        w.click(850, 37)
        app.wait(lambda d: d["gpu_paused"])
        w.click(850, 37)
        app.wait(lambda d: not d["gpu_paused"])
        check(exact(app.stable("resume-broken-file"), blue), "Bad asset leaked through device restart")
        final, _ = change("asset-restored", "asset_reloads", lambda: publish(assets, variants[0]), blue)
        check(exact(old, final) and revision(app.state()) == revision(source),
              "Hot reload changed the draft")
    captures = (("scene", edited, "short", island), ("geometry", original, "tall", tall),
                ("color", original, "blue", blue))
    for label, file, model, observed in captures:
        report, rgb = proof.capture(file, root/label, "--live-asset", root/model)
        check(exact(rgb, observed) and report["model_corners"] == 180, "Mismatched imported image")
    old_ids, old_depth = planes(root/"source/view-0")
    ids, depth = planes(root/"geometry/view-0")
    color_ids, color_depth = planes(root/"color/view-0")
    key = report["object_ids"]["course-marker"]
    moved = int(np.count_nonzero(((old_ids == key) != (ids == key)) & (old_depth != depth)))
    check(moved > 3000 and np.array_equal(ids, color_ids) and np.array_equal(depth, color_depth),
          "Reloaded geometry and material did not isolate ID and depth correctly")
    mask = ids == key
    check((blue[mask][:, 2].astype(float) - tall[mask][:, 2]).mean() > 25,
          "Live color did not reach the model")
    result = {"events": history, "changed_model_id_depth_pixels": moved, "model_pixels": int(mask.sum())}
    print("Hot reload", [(item["name"], item["changed_pixels"]) for item in history], flush=True)
    save(root/"reload.json", result)
    return result
