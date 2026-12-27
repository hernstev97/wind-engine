"""Conservative surface separation for the exported glTF rotation intervals.

Work in the nearest shared joint's frame. This cancels all common motion,
including Root translation. Within each remaining chain a point is a sum
of rotated offsets. For an offset v below rotations with angular steps a_i,
the product rule bounds its second derivative by |v| (sum a_i)^2 over the
unit time interval. Its deviation from the endpoint chord is at most 1/8
of that. For linearly translated parts the product rule also gives a
2 |delta v| sum(a_i) term. Add both parts and reserve another 25 percent.

A separating axis is valid only if the same signed gap clears that bound at
both endpoints. The directions below are proposals, never evidence by
themselves. Unresolved pairs descend to actual triangles and shorter time
intervals. Any remaining uncertainty fails the check.
"""

import itertools
from collections import defaultdict
from functools import cached_property

import numpy as np
from verify_unit07 import require

EPSILON_MM = 1e-5
INTERVALS = 95


def directions(order):
    grid = [
        v
        for v in itertools.product(range(-order, order + 1), repeat=3)
        if max(map(abs, v)) == order and v > (0, 0, 0)
    ]
    return (np.array(grid) / np.linalg.norm(grid, axis=1, keepdims=True)).T


SUPPORT_AXES = directions(4)
CLUSTER_AXES = directions(2)


def fraction(start, end, t):
    """Shortest-path rotation at fraction t, via Rodrigues' formula.

    sinc handles the limit at zero. A half-turn in a single frame would
    make the rotation axis ambiguous and is outside this clip's contract.
    """
    delta = start.transpose(0, 2, 1) @ end
    skew = (delta - delta.transpose(0, 2, 1)) / 2
    angle = np.arccos(np.clip((np.trace(delta, axis1=1, axis2=2) - 1) / 2, -1, 1))
    require(np.all(angle < np.pi - 0.01), "ambiguous rotation step")
    x = angle / np.pi
    sine = t * np.sinc(t * x) / np.sinc(x)
    cosine = 0.5 * (t * np.sinc(t * x / 2) / np.sinc(x)) ** 2
    return start @ (np.eye(3) + skew * sine[:, None, None] + (skew @ skew) * cosine[:, None, None])


def hull(values):
    return values.min(axis=1), values.max(axis=1)


def gap(left, right, margin):
    """Per interval, choose the best fixed signed direction at both ends."""
    pos, neg = left[0] - right[1], right[0] - left[1]
    separation = np.maximum(np.minimum(pos[:-1], pos[1:]), np.minimum(neg[:-1], neg[1:]))
    return separation.max(axis=1) - margin


class PartMotion:
    def __init__(self, asset, tracks, ancestor, key, translations=None):
        self.name = key
        self.mesh = asset.points[key]
        self.faces = asset.faces[key]
        self.chain = []
        while key != ancestor:
            shift = asset.offset[key] if translations is None else translations.get(key, asset.offset[key])
            self.chain.append((shift, tracks.get(key)))
            key = asset.parent[key]
        self.vertices = np.broadcast_to(self.mesh, (INTERVALS + 1, *self.mesh.shape))
        for shift, rotation in self.chain:
            if rotation is not None:
                self.vertices = self.vertices @ rotation.transpose(0, 2, 1)
            self.vertices = self.vertices + (shift[:, None, :] if shift.ndim == 2 else shift)
        self.box = hull(self.vertices)
        self.margin = self.chord_bound()

    def chord_bound(self):
        speed = np.zeros(INTERVALS)
        bound = np.zeros(INTERVALS)
        for shift, rotation in reversed(self.chain):
            if shift.ndim == 2:
                # The farthest point on a translated segment is at an endpoint.
                norms = np.linalg.norm(shift, axis=1)
                bound += speed**2 * np.maximum(norms[1:], norms[:-1])
                bound += 2 * speed * np.linalg.norm(np.diff(shift, axis=0), axis=1)
            else:
                bound += speed**2 * np.linalg.norm(shift)
            if rotation is not None:
                trace = np.einsum("ijk,ijk->i", rotation[1:], rotation[:-1])
                steps = np.arccos(np.clip((trace - 1) / 2, -1, 1))
                require(np.all(steps < np.pi - 0.01), "ambiguous rotation step")
                speed += steps + 1e-7
        bound += speed**2 * np.linalg.norm(self.mesh, axis=1).max()
        return bound * 1.25 / 8

    @cached_property
    def support(self):
        return hull(self.vertices @ SUPPORT_AXES)

    def evaluate(self, ids, frames, t):
        vertices = self.mesh[ids]
        for shift, r in self.chain:
            if r is not None:
                matrix = fraction(r[frames], r[frames + 1], t)
                vertices = vertices @ matrix.transpose(0, 2, 1)
            if shift.ndim == 2:
                shift = (shift[frames] + (shift[frames + 1] - shift[frames]) * t[:, None])[:, None, :]
            vertices = vertices + shift
        return vertices


