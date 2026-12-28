#!/usr/bin/env python3
"""CPU orthographic rasterization of the verified packed assets, with wire detail."""
import argparse
import json
import os
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from setup_deps import ROOT, require
from setup_pbr import IMPORTED, MANIFEST, PACK, SIZE, check_nature, check_pack

INK = "#eef3f1"
MUTED = "#a9bfbb"
ACCENT = "#9ce3cb"
PANEL = (32, 44, 49)
WIDTH = 2220
ROW = 330


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-8)


def maps(path, prefix="pbr"):
    return tuple(np.memmap(path / f"{prefix}-{k}.rgba", np.uint8, "r", shape=(SIZE, SIZE, 4))
                 for k in ("color", "normal"))


def light(color, normal, direction, view):
    # Diffuse key, ambient sky, roughness-dependent specular and baked occlusion.
    sun = unit(np.array([-.65, -.55, .85]))
    lambert = np.maximum(0, direction @ sun)
    gloss = 1 - color[:, 3:4]
    shine = np.maximum(0, direction @ unit(sun + view))[:, None] ** (8+96*gloss)
    ambient = (.28 + .2*direction[:, 2:3]) * np.array([.88, 1., 1.15])
    direct = lambert[:, None]*np.array([1.55, 1.47, 1.32])
    radiance = (color[:, :3]**2.2*(ambient+direct) + (.01+.15*gloss)*shine)*normal[:, 3:4]
    return np.clip(255*np.maximum(radiance, 0)**(1/2.2), 0, 255).astype(np.uint8)


def raster(tri, width, height):
    # Batch per-face pixel rectangles. At each sample keep the largest camera Z.
    xy = tri[:, :, :2]
    base = np.maximum(0, np.ceil(xy.min(1)).astype(int))
    end = np.minimum([width-1, height-1], np.floor(xy.max(1)).astype(int))
    extent = np.maximum(0, end-base+1)
    count = extent.prod(1)
    ids = np.repeat(np.arange(len(tri)), count)
    offset = np.arange(len(ids)) - np.repeat(count.cumsum()-count, count)
    x = base[ids, 0] + offset % extent[ids, 0]
    y = base[ids, 1] + offset // extent[ids, 0]

    def cross(a, b):
        return a[:, 0]*b[:, 1] - a[:, 1]*b[:, 0]

    a, b = xy[:, 1]-xy[:, 0], xy[:, 2]-xy[:, 0]
    area = cross(a, b)
    delta = np.stack([x, y], axis=1)-xy[ids, 0]
    with np.errstate(divide="ignore", invalid="ignore"):
        u = cross(delta, b[ids])/area[ids]
        v = cross(a[ids], delta)/area[ids]
        mask = (u >= 0) & (v >= 0) & (u+v <= 1)
    ids, u, v = ids[mask], u[mask], v[mask]
    pixel = y[mask]*width + x[mask]
    weights = np.stack([1-u-v, u, v], axis=1)
    depth = np.sum(tri[ids, :, 2]*weights, axis=1)
    z = np.full(height*width, -np.inf)
    np.maximum.at(z, pixel, depth)
    keep = z[pixel] == depth
    return pixel[keep], ids[keep], weights[keep]


