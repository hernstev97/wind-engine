"""Rebuild two historical editors from pinned Git archives and match the actual camera poses."""

from contextlib import contextmanager
import io
from pathlib import Path
import shutil
import subprocess as sp
import tarfile
import tempfile

import numpy as np

from editor_window import CLOCK, check, decoded, ms, safe_gpu, save, sha
from verify_grass import inspect
from verify_headless import fixed, preflight
from water_pixels import EXAMPLE, LAKE, SCENE, SUNK, read

BASE = "c98f8fe923bb9441aff9fae78a837cd1950c3b28"
# Selectable body masses, unchanged renderer. Both revisions are built from source.
LOAD_CONTROL = "decbdfc70ee3c12f1d3d971d2380329fc6b87940"
SETS = {"views": ("wide", "shore", "submerged"), "detail": ("bank", "grazing", "deck"),
        "optics": ("glints", "bridge", "rock")}


@contextmanager
def historical(proof, commit):
    archive = sp.check_output(["git", "archive", "--format=tar", commit])
    with tempfile.TemporaryDirectory(dir=".cache", prefix="water-") as target:
        source = Path(target).resolve().relative_to(Path.cwd())
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            tar.extractall(source, filter="data")
        cache = source/".cache"
        cache.mkdir()
        shutil.copytree(".cache/deps", cache/"deps", symlinks=True)
        for command in (["cmake", "--preset", "release"],
                        ["cmake", "--build", "--preset", "release", "-j", "12", "--target", "wind_editor"]):
            start = CLOCK()
            result = sp.run(command, cwd=source, env=proof.env, text=True, capture_output=True, timeout=600)
            proof.events.append(dict(command=command, source_commit=commit, exit=result.returncode, ms=ms(start)))
            check(result.returncode == 0, f"Historical build failed: {(result.stdout+result.stderr)[-800:]}")
        yield source/"build/release/bin/wind_editor"


def captures(proof, editor, key, flags, groups):
    original = proof.bin
    shots = {}
    try:
        proof.bin = editor.parent
        for group in groups:
            name = key+"-"+group
            folder = fixed(proof, name, EXAMPLE/"stills.json", SCENE, "--views",
                           EXAMPLE/(group+".json"), *flags, height=1080, timeout=90)
            preflight(proof, name+"-layout", "--layout", folder/"layout.json")
            result = read(folder)
            safe_gpu(result)
            check(result["grass"]["valid"] >= 100000 and result["samples"] == 4 and
                  result["shadows"] and result["gtao"], "Comparison lost grass, shadows, MSAA or GTAO")
            for capture, label in zip(("wide", "shore", "steep"), SETS[group], strict=True):
                shots[label] = folder/capture
    finally:
        proof.bin = original
    return shots


def pair(proof, left, right, key):
    result = {}
    root = proof.out/"comparison"/key
    root.mkdir(parents=True)
    for label, before in left.items():
        after = right[label]
        a, b = read(before), read(after)
        for field in ("camera_pose", "motion_tick", "world_hash", "ball_position_m", "fracture_ticks"):
            check(a[field] == b[field], f"Unmatched {field} in {label}")
        paths = []
        for source, suffix in ((before, "before"), (after, "after")):
            target = root/(label+"-"+suffix+".png")
            shutil.copyfile(source/"scene.png", target)
            check(sha(target) == sha(source/"scene.png") and decoded(target).shape == (1080, 1920, 3),
                  "Invalid comparison image")
            paths.append(target)
        pixels = inspect(proof, key+"-"+label, *paths)
        result[label] = dict(tick=a["motion_tick"], camera=a["camera_pose"], changed_rgb=pixels,
                             before=sha(paths[0]), after=sha(paths[1]))
    return result


def compare(proof):
    sp.run(["git", "diff", "--exit-code", BASE, LOAD_CONTROL, "--", "engine/render_vk"], check=True)
    cases = {}
    for commit, key, flags in ((BASE, "base", LAKE), (LOAD_CONTROL, "matched", SUNK)):
        with historical(proof, commit) as executable:
            before = captures(proof, executable, key+"-old", flags, SETS)
            digest = sha(executable)
            if key == "base":
                old_calm = captures(proof, executable, "calm-old", (*flags, "--no-wind"), ("optics",))
        after = captures(proof, proof.bin/"wind_editor", key+"-new", flags, SETS)
        cases[key] = dict(commit=commit, binary_sha256=digest, flags=list(flags),
                          pairs=pair(proof, before, after, key))
        if key == "base":
            calm = captures(proof, proof.bin/"wind_editor", "calm-new", (*flags, "--no-wind"), ("optics",))
            cases["calm"] = pair(proof, old_calm, calm, "calm")
            for source in (before, after):
                check(read(source["glints"])["camera_pose"] == read(calm["glints"])["camera_pose"],
                      "Wind camera drift")
            for source, other, label in ((before, old_calm, "before"), (after, calm, "after")):
                mask = np.fromfile(source["glints"]/"id.u32.bin", "<u4").reshape(1080, 1920) == 2
                changes = (decoded(source["glints"]/"scene.png") !=
                           decoded(other["glints"]/"scene.png")).any(axis=2)
                cases["calm"][label+"_water_change"] = int((mask & changes).sum())
            check(cases["calm"]["after_water_change"] > 500000, "Wind lost its surface response")
    save(proof.out/"comparison.json", cases)
    return cases
