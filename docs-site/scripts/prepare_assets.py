#!/usr/bin/env python3
"""Kopiert vorhandene Repo-Bilder, erzeugt verkleinerte Asset-Vorschaubilder (PNG)
und prüft das Asset-Inventar in docs-site/src/content/docs/referenz/assets.mdx auf Vollständigkeit."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct
import sys

from PIL import Image

SCRIPT_DIR = Path(__file__).resolve().parent
DOCS_SITE = SCRIPT_DIR.parent
REPO_ROOT = DOCS_SITE.parent
REPO_ASSETS_OUT = DOCS_SITE / "src" / "assets" / "repo"
THUMBS_OUT = DOCS_SITE / "src" / "assets" / "thumbs"

REPO_IMAGES: list[tuple[str, str]] = [
    ("reports/wind-1/before.png", "wind-1-before.png"),
    ("reports/wind-1/after.png", "wind-1-after.png"),
    ("reports/wind-2/vulkan.webp", "wind-2-vulkan.webp"),
    ("reports/wind-2/cycles.webp", "wind-2-cycles.webp"),
    ("reports/wind-2/gtao.webp", "wind-2-gtao.webp"),
    ("reports/wind-3/window-before.png", "wind-3-before.png"),
    ("reports/wind-3/window-after.png", "wind-3-after.png"),
    ("reports/wind-4/window-before.png", "wind-4-before.png"),
    ("reports/wind-4/window-after.png", "wind-4-after.png"),
    ("assets/characters/default-robot/previews/turnaround.webp", "unit07-preview-turnaround.webp"),
    ("assets/characters/default-robot/previews/poses.webp", "unit07-preview-poses.webp"),
    ("assets/characters/default-robot/previews/parts.webp", "unit07-preview-parts.webp"),
    ("assets/characters/default-robot/previews/modes.webp", "unit07-preview-modes.webp"),
    ("assets/characters/default-robot/previews/assembly.webp", "unit07-preview-assembly.webp"),
    ("assets/concepts/default-robot/neutral-turnaround.webp", "unit07-concept-turnaround.webp"),
    ("assets/concepts/default-robot/action-poses.webp", "unit07-concept-poses.webp"),
    ("assets/concepts/default-robot/rigid-parts.webp", "unit07-concept-parts.webp"),
    ("docs/reference/calibration.svg", "ref-calibration.svg"),
    ("docs/reference/terrain.svg", "ref-terrain.svg"),
]

PBR_THUMB_SPECS: list[tuple[str, str, str]] = [
    # (output_name, relative_under_pbr_cache, label)
    ("pbr-boulder_01-diff.png", "source/textures/boulder_01_diff_4k.jpg", "boulder_01 Albedo"),
    ("pbr-boulder_01-nor.png", "source/textures/boulder_01_nor_gl_4k.jpg", "boulder_01 Normal"),
    ("pbr-stony_dirt_path-diff.png", "source/textures/stony_dirt_path_diff_4k.jpg", "stony_dirt_path Albedo"),
    ("pbr-stony_dirt_path-nor.png", "source/textures/stony_dirt_path_nor_gl_4k.jpg", "stony_dirt_path Normal"),
    ("pbr-rock_07-diff.png", "nature-source/textures/rock_07_diff_4k.jpg", "rock_07 Albedo"),
    ("pbr-rock_09-diff.png", "nature-source/textures/rock_09_diff_4k.jpg", "rock_09 Albedo"),
    ("pbr-namaqualand_boulder_03-diff.png", "nature-source/textures/namaqualand_boulder_03_diff_4k.jpg", "namaqualand_boulder_03 Albedo"),
    ("pbr-namaqualand_boulder_04-diff.png", "nature-source/textures/namaqualand_boulder_04_diff_4k.jpg", "namaqualand_boulder_04 Albedo"),
    ("pbr-namaqualand_boulder_06-diff.png", "nature-source/textures/namaqualand_boulder_06_diff_4k.jpg", "namaqualand_boulder_06 Albedo"),
    ("pbr-forest_floor-diff.png", "nature-source/textures/forest_floor_diff_4k.jpg", "forest_floor Albedo"),
    ("pbr-forest_floor-disp.png", "nature-source/textures/forest_floor_disp_4k.jpg", "forest_floor Height/Disp"),
    ("pbr-mossy_rock-diff.png", "nature-source/textures/mossy_rock_diff_4k.jpg", "mossy_rock Albedo"),
    ("pbr-mossy_rock-disp.png", "nature-source/textures/mossy_rock_disp_4k.jpg", "mossy_rock Height/Disp"),
    ("pbr-ganges_river_pebbles-diff.png", "nature-source/textures/ganges_river_pebbles_diff_4k.jpg", "ganges_river_pebbles Albedo"),
    ("pbr-ganges_river_pebbles-disp.png", "nature-source/textures/ganges_river_pebbles_disp_4k.jpg", "ganges_river_pebbles Height/Disp"),
]


def make_square_thumb(src: Path, dst: Path, size: int = 144) -> None:
    with Image.open(src) as img:
        if img.mode not in ("RGB", "RGBA", "L"):
            img = img.convert("RGB")
        # Quadratisch zentriert zuschneiden und sauber herunterskalieren
        w, h = img.size
        side = min(w, h)
        left = (w - side) // 2
        top = (h - side) // 2
        cropped = img.crop((left, top, left + side, top + side))
        resized = cropped.resize((size, size), Image.Resampling.LANCZOS)
        resized.save(dst, format="PNG", optimize=True)


def extract_unit07_embedded_pngs(glb_path: Path, out_dir: Path, size: int = 144) -> list[str]:
    """Liest die eingebetteten 256x256-PNG-Texturen direkt aus assets/characters/default-robot/unit-07.glb."""
    raw = glb_path.read_bytes()
    magic, _version, _length = struct.unpack_from("<III", raw, 0)
    if magic != 0x46546C67:
        raise ValueError(f"Ungültige GLB-Datei: {glb_path}")
    json_len, json_type = struct.unpack_from("<II", raw, 12)
    if json_type != 0x4E4F534A:
        raise ValueError("GLB JSON-Chunk fehlt")
    gltf = json.loads(raw[20 : 20 + json_len].decode("utf-8"))
    bin_off = 20 + json_len
    bin_len, bin_type = struct.unpack_from("<II", raw, bin_off)
    if bin_type != 0x004E4942:
        raise ValueError("GLB BIN-Chunk fehlt")
    bin_data = raw[bin_off + 8 : bin_off + 8 + bin_len]

    written: list[str] = []
    views = gltf.get("bufferViews", [])
    for idx, img_meta in enumerate(gltf.get("images", [])):
        if img_meta.get("mimeType") != "image/png" or "bufferView" not in img_meta:
            continue
        bv = views[img_meta["bufferView"]]
        offset = bv.get("byteOffset", 0)
        length = bv["byteLength"]
        png_bytes = bin_data[offset : offset + length]
        slug = (img_meta.get("name") or f"img-{idx}").lower().replace(" ", "_")
        tmp = out_dir / f"_tmp_{slug}.png"
        dst = out_dir / f"unit07-tex-{slug}.png"
        tmp.write_bytes(png_bytes)
        try:
            make_square_thumb(tmp, dst, size=size)
        finally:
            tmp.unlink(missing_ok=True)
        written.append(dst.name)
    return written


def copy_repo_images() -> int:
    REPO_ASSETS_OUT.mkdir(parents=True, exist_ok=True)
    count = 0
    for rel_src, dst_name in REPO_IMAGES:
        src = REPO_ROOT / rel_src
        if not src.is_file():
            raise FileNotFoundError(f"Erwartetes Repo-Bild fehlt: {rel_src}")
        shutil.copy2(src, REPO_ASSETS_OUT / dst_name)
        count += 1
    return count


def generate_thumbs(pbr_cache: Path) -> tuple[int, list[str]]:
    THUMBS_OUT.mkdir(parents=True, exist_ok=True)
    generated = 0
    missing: list[str] = []

    for out_name, rel_pbr, _label in PBR_THUMB_SPECS:
        src = pbr_cache / rel_pbr
        if src.is_file():
            make_square_thumb(src, THUMBS_OUT / out_name)
            generated += 1
        else:
            missing.append(rel_pbr)

    glb = REPO_ROOT / "assets/characters/default-robot/unit-07.glb"
    if glb.is_file():
        extracted = extract_unit07_embedded_pngs(glb, THUMBS_OUT)
        generated += len(extracted)

    return generated, missing


def collect_inventory() -> dict[str, list[dict[str, object]]]:
    """Sammelt alle Asset- und Inhaltsdateien im Repository für die Vollständigkeitsprüfung."""
    categories: dict[str, list[dict[str, object]]] = {
        "assets_committed": [],
        "pbr_external_locked": [],
        "examples": [],
        "reference_and_reports_media": [],
        "shaders": [],
    }

    for path in sorted((REPO_ROOT / "assets").rglob("*")):
        if path.is_file():
            categories["assets_committed"].append({
                "path": path.relative_to(REPO_ROOT).as_posix(),
                "bytes": path.stat().st_size,
            })

    manifest = json.loads((REPO_ROOT / "assets/pbr/manifest.json").read_text(encoding="utf-8"))
    for group_key in ("assets", "nature"):
        for item in manifest.get(group_key, []):
            categories["pbr_external_locked"].append({
                "id": item["id"],
                "group": group_key,
                "kind": item.get("kind", ""),
                "license": item.get("license", "unbekannt"),
                "files": len(item.get("files", [])),
                "bytes": sum(f.get("bytes", 0) for f in item.get("files", [])),
            })

    for path in sorted((REPO_ROOT / "examples").rglob("*")):
        if path.is_file():
            categories["examples"].append({
                "path": path.relative_to(REPO_ROOT).as_posix(),
                "bytes": path.stat().st_size,
            })

    for pattern in ("docs/reference/*.svg", "reports/wind-*/*.png", "reports/wind-*/*.webp"):
        for path in sorted(REPO_ROOT.glob(pattern)):
            if path.is_file():
                categories["reference_and_reports_media"].append({
                    "path": path.relative_to(REPO_ROOT).as_posix(),
                    "bytes": path.stat().st_size,
                })

    for path in sorted((REPO_ROOT / "engine/render_vk/shaders").glob("*.slang")):
        if path.is_file():
            categories["shaders"].append({
                "path": path.relative_to(REPO_ROOT).as_posix(),
                "bytes": path.stat().st_size,
            })

    return categories


def verify_doc(doc_path: Path) -> int:
    doc_path = doc_path.resolve()
    text = doc_path.read_text(encoding="utf-8")
    inv = collect_inventory()
    missing: list[str] = []

    for cat in ("assets_committed", "examples", "reference_and_reports_media", "shaders"):
        for entry in inv[cat]:
            rel = str(entry["path"])
            if rel not in text:
                missing.append(f"[{cat}] {rel}")

    for entry in inv["pbr_external_locked"]:
        asset_id = str(entry["id"])
        if asset_id not in text:
            missing.append(f"[pbr_external_locked] {asset_id}")

    if missing:
        print(f"FEHLER: {len(missing)} Assets fehlen in {doc_path.relative_to(REPO_ROOT)}:", file=sys.stderr)
        for m in missing:
            print(f"  - {m}", file=sys.stderr)
        return 1

    print(
        f"OK: Alle {len(inv['assets_committed'])} Repo-Assets, "
        f"{len(inv['pbr_external_locked'])} externen 4K-PBR-Assets, "
        f"{len(inv['examples'])} Beispiel-Dateien, "
        f"{len(inv['reference_and_reports_media'])} Referenz-/Report-Bilder und "
        f"{len(inv['shaders'])} Slang-Shader sind in {doc_path.relative_to(REPO_ROOT)} dokumentiert."
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Wind-Engine-Doku: Bilder kopieren, Vorschaubilder erzeugen, Inventar prüfen")
    parser.add_argument("--pbr-cache", type=Path, default=REPO_ROOT / ".cache/pbr", help="Pfad zum lokalen PBR-Cache (nur lesend)")
    parser.add_argument("--skip-copy", action="store_true", help="Kein Kopieren/Erzeugen von Bildern")
    parser.add_argument("--summary-json", action="store_true", help="Gibt das vollständige Inventar als JSON aus")
    parser.add_argument("--verify-doc", type=Path, help="Prüft, ob alle Assets in der angegebenen MDX-Datei vorkommen")
    args = parser.parse_args()

    if not args.skip_copy:
        copied = copy_repo_images()
        thumbs, missing = generate_thumbs(args.pbr_cache)
        print(f"Kopierte Repo-Bilder: {copied} -> {REPO_ASSETS_OUT.relative_to(DOCS_SITE)}")
        print(f"Erzeugte Vorschaubilder: {thumbs} -> {THUMBS_OUT.relative_to(DOCS_SITE)}")
        if missing:
            print(f"Hinweis: {len(missing)} PBR-Cache-Dateien nicht gefunden unter {args.pbr_cache}:", file=sys.stderr)
            for m in missing:
                print(f"  - {m}", file=sys.stderr)

    if args.summary_json:
        inv = collect_inventory()
        summary = {
            k: {"count": len(v), "total_bytes": sum(int(x["bytes"]) for x in v)}
            for k, v in inv.items()
        }
        print(json.dumps({"summary": summary, "inventory": inv}, indent=2))

    if args.verify_doc:
        return verify_doc(args.verify_doc)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