def render(mesh, textures, frame, scale, center, wire=False):
    width, height = (360, 360) if wire else (960, 500)
    screen = mesh[:, :3] @ frame
    screen[:, :2] = (screen[:, :2]-center)*scale*(4 if wire else 1) + [width/2, height/2]
    tri = screen.reshape(-1, 3, 3)
    pixel, ids, weights = raster(tri, width, height)
    require(len(pixel) > width*height*.1, "empty projection")
    rgb = np.full((width*height, 3), PANEL, dtype=np.uint8)
    if wire:
        points = tri[:, :, :2]
        sides = np.roll(points, -1, axis=1)-np.roll(points, 1, axis=1)
        area = abs(sides[:, 0, 0]*sides[:, 1, 1]-sides[:, 0, 1]*sides[:, 1, 0])
        distance = (weights*area[ids, None]/np.linalg.norm(sides[ids], axis=2)).min(1)
        line = np.clip(1.9-distance, 0, 1)[:, None]
        rgb[pixel] = [41, 65, 69] + line*[125, 163, 144]
    else:
        samples = np.einsum("ni,nij->nj", weights, mesh.reshape(-1, 3, 12)[ids])
        u, v = ((samples[:, 6:8] % 1)*SIZE).astype(int).T
        color, normal = (tex[v, u].astype(float)/255 for tex in textures)
        n = unit(samples[:, 3:6])
        t = samples[:, 8:11]
        t = unit(t - n*(n*t).sum(1, keepdims=True))
        b = np.cross(n, t)*samples[:, 11:12]
        dx, dy, dz = (normal[:, :3]*2-1).T
        direction = unit(t*dx[:, None] + b*dy[:, None] + n*dz[:, None])
        rgb[pixel] = light(color, normal, direction, frame[:, 2])
    return Image.fromarray(rgb.reshape(height, width, 3)).resize((width//2, height//2), Image.Resampling.LANCZOS)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    output = parser.parse_args().output.absolute()
    os.chdir(ROOT)
    check_nature(IMPORTED)
    check_pack(PACK)
    data = json.loads(MANIFEST.read_text())
    models = [a["id"] for a in data["nature"] if a["kind"] == "model"] + ["boulder_01"]
    surfaces = [a["id"] for a in data["nature"] if a["kind"] == "surface"] + ["stony_dirt_path"]
    bottom = 178+len(models)*ROW
    sheet = Image.new("RGB", (WIDTH, bottom+446), "#101c21")
    draw = ImageDraw.Draw(sheet)

    def label(x, y, text, size, color=INK, bold=False):
        font = ImageFont.truetype("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf", size)
        draw.text((x, y), text, color, font=font, anchor="lt")

    label(44, 34, "Fels und Ufer", 52, bold=True)
    label(490, 49, "WIND ENGINE    /    4K-NATURBIBLIOTHEK", 26, ACCENT, True)
    label(1680, 49, "POLY HAVEN    /    CC0    /    CPU", 25, MUTED)
    for level, title in enumerate(("Original", "Mittlere Distanz", "Fernsicht")):
        x = 44+level*720
        label(x, 121, f"LOD{level}", 30, ACCENT, True)
        label(x+120, 124, title, 26)
        label(x+494, 126, "Drahtgitter 4×", 21, MUTED)
    for row, key in enumerate(models):
        path = IMPORTED / key
        y = 178+row*ROW
        textures = maps(path)
        for level in range(3):
            mesh = np.fromfile(path / f"lod{level}.mesh", "<f4").reshape(-1, 12)
            if level == 0:
                # Broad side in XY. Freeze this exact framing for both reductions.
                angle = .32 if np.ptp(mesh[:, 0]) >= np.ptp(mesh[:, 1]) else 1.25
                right = np.array([np.cos(angle), np.sin(angle), 0])
                view = unit(np.array([right[1], -right[0], .56]))
                frame = np.column_stack((right, np.cross(right, view), view))
                xy = mesh[:, :3] @ frame[:, :2]
                center = (xy.min(0)+xy.max(0))/2
                scale = min([915, 472]/np.ptp(xy, axis=0))
                extent = " × ".join(f"{v:.3f}" for v in np.ptp(mesh[:, :3], axis=0))
                label(44, y+5, key, 24, bold=True)
                label(470, y+7, extent + " m", 21, MUTED)
            x = 36+level*720
            draw.rounded_rectangle((x, y+43, x+704, y+302), radius=13, fill=PANEL)
            sheet.paste(render(mesh, textures, frame, scale, center), (x+10, y+48))
            sheet.paste(render(mesh, textures, frame, scale, center, True), (x+501, y+59))
            label(x+503, y+255, f"{len(mesh)//3:,}".replace(",", " ")+" Tris", 22, ACCENT, True)
        print(key, flush=True)
    label(44, bottom+8, "Oberflächen", 32, bold=True)
    label(365, bottom+15, "4096 × 4096    /    Albedo · Normalen · Rauheit · AO    /    Relief separat bei den drei neuen Materialien", 24, MUTED)
    for i, key in enumerate(surfaces):
        x = 44+i*538
        pair = maps(PACK, "ground") if key == "stony_dirt_path" else maps(IMPORTED / key)
        color, normal = (m[900:2100:2, 900:2940:2].reshape(-1, 4).astype(float)/255 for m in pair)
        pixels = light(color, normal, unit(normal[:, :3]*2-1), np.array([0, 0, 1]))
        swatch = Image.fromarray(pixels.reshape(600, 1020, 3)).resize((510, 300), Image.Resampling.LANCZOS)
        sheet.paste(swatch, (x, bottom+74))
        label(x, bottom+392, key, 23, ACCENT, True)
    output.parent.mkdir(exist_ok=True, parents=True)
    sheet.save(output)


if __name__ == "__main__":
    main()
