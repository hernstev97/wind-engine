"""Cross-check WM01 using the original triangle-corner bytes and geometric face planes."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

import numpy as np


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def triangles(raw):
    return np.sort(np.frombuffer(raw, dtype="V144"))


def check(raw, source, report):
    magic, nv, ni, nc = struct.unpack_from("<4sIII", raw)
    require(magic == b"WM01" and len(raw) == 16 + 48*nv + 4*ni + 40*nc, "layout")
    require(report == dict(vertices=nv, triangles=ni//3, meshlets=nc,
                           sha256=hashlib.sha256(raw).hexdigest()), "report")
    vertices = np.frombuffer(raw, "<f4", 12*nv, 16).reshape(-1, 12)
    indices = np.frombuffer(raw, "<u4", ni, 16 + 48*nv)
    records = np.frombuffer(raw, np.dtype([("data", "<f4", 8), ("start", "<u4"),
                                           ("count", "<u4")]), nc, 16 + 48*nv + 4*ni)
    count = records["count"]
    require(nc > 0 and np.all(count % 3 == 0) and count.min() > 0 and count.max() <= 124*3,
            "triangle limit")
    require(count.sum() == ni and np.array_equal(count.cumsum() - count, records["start"]), "ranges")
    owner = np.repeat(np.arange(nc), count)
    pairs = np.unique((owner << 32) + indices)
    require(np.bincount(pairs >> 32).max() <= 64, "vertex limit")
    corners = vertices[indices]
    require(np.array_equal(triangles(corners), triangles(source)), "lost face, winding or seam")
    values = records["data"].astype(np.float64)
    center, radius, axis, cutoff = values[:, :3], values[:, 3], values[:, 4:7], values[:, 7]
    points = corners[:, :3].astype(np.float64)
    require(np.isfinite(values).all() and (radius > 0).all(), "invalid bounds")
    require((np.linalg.norm(points - center[owner], axis=1) <= radius[owner]).all(), "sphere")

    # Reconstruct the normals independently of the vertex normals.
    a, b, c = points[::3], points[1::3], points[2::3]
    face = np.cross(b-a, c-a)
    face /= np.linalg.norm(face, axis=1)[:, None]
    valid = cutoff < 1
    require(valid.any() and (cutoff >= 0).all() and (cutoff <= 1).all(), "inactive cones")
    require(np.allclose(np.linalg.norm(axis[valid], axis=1), 1, atol=1e-6), "axis")
    group = owner[::3]
    active = valid[group]
    unit = axis[group[active]]
    unit /= np.linalg.norm(unit, axis=1)[:, None]
    cosines = np.sum(unit * face[active], axis=1)
    require((cosines >= np.sqrt(1 - cutoff[group[active]]**2)).all(), "cone bound")

    rejected = 0
    for direction in np.vstack((np.eye(3), -np.eye(3))):
        eye = (points.min(0) + points.max(0))/2 + direction*np.ptp(points, axis=0).max()*2
        ray = center - eye
        skip = valid & (np.sum(ray*axis, axis=1) > cutoff*np.linalg.norm(ray, axis=1) + radius)
        require((np.sum((a-eye)*face, axis=1)[skip[group]] > 0).all(), "front face rejected")
        rejected += skip.sum()
    require(rejected > 0, "inactive perspective test")
    print(report["sha256"][:12],
          f"triangles={ni//3} clusters={nc} cones={valid.sum()} six_views_rejected={rejected}",
          flush=True)


def run(tool, imported, work):
    models = sorted(path.parent.name for path in imported.glob("*/lod0.mesh"))
    require(len(models) == 6, "incomplete rock library")
    for model in models:
        first, second = work / model, work / (model + "-repeat")
        for folder in (first, second):
            result = subprocess.run([tool, imported, folder, "--meshlets", model], text=True,
                                    capture_output=True, timeout=90, check=True)
            data = json.loads(result.stdout)
            require(data["asset_id"] == model and len(data["lods"]) == 3, "LOD count")
        print(model, flush=True)
        for level, report in enumerate(data["lods"]):
            name = f"lod{level}.meshlets"
            raw = (first / name).read_bytes()
            require(raw == (second / name).read_bytes(), "non-deterministic export")
            check(raw, (imported / model / f"lod{level}.mesh").read_bytes(), report)
    old = (first / "lod0.meshlets").read_bytes()
    bad = subprocess.run([tool, imported, first, "--meshlets", "unknown"], text=True,
                         capture_output=True, timeout=30)
    require(bad.returncode == 2 and json.loads(bad.stdout)["code"] == "INVALID_ASSET"
            and old == (first / "lod0.meshlets").read_bytes(), "invalid source replaced export")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(sys.argv[1], Path(sys.argv[2]), Path(tmp))