class Cluster:
    """Split a set of triangles along its longest centroid dimension."""

    def __init__(self, faces, points, projections):
        self.faces, self.points, self.projections = faces, points, projections
        self.ids = np.unique(faces)
        self.extent = np.ptp(points[self.ids], axis=0).max() if len(faces) > 1 else 0
        self.hull = hull(projections[:, self.ids, :])

    @cached_property
    def children(self):
        centers = self.points[self.faces].mean(axis=1)
        axis = np.ptp(centers, axis=0).argmax()
        order = centers[:, axis].argsort()
        middle = len(order) // 2
        return [Cluster(self.faces[k], self.points, self.projections) for k in (order[:middle], order[middle:])]


def unresolved(left, right, margin, intervals):
    gaps = gap(left.hull, right.hull, margin)
    remaining = intervals[~(gaps[intervals] > EPSILON_MM)]
    if not len(remaining):
        return
    if left.extent == right.extent == 0:
        for index in remaining:
            yield left.ids, right.ids, index
    elif left.extent >= right.extent:
        for child in left.children:
            yield from unresolved(child, right, margin, remaining)
    else:
        for child in right.children:
            yield from unresolved(left, child, margin, remaining)


def triangle_gap(left, right, margin):
    """Candidate planes from normals, edge pairs and in-plane edge normals."""
    a, b = left.mean(axis=1), right.mean(axis=1)
    ea, eb = np.roll(a, -1, axis=1) - a, np.roll(b, -1, axis=1) - b
    na = np.cross(ea[:, 0], ea[:, 1])[:, None]
    nb = np.cross(eb[:, 0], eb[:, 1])[:, None]
    cross = np.cross(ea[:, :, None, :], eb[:, None, :, :]).reshape(-1, 9, 3)
    axes = np.concatenate((na, nb, cross, np.cross(na, ea), np.cross(nb, eb)), axis=1)
    axes /= np.maximum(np.linalg.norm(axes, axis=2, keepdims=True), 1e-12)
    planes = axes.transpose(0, 2, 1)[:, None]
    x, y = left @ planes, right @ planes
    pos = (x.min(axis=2) - y.max(axis=2)).min(axis=1)
    neg = (y.min(axis=2) - x.max(axis=2)).min(axis=1)
    return np.maximum(pos, neg).max(axis=1) - margin


def certify_triangles(left, right, margin, triples):
    """Bisect only unresolved intervals. Curvature padding scales quadratically."""

    def bisect(a, b, frames, lo, hi, level):
        x = np.stack([left.evaluate(a, frames, t) for t in (lo, hi)], axis=1)
        y = np.stack([right.evaluate(b, frames, t) for t in (lo, hi)], axis=1)
        gaps = triangle_gap(x, y, margin[frames] * (hi - lo) ** 2)
        mask = ~(gaps > EPSILON_MM)
        if not mask.any():
            return len(frames), level
        if level == 12:
            frame = frames[mask][0] + 1
            raise ValueError(f"{left.name} vs {right.name}: no interval separation after frame {frame}")
        mid = (lo[mask] + hi[mask]) / 2
        pending = a[mask], b[mask], frames[mask]
        first, d1 = bisect(*pending, lo[mask], mid, level + 1)
        second, d2 = bisect(*pending, mid, hi[mask], level + 1)
        return len(frames) + first + second, max(d1, d2)

    a, b, frames = (np.asarray(column) for column in zip(*triples))
    return bisect(a, b, frames, np.zeros(len(frames)), np.ones(len(frames)), 0)


def certify_pair(left, right):
    margin = left.margin + right.margin
    if np.all(gap(left.box, right.box, margin) > EPSILON_MM):
        return 0, 0
    pending = np.flatnonzero(~(gap(left.support, right.support, margin) > EPSILON_MM))
    if not len(pending):
        return 0, 0
    a = Cluster(left.faces, left.mesh, left.vertices @ CLUSTER_AXES)
    b = Cluster(right.faces, right.mesh, right.vertices @ CLUSTER_AXES)
    cases = unresolved(a, b, margin, pending)
    tests, depth = 0, 0
    while batch := list(itertools.islice(cases, 512)):
        count, level = certify_triangles(left, right, margin, batch)
        tests += count
        depth = max(depth, level)
    return tests, depth


def certify_motion(asset, tracks, contacts, *, translations=None, visual_only=()):
    """All pairs on distinct joints except known axle/socket contacts at bind."""
    bind = {tuple(sorted(pair)) for pair in contacts}
    require(all(not asset.parent[n].startswith("Jaw") for pair in bind for n in pair), "jaw contact at bind")

    def ancestors(name):
        while name != "World":
            yield name
            name = asset.parent[name]

    moving = set(translations or {})
    groups = defaultdict(list)
    for a, b in itertools.combinations(sorted(set(asset.points) - set(visual_only)), 2):
        same_body = asset.parent[a] == asset.parent[b] and a not in moving and b not in moving
        if same_body or (a, b) in bind:
            continue
        chain = set(ancestors(b))
        ancestor = next(key for key in ancestors(a) if key in chain)
        groups[ancestor].append((a, b))
    tests, depth = 0, 0
    for ancestor, pairs in groups.items():
        paths = {
            key: PartMotion(asset, tracks, ancestor, key, translations) for key in set(itertools.chain(*pairs))
        }
        for a, b in pairs:
            count, level = certify_pair(paths[a], paths[b])
            tests += count
            depth = max(depth, level)
    count = sum(map(len, groups.values()))
    return {"pairs": count, "intervals": count * INTERVALS, "triangle_tests": tests, "max_bisections": depth}
