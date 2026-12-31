#!/usr/bin/env python3
"""Erzeugt alle technischen SVG-Diagramme der Wind-Engine-Dokumentation unter docs-site/src/assets/diagrams/."""

from pathlib import Path
from xml.sax.saxutils import escape

OUT = Path(__file__).resolve().parent.parent / "src" / "assets" / "diagrams"

# Ruhige dunkle Farbpalette passend zu docs-site/src/styles/theme.css
BG = "#141a20"
PANEL = "#1b232b"
PANEL2 = "#212b35"
BORDER = "#33424f"
BORDER_STRONG = "#485d6e"
TEXT = "#eef3f7"
MUTED = "#9eb0be"
FAINT = "#6e8291"
CYAN = "#5eb8d9"
BLUE = "#6fa3f7"
GREEN = "#64c291"
AMBER = "#e3a84f"
CORAL = "#e07268"
PURPLE = "#a68cf0"
WATER = "#2b6f94"
WATER_LIGHT = "#4ca7cf"
ROCK = "#59646d"
SOIL = "#6d5743"
FONT = "Inter, ui-sans-serif, system-ui, -apple-system, sans-serif"
MONO = "ui-monospace, SFMono-Regular, Menlo, Consolas, monospace"


def svg_wrap(w: int, h: int, title: str, body: str, defs: str = "") -> str:
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" aria-label="{escape(title)}">
  <title>{escape(title)}</title>
  <defs>
    <marker id="arr" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
      <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="{MUTED}"/>
    </marker>
    <marker id="arr-cyan" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
      <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="{CYAN}"/>
    </marker>
    <marker id="arr-amber" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
      <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="{AMBER}"/>
    </marker>
    <marker id="arr-green" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
      <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="{GREEN}"/>
    </marker>
    <marker id="arr-coral" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
      <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="{CORAL}"/>
    </marker>
    <marker id="arr-blue" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
      <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="{BLUE}"/>
    </marker>
    {defs}
  </defs>
  <rect width="{w}" height="{h}" rx="12" fill="{BG}"/>
  <g font-family="{FONT}" fill="{TEXT}">
    {body}
  </g>
</svg>
'''


def header(title: str, subtitle: str) -> str:
    return (
        f'<text x="28" y="36" font-size="18" font-weight="650" fill="{TEXT}">{escape(title)}</text>'
        f'<text x="28" y="57" font-size="12.5" fill="{MUTED}">{escape(subtitle)}</text>'
    )


def box(x: float, y: float, w: float, h: float, title: str, lines: list[str] = (),
        stroke: str = BORDER, fill: str = PANEL, accent: str | None = None,
        title_size: float = 12.5, line_size: float = 11) -> str:
    parts = [
        f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="8" fill="{fill}" stroke="{stroke}" stroke-width="1.3"/>'
    ]
    if accent:
        parts.append(f'<rect x="{x}" y="{y}" width="4" height="{h}" rx="2" fill="{accent}"/>')
    tx = x + (14 if accent else 12)
    ty = y + 21
    parts.append(f'<text x="{tx}" y="{ty}" font-size="{title_size}" font-weight="620" fill="{TEXT}">{escape(title)}</text>')
    for idx, line in enumerate(lines):
        parts.append(f'<text x="{tx}" y="{ty + 17 + idx * 15}" font-size="{line_size}" fill="{MUTED}">{escape(line)}</text>')
    return "\n".join(parts)


def make_coordinate_system() -> str:
    body = [
        header(
            "Koordinatensystem (Rechtshändig, Z-up) & 4-Chunk-Weltgitter",
            "SI-Einheiten in der Simulation (m, s, kg) · Ganzzahl-Millimeter in JSON-Befehlen (±32.000 mm)"
        ),
        # Linke Karte: 3D-Achsen
        f'<rect x="28" y="76" width="405" height="318" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="46" y="102" font-size="13.5" font-weight="620" fill="{TEXT}">Achsen-Konvention (Rechtshändig)</text>',
        # Bodenebene XY (isometrische Raute)
        f'<polygon points="225,215 335,255 225,295 115,255" fill="{PANEL2}" stroke="{BORDER_STRONG}" stroke-width="1.2"/>',
        f'<text x="225" y="260" text-anchor="middle" font-size="11" fill="{FAINT}">XY-Bodenebene (Z = 0 m)</text>',
        # +Z nach oben
        f'<line x1="225" y1="255" x2="225" y2="128" stroke="{BLUE}" stroke-width="2.6" marker-end="url(#arr-blue)"/>',
        f'<text x="236" y="138" font-size="13" font-weight="650" fill="{BLUE}">+Z (Oben / Höhe)</text>',
        f'<text x="236" y="154" font-size="11" fill="{MUTED}">Gravitation: (0, 0, -9,81 m/s²)</text>',
        # +X nach rechts-unten (Charakter links)
        f'<line x1="225" y1="255" x2="346" y2="294" stroke="{CORAL}" stroke-width="2.6" marker-end="url(#arr-coral)"/>',
        f'<text x="275" y="318" font-size="13" font-weight="650" fill="{CORAL}">+X (Charakter links)</text>',
        # -Y nach vorne-links (Blickrichtung / Front)
        f'<line x1="225" y1="255" x2="112" y2="294" stroke="{GREEN}" stroke-width="2.6" marker-end="url(#arr-green)"/>',
        f'<text x="48" y="318" font-size="13" font-weight="650" fill="{GREEN}">-Y (Vorne / Front)</text>',
        # +Y gestrichelt nach hinten
        f'<line x1="225" y1="255" x2="305" y2="227" stroke="{GREEN}" stroke-width="1.4" stroke-dasharray="4 4" opacity="0.6"/>',
        f'<text x="312" y="228" font-size="11" fill="{MUTED}">+Y (Hinten)</text>',
        # glTF-Umrechnungshinweis
        f'<rect x="46" y="336" width="369" height="44" rx="6" fill="{PANEL2}" stroke="{BORDER}"/>',
        f'<text x="58" y="354" font-size="11.5" font-weight="600" fill="{CYAN}">glTF 2.0 Import-Konvertierung (wind_import):</text>',
        f'<text x="58" y="371" font-size="11" font-family="{MONO}" fill="{TEXT}">Y-up (x, y, z)  →  Z-up (x, -z, y)</text>',

        # Rechte Karte: 64x64 m 4-Chunk-Raster
        f'<rect x="454" y="76" width="418" height="318" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="472" y="102" font-size="13.5" font-weight="620" fill="{TEXT}">64 × 64 m Standardwelt (4 Chunks)</text>',
        f'<text x="472" y="120" font-size="11.5" fill="{MUTED}">Draufsicht auf die XY-Ebene · Grenzen bei X = 0 und Y = 0</text>',
        # 4 Chunks
        # NW (id 2): [-32,0] x [0,+32] -> oben links
        f'<rect x="525" y="140" width="135" height="92" rx="4" fill="#1d2c36" stroke="{CYAN}" stroke-width="1.3"/>',
        f'<text x="592" y="176" text-anchor="middle" font-size="13" font-weight="620" fill="{TEXT}">Chunk 2 (NW)</text>',
        f'<text x="592" y="194" text-anchor="middle" font-size="10.5" font-family="{MONO}" fill="{MUTED}">X [-32..0] · Y [0..+32]</text>',
        # NE (id 3): [0,+32] x [0,+32] -> oben rechts
        f'<rect x="664" y="140" width="135" height="92" rx="4" fill="#1d2c36" stroke="{CYAN}" stroke-width="1.3"/>',
        f'<text x="731" y="176" text-anchor="middle" font-size="13" font-weight="620" fill="{TEXT}">Chunk 3 (NE)</text>',
        f'<text x="731" y="194" text-anchor="middle" font-size="10.5" font-family="{MONO}" fill="{MUTED}">X [0..+32] · Y [0..+32]</text>',
        # SW (id 0): [-32,0] x [-32,0] -> unten links
        f'<rect x="525" y="236" width="135" height="92" rx="4" fill="#1d2c36" stroke="{CYAN}" stroke-width="1.3"/>',
        f'<text x="592" y="272" text-anchor="middle" font-size="13" font-weight="620" fill="{TEXT}">Chunk 0 (SW)</text>',
        f'<text x="592" y="290" text-anchor="middle" font-size="10.5" font-family="{MONO}" fill="{MUTED}">X [-32..0] · Y [-32..0]</text>',
        # SE (id 1): [0,+32] x [-32,0] -> unten rechts
        f'<rect x="664" y="236" width="135" height="92" rx="4" fill="#1d2c36" stroke="{CYAN}" stroke-width="1.3"/>',
        f'<text x="731" y="272" text-anchor="middle" font-size="13" font-weight="620" fill="{TEXT}">Chunk 1 (SE)</text>',
        f'<text x="731" y="290" text-anchor="middle" font-size="10.5" font-family="{MONO}" fill="{MUTED}">X [0..+32] · Y [-32..0]</text>',
        # Mittelpunkt-Kreuz (4-Kachel-Ecke)
        f'<circle cx="662" cy="234" r="6" fill="{AMBER}"/>',
        f'<text x="662" y="348" text-anchor="middle" font-size="11.5" fill="{AMBER}">● Vier-Chunk-Ecke (0, 0): identische Halo-Normalen über Nähte</text>',
        f'<text x="662" y="368" text-anchor="middle" font-size="11" fill="{MUTED}">Generator 1: 1 m Raster (2.048 Tri/Chunk) · Generator 2: 0,25 m (32.768 Tri/Chunk)</text>',
        f'<text x="488" y="188" font-size="10.5" fill="{MUTED}">+32 m</text>',
        f'<text x="488" y="286" font-size="10.5" fill="{MUTED}">-32 m</text>',
        f'<text x="525" y="134" font-size="10.5" fill="{MUTED}">-32 m</text>',
        f'<text x="768" y="134" font-size="10.5" fill="{MUTED}">+32 m</text>',
    ]
    return svg_wrap(900, 418, "Koordinatensystem und 4-Chunk-Weltgitter der Wind Engine", "\n".join(body))


def make_render_pipeline() -> str:
    # 3 Reihen x 5 Boxen (15 Stufen in exakter Ausfuehrungsreihenfolge)
    stages = [
        ("1. Transfers & SPH", ["Wave / Overwash /", "250K SPH (15 Kernel)", "sph.slang, rapids.slang"], BLUE),
        ("2. Sky LUT & SH", ["skyMain (384×128)", "projectMain (L2 SH)", "sky_hillaire.slang"], CYAN),
        ("3. 3D-Windfeld", ["windFieldMain", "64×64×16 RGBA16F", "12-Schritt Lee-Raymarch"], CYAN),
        ("4. Culling (Pass 1)", ["classifyClusters (Hi-Z)", "cullMain + classifyEye", "grassCull / Compact"], CYAN),
        ("5. Schatten-Atlas", ["3× 2048² D32_SFLOAT", "Terrain, Felsen LOD2,", "Gras (shadowMain)"], AMBER),
        ("6. Spiegel & Luft", ["Planare Spiegelung", "384² Luft-Hemisphäre", "(Snell-Fenster)"], AMBER),
        ("7. Opake Szene", ["6 MRTs (HDR+ID+G-Buf)", "Felsen Pass 1 +", "Hi-Z Reduce + Pass 2"], GREEN),
        ("8. Compute-Gras", ["1 Indirect Call (2 Draws):", "25 Vtx Primär +", "160 Vtx Detail (<20 m)"], GREEN),
        ("9. Wasser-Snapshot", ["MSAA-Resolve / Kopie", "direct, indirect, depth", "für Brechung"], BLUE),
        ("10. Wasser & Gischt", ["waterMain + Wasserfall", "Tropfen + mistMain", "Snell / TIR Unterwasser"], BLUE),
        ("11. GTAO", ["gtaoMain (16 / 80 Taps)", "Normalen-Packung", "gtao.slang"], PURPLE),
        ("12. Global Illum.", ["giMain (1/6 Res, DDA)", "giResolve (Bilateral)", "128×128×64 Probes"], PURPLE),
        ("13. Kontaktschatten", ["contactMain (<= 12 m)", "8 Screen-Space-Schritte", "composite.slang"], PURPLE),
        ("14. Volumetrik & Mix", ["fogMain (160×90×48)", "composeMain (HDR)", "Unterwasser-Extinktion"], PURPLE),
        ("15. TAA, Bloom, AgX", ["taaMain (5 Klassen)", "exposure + 4-Mip Bloom", "displayMain → ImGui"], CORAL),
    ]
    body = [
        header(
            "Vulkan 1.3 Render-Pipeline — Exakte Pass-Reihenfolge pro Frame",
            "2 Frames-in-Flight · 40 GPU-Zeitstempel · Synchronization2 · Zielbudget 1080p: GPU P95 ≤ 8,0 ms"
        )
    ]
    w, h = 164, 88
    gap_x, gap_y = 14, 24
    start_x, start_y = 28, 82

    for idx, (title, lines, color) in enumerate(stages):
        row = idx // 5
        col = idx % 5
        x = start_x + col * (w + gap_x)
        y = start_y + row * (h + gap_y)
        body.append(box(x, y, w, h, title, lines, stroke=BORDER, fill=PANEL, accent=color, title_size=11.5, line_size=10))
        if col < 4:
            body.append(f'<line x1="{x + w}" y1="{y + h/2}" x2="{x + w + gap_x - 2}" y2="{y + h/2}" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>')
        elif row < 2:
            # Pfeil zur naechsten Zeile links
            nx = start_x + w / 2
            ny = y + h + gap_y
            mid_y = y + h + gap_y / 2
            body.append(
                f'<path d="M {x + w/2} {y + h} L {x + w/2} {mid_y} L {nx} {mid_y} L {nx} {ny - 2}" '
                f'fill="none" stroke="{MUTED}" stroke-width="1.4" stroke-dasharray="4 3" marker-end="url(#arr)"/>'
            )

    # Legende + Budgets unten
    ly = 426
    legend = [
        (BLUE, "Transfer / Wasser & SPH"),
        (CYAN, "Compute: Himmel, Wind & Culling"),
        (AMBER, "Vor-Pässe: Schatten & Spiegelung"),
        (GREEN, "Haupt-Geometrie (Opak & Gras)"),
        (PURPLE, "Beleuchtung & Atmosphäre"),
        (CORAL, "Temporal-Resolve & Display"),
    ]
    lx = 28
    for col, label in legend:
        body.append(f'<rect x="{lx}" y="{ly}" width="10" height="10" rx="2" fill="{col}"/>')
        body.append(f'<text x="{lx + 15}" y="{ly + 9}" font-size="10.8" fill="{MUTED}">{escape(label)}</text>')
        lx += len(label) * 6.3 + 28

    body.append(f'<rect x="28" y="450" width="874" height="36" rx="6" fill="{PANEL2}" stroke="{BORDER}"/>')
    body.append(
        f'<text x="42" y="472" font-size="11.5" fill="{TEXT}">'
        f'Pass-Budgets (1080p TAA):  '
        f'<tspan fill="{CYAN}">GPU P95 ≤ 8,0 ms</tspan>  ·  '
        f'<tspan fill="{GREEN}">Gras ≤ 1,8 ms</tspan>  ·  '
        f'<tspan fill="{BLUE}">Wasser ≤ 1,0 / 3,5 ms</tspan>  ·  '
        f'<tspan fill="{PURPLE}">Post P50 ≤ 0,70 ms / P95 ≤ 1,10 ms</tspan>  ·  '
        f'<tspan fill="{AMBER}">VRAM ≤ 4 GiB</tspan>'
        f'</text>'
    )
    return svg_wrap(930, 504, "Vulkan 1.3 Render-Pipeline Pass-Reihenfolge", "\n".join(body))


def make_wind_field_lee_shadow() -> str:
    defs = (
        '<linearGradient id="wind-grad" x1="0" y1="0" x2="1" y2="0">'
        '<stop offset="0%" stop-color="#5eb8d9" stop-opacity="0.32"/>'
        '<stop offset="50%" stop-color="#5eb8d9" stop-opacity="0.08"/>'
        '<stop offset="100%" stop-color="#5eb8d9" stop-opacity="0.22"/>'
        '</linearGradient>'
        '<linearGradient id="lee-grad" x1="0" y1="0" x2="1" y2="0">'
        '<stop offset="0%" stop-color="#2b6f94" stop-opacity="0.45"/>'
        '<stop offset="100%" stop-color="#2b6f94" stop-opacity="0.0"/>'
        '</linearGradient>'
    )
    body = [
        header(
            "Gemeinsames 3D-GPU-Windfeld mit Lee-Windschatten (WIND-21)",
            "Hindernis-Voxel 128×128×32 (R8) · Wind-Volumen 64×64×16 (RGBA16F) · 12-Schritt-Gegenwind-Raymarch"
        ),
        f'<rect x="28" y="76" width="844" height="270" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        # Windprofil links (Log-Law)
        f'<text x="48" y="102" font-size="12" font-weight="620" fill="{CYAN}">Luv-Seite (offen)</text>',
        f'<text x="48" y="118" font-size="11" fill="{MUTED}">shelter = 1,00 · Log-Profil z_AGL</text>',
        # Windpfeile links (laenger mit Hoehe)
        f'<line x1="56" y1="145" x2="210" y2="145" stroke="{CYAN}" stroke-width="2.4" marker-end="url(#arr-cyan)"/>',
        f'<line x1="56" y1="178" x2="195" y2="178" stroke="{CYAN}" stroke-width="2.1" marker-end="url(#arr-cyan)"/>',
        f'<line x1="56" y1="212" x2="175" y2="212" stroke="{CYAN}" stroke-width="1.8" marker-end="url(#arr-cyan)"/>',
        f'<line x1="56" y1="246" x2="152" y2="246" stroke="{CYAN}" stroke-width="1.5" marker-end="url(#arr-cyan)"/>',
        f'<text x="56" y="138" font-size="10.5" fill="{MUTED}">Höhenwind (schnell, z. B. 3,5 m/s)</text>',
        f'<text x="56" y="264" font-size="10.5" fill="{MUTED}">Bodennah (Reibung z₀ = 0,03 m)</text>',

        # Lee-Windschatten-Keil hinter dem Huegel/Fels (~1:6 Wiederanlegen)
        f'<path d="M 385 162 C 470 165, 590 215, 725 282 L 395 282 Z" fill="url(#lee-grad)"/>',
        f'<path d="M 385 162 C 470 165, 590 215, 725 282" fill="none" stroke="{CYAN}" stroke-width="1.6" stroke-dasharray="6 4"/>',
        f'<text x="515" y="218" text-anchor="middle" font-size="12.5" font-weight="620" fill="{BLUE}">Lee-Windschatten-Zone</text>',
        f'<text x="515" y="236" text-anchor="middle" font-size="11" fill="{MUTED}">shelter → 0,40 (ca. 1:6 Wiederanlegen)</text>',
        f'<text x="515" y="253" text-anchor="middle" font-size="10.5" fill="{MUTED}">beruhigte Halme &amp; sanftere Kräuselung</text>',

        # Stroemung ueber den Kamm
        f'<path d="M 225 145 C 300 142, 345 126, 405 128 C 480 130, 580 152, 835 162" fill="none" stroke="{CYAN}" stroke-width="2.2" marker-end="url(#arr-cyan)"/>',
        f'<path d="M 205 178 C 285 174, 330 148, 395 148 C 475 148, 595 178, 835 202" fill="none" stroke="{CYAN}" stroke-width="1.8" opacity="0.85" marker-end="url(#arr-cyan)"/>',

        # Boden & steiler Huegel / Fels (aus TerrainChunkMesh & RockProxy)
        f'<path d="M 38 282 L 240 282 Q 290 280 322 212 Q 355 142 390 162 Q 418 182 435 282 L 860 282 L 860 335 L 38 335 Z" fill="#2c353d" stroke="{BORDER_STRONG}" stroke-width="1.5"/>',
        # Felsen auf dem Kamm
        f'<polygon points="355,168 380,145 402,158 398,184 358,185" fill="{ROCK}" stroke="{MUTED}" stroke-width="1.2"/>',
        f'<text x="355" y="242" text-anchor="middle" font-size="11.5" font-weight="600" fill="{TEXT}">Hügel / Fels</text>',
        f'<text x="355" y="258" text-anchor="middle" font-size="10" fill="{MUTED}">TerrainChunkMesh</text>',
        f'<text x="355" y="272" text-anchor="middle" font-size="10" fill="{MUTED}">+ RockProxy</text>',

        # 12-Schritt-Raymarch Visualisierung von Punkt P in der Lee-Zone nach links-oben
        f'<circle cx="525" cy="276" r="4.5" fill="{AMBER}"/>',
        f'<line x1="525" y1="276" x2="388" y2="195" stroke="{AMBER}" stroke-width="1.6" stroke-dasharray="3 3" marker-end="url(#arr-amber)"/>',
        f'<line x1="525" y1="276" x2="395" y2="165" stroke="{AMBER}" stroke-width="1.4" stroke-dasharray="3 3" opacity="0.8"/>',
        f'<text x="536" y="274" font-size="10.8" fill="{AMBER}">Punkt P: 12 Schritte gegen den Wind (0,55–15,35 m, 3 Höhen)</text>',

        # Wiederanlegen rechts
        f'<line x1="740" y1="258" x2="840" y2="258" stroke="{CYAN}" stroke-width="2" marker-end="url(#arr-cyan)"/>',
        f'<text x="788" y="248" text-anchor="middle" font-size="11" fill="{CYAN}">Wiederanlegen</text>',

        # Gras-Symbole (links gebogen, in Lee aufrecht, rechts wieder gebogen)
        f'<path d="M 120 282 Q 134 266 150 264 M 136 282 Q 150 266 166 264 M 152 282 Q 166 266 182 264" fill="none" stroke="{GREEN}" stroke-width="2.2" stroke-linecap="round"/>',
        f'<path d="M 465 282 Q 467 264 470 258 M 480 282 Q 483 264 486 258 M 495 282 Q 498 264 501 258" fill="none" stroke="{GREEN}" stroke-width="2.2" stroke-linecap="round"/>',
        f'<path d="M 755 282 Q 768 266 782 264 M 770 282 Q 783 266 797 264" fill="none" stroke="{GREEN}" stroke-width="2.2" stroke-linecap="round"/>',

        # 3 Konsumenten unten
        box(28, 362, 270, 74, "1. Gras, Klee & Wildblumen", ["1 Hardware-3D-Lookup in grass.slang", "Windböen + beruhigtes Flattern im Lee"], accent=GREEN),
        box(315, 362, 270, 74, "2. See- & Fluss-Oberfläche", ["water.slang: ripple() bei z + 0,30 m", "Wellensteilheit & Kaustik-Modulation"], accent=BLUE),
        box(602, 362, 270, 74, "3. Wasserfall & Gischt-Nebel", ["Stokes-Drift (dragK 0,85 / 12,0 s⁻¹)", "Aerosol-Wolken treiben synchron im Wind"], accent=CYAN),
    ]
    return svg_wrap(900, 456, "Gemeinsames 3D-GPU-Windfeld mit Lee-Windschatten", "\n".join(body), defs=defs)


def make_streaming_ring() -> str:
    body = [
        header(
            "15-km²-Streaming-Ring für Wiesen (MeadowStreamingRing, WIND-20)",
            "Konstanter O(1)-Speicher (6,89 MiB statt 24,64 GiB naiv) · Toroidale Kachel-Wiederverwendung ohne Pop-in"
        ),
        # Linke Grafik: 8x8 Kachelgitter mit Fade-Kreisen
        f'<rect x="28" y="76" width="442" height="352" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="48" y="102" font-size="13" font-weight="620" fill="{TEXT}">Aktiver 64 × 64 m Ring um die Kamera (8 × 8 Kacheln à 8 m)</text>',
    ]
    gx, gy, cell = 78, 120, 34
    for r in range(8):
        for c in range(8):
            cx = gx + c * cell
            cy = gy + r * cell
            # Highlight 1 rechte Spalte als "neu nachgeladen"
            fill = "#223b38" if c == 7 else "#1b2831"
            stroke = GREEN if c == 7 else BORDER
            body.append(f'<rect x="{cx}" y="{cy}" width="{cell}" height="{cell}" fill="{fill}" stroke="{stroke}" stroke-width="1"/>')
            body.append(f'<text x="{cx + cell/2}" y="{cy + cell/2 + 3.5}" text-anchor="middle" font-size="8.5" font-family="{MONO}" fill="{FAINT}">{c},{r}</text>')

    center_x = gx + 4 * cell
    center_y = gy + 4 * cell
    # Min-Randabstand (27 m -> 27/32 * 136 = 114.7)
    body.append(f'<circle cx="{center_x}" cy="{center_y}" r="115" fill="none" stroke="{CORAL}" stroke-width="1.4" stroke-dasharray="5 4"/>')
    # Fade-Ende (25 m -> 106 px)
    body.append(f'<circle cx="{center_x}" cy="{center_y}" r="106" fill="none" stroke="{AMBER}" stroke-width="1.8"/>')
    # Fade-Start (20 m -> 85 px)
    body.append(f'<circle cx="{center_x}" cy="{center_y}" r="85" fill="none" stroke="{GREEN}" stroke-width="1.8"/>')
    # Kamera + Hysterese-Totzone
    body.append(f'<rect x="{center_x - 21}" y="{center_y - 21}" width="42" height="42" rx="4" fill="none" stroke="{CYAN}" stroke-width="1.4" stroke-dasharray="3 2"/>')
    body.append(f'<circle cx="{center_x}" cy="{center_y}" r="5.5" fill="{CYAN}"/>')
    body.append(f'<text x="{center_x + 9}" y="{center_y - 7}" font-size="10.5" font-weight="620" fill="{CYAN}">Kamera</text>')
    # Bewegungsrichtung
    body.append(f'<line x1="{center_x + 8}" y1="{center_y}" x2="{center_x + 52}" y2="{center_y}" stroke="{CYAN}" stroke-width="2" marker-end="url(#arr-cyan)"/>')

    # Legende unter Kacheln
    body.append(f'<text x="48" y="410" font-size="10.8" fill="{GREEN}">— Fade-Start 20 m   <tspan fill="{AMBER}">— Fade-Ende 25 m</tspan>   <tspan fill="{CORAL}">-- Rand ≥ 27 m</tspan></text>')

    # Rechte Seite: Erklaerungs-Boxen
    body.extend([
        box(490, 76, 382, 82, "Toroidales Slot-Mapping (O(1) Speicher)", [
            "Slot-Index = (ty mod 8) · 8 + (tx mod 8)",
            "Beim Weitergehen werden nur neue Randkacheln (grün) erzeugt,",
            "alle inneren Kacheln bleiben unverändert im Speicher."
        ], accent=GREEN),
        box(490, 170, 382, 82, "Hysterese & Pop-freies Ausblenden", [
            "Totzone: halbe Kachel + 1 m Hysterese (= 5 m) verhindert Flackern.",
            "Halme blenden zwischen 20 m und 25 m weich auf Höhe 0 aus —",
            "noch bevor der Kachelrand bei mindestens 27 m erreicht wird."
        ], accent=AMBER),
        box(490, 264, 382, 82, "Weltfester Determinismus (splitmix64)", [
            "Jede Zelle erhält ihren Seed rein aus Weltkoordinaten (gx, gy).",
            "Egal aus welcher Richtung man ankommt: Halmposition, Drehung",
            "und Variation sind bit-identisch. 0 Heap-Allokationen im Lauf."
        ], accent=CYAN),
        box(490, 358, 382, 70, "Speichervergleich bei 15 km² (3.873 × 3.873 m)", [
            "Naiv (volle Welt): ~24,64 GiB (≈ 413 Mio. Instanzen à 64 B)",
            "Streaming-Ring: 6,89 MiB fest (112.896 Instanzen) · 4 KiB-Pages"
        ], accent=PURPLE),
    ])
    return svg_wrap(900, 448, "15-km²-Streaming-Ring für Wiesen", "\n".join(body))


def make_snell_window() -> str:
    defs = (
        '<linearGradient id="sky-top" x1="0" y1="0" x2="0" y2="1">'
        '<stop offset="0%" stop-color="#22435e"/>'
        '<stop offset="100%" stop-color="#366280"/>'
        '</linearGradient>'
        '<linearGradient id="water-deep" x1="0" y1="0" x2="0" y2="1">'
        '<stop offset="0%" stop-color="#174459"/>'
        '<stop offset="100%" stop-color="#0d2532"/>'
        '</linearGradient>'
    )
    body = [
        header(
            "Unterwasser-Optik & Snell-Fenster bei 48,6° (WIND-19)",
            "Lokale Medienerkennung · Totalreflexion (TIR) · 384² Luft-Hemisphäre · Beer-Lambert-Absorption · TAA-Tauchschutz"
        ),
        f'<rect x="28" y="76" width="540" height="330" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        # Luft-Bereich oben
        f'<rect x="34" y="82" width="528" height="106" rx="6" fill="url(#sky-top)"/>',
        # Wasser-Bereich unten
        f'<rect x="34" y="188" width="528" height="212" rx="6" fill="url(#water-deep)"/>',
        # Wasseroberflaeche (leichte Welle)
        f'<path d="M 34 188 Q 100 183 166 188 T 298 188 T 430 188 T 562 188" fill="none" stroke="{WATER_LIGHT}" stroke-width="2.6"/>',
        f'<text x="50" y="106" font-size="12" font-weight="620" fill="{TEXT}">Luft (Brechungsindex n₁ = 1,000)</text>',
        f'<text x="50" y="123" font-size="10.8" fill="#c7e2f0">384×384 stereografische Luft-Hemisphäre (Himmel, Ufer, Wasserfall)</text>',
        f'<text x="50" y="210" font-size="12" font-weight="620" fill="{CYAN}">Wasser (n₂ = 1,333 · F₀ = 0,02037)</text>',

        # Seeboden + Felsen unten
        f'<path d="M 34 366 Q 160 352 290 364 T 562 356 L 562 400 L 34 400 Z" fill="#2d3438"/>',
        f'<ellipse cx="465" cy="356" rx="34" ry="18" fill="{ROCK}" stroke="{MUTED}" stroke-width="1"/>',
        f'<text x="465" y="360" text-anchor="middle" font-size="10.5" fill="{TEXT}">Grund / Fels</text>',

        # Unterwasser-Kamera bei (280, 320)
        f'<circle cx="280" cy="320" r="7" fill="{AMBER}" stroke="{TEXT}" stroke-width="1.5"/>',
        f'<text x="280" y="346" text-anchor="middle" font-size="11.5" font-weight="620" fill="{AMBER}">Unterwasser-Kamera</text>',

        # Lotrechte Normale
        f'<line x1="280" y1="320" x2="280" y2="128" stroke="{MUTED}" stroke-width="1.2" stroke-dasharray="4 4"/>',

        # Snell-Kegel (48,6 Grad): dx = 132 * tan(48.6°) = 150 -> x = 130 und 430 bei y=188
        f'<polygon points="280,320 132,188 428,188" fill="{CYAN}" fill-opacity="0.16"/>',
        f'<line x1="280" y1="320" x2="132" y2="188" stroke="{CYAN}" stroke-width="2"/>',
        f'<line x1="280" y1="320" x2="428" y2="188" stroke="{CYAN}" stroke-width="2"/>',
        # Gebrochene Strahlen in die Luft
        f'<line x1="240" y1="284" x2="240" y2="188" stroke="{GREEN}" stroke-width="1.8" opacity="0"/>',
        f'<line x1="280" y1="320" x2="225" y2="188" stroke="{GREEN}" stroke-width="2"/>',
        f'<line x1="225" y1="188" x2="160" y2="112" stroke="{GREEN}" stroke-width="2" marker-end="url(#arr-green)"/>',
        f'<text x="280" y="176" text-anchor="middle" font-size="12" font-weight="650" fill="{GREEN}">Snell-Fenster (&lt; 48,6°): Blick in Himmel &amp; Ufer</text>',
        f'<text x="316" y="256" font-size="11.5" font-weight="620" fill="{CYAN}">θ_c = 48,6°</text>',
        f'<text x="316" y="271" font-size="10" fill="{MUTED}">arcsin(1 / 1,333)</text>',

        # Totalreflexion (TIR) ausserhalb > 48.6°
        f'<line x1="280" y1="320" x2="485" y2="188" stroke="{CORAL}" stroke-width="2"/>',
        f'<line x1="485" y1="188" x2="470" y2="338" stroke="{CORAL}" stroke-width="2" marker-end="url(#arr-coral)"/>',
        f'<text x="488" y="232" text-anchor="middle" font-size="11.5" font-weight="620" fill="{CORAL}">Totalreflexion</text>',
        f'<text x="488" y="247" text-anchor="middle" font-size="10.2" fill="{MUTED}">θ &gt; 48,6° · F = 1,0</text>',
        f'<text x="488" y="261" text-anchor="middle" font-size="10.2" fill="{MUTED}">spiegelt Seeboden</text>',

        # Rechte Infoboxen
        box(588, 76, 284, 98, "1. Exakte Medienerkennung", [
            "cullMain klassifiziert die Kamera",
            "gegen das verschobene Wasserdreieck.",
            "nearHeight(at) schneidet exakt die",
            "Nahebene → Halb-Tauch-Kamera möglich."
        ], accent=CYAN),
        box(588, 186, 284, 104, "2. Beer-Lambert-Absorption", [
            "σ = (0,93 · 0,442 · 0,316) m⁻¹",
            "Rot verschwindet zuerst, Blau-Grün",
            "bleibt am tiefsten. Einmalige Extinktion",
            "+ asymptotische Volumenstreuung."
        ], accent=BLUE),
        box(588, 302, 284, 104, "3. TAA-Tauchschutz", [
            "TAA kodiert Medium-Bits (wet/guard/eye).",
            "Bei Luft↔Wasser-Wechsel oder Schnitt",
            "der Nahebene wird Historie sauber",
            "zurückgesetzt — 0 Geisterbilder."
        ], accent=AMBER),
    ]
    return svg_wrap(900, 424, "Unterwasser-Optik und Snell-Fenster bei 48,6 Grad", "\n".join(body), defs=defs)


def make_shadow_cascades() -> str:
    body = [
        header(
            "3-Kaskaden-Schatten (CSM + PCSS) & Screen-Space-Kontaktschatten (WIND-28)",
            "Atlas 6144 × 2048 (D32_SFLOAT) · Texel-Snapping gegen Kantenflimmern · 13-Tap Blocker + 24-Tap Vogel-PCF"
        ),
        # Links: Kaskaden-Draufsicht (konzentrische Kreise)
        f'<rect x="28" y="76" width="430" height="330" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="46" y="102" font-size="13" font-weight="620" fill="{TEXT}">Konzentrische Schatten-Kaskaden (Landschaft: 46 m)</text>',
        # Tile 2 (46 m)
        f'<circle cx="243" cy="252" r="134" fill="{BLUE}" fill-opacity="0.10" stroke="{BLUE}" stroke-width="1.8"/>',
        f'<text x="243" y="136" text-anchor="middle" font-size="11.5" font-weight="600" fill="{BLUE}">Kaskade 2 · Radius 46 m (Fernbereich &amp; GI)</text>',
        # Tile 1 (15 m)
        f'<circle cx="243" cy="252" r="82" fill="{CYAN}" fill-opacity="0.14" stroke="{CYAN}" stroke-width="1.8"/>',
        f'<text x="243" y="187" text-anchor="middle" font-size="11.2" font-weight="600" fill="{CYAN}">Kaskade 1 · Radius 15 m</text>',
        # Tile 0 (4.5 m)
        f'<circle cx="243" cy="252" r="38" fill="{GREEN}" fill-opacity="0.22" stroke="{GREEN}" stroke-width="2"/>',
        f'<text x="243" y="255" text-anchor="middle" font-size="10.8" font-weight="620" fill="{TEXT}">Kaskade 0</text>',
        f'<text x="243" y="269" text-anchor="middle" font-size="9.8" fill="{GREEN}">4,5 m (Detail)</text>',
        # Ueberblendzone
        f'<circle cx="243" cy="252" r="68" fill="none" stroke="{AMBER}" stroke-width="1.2" stroke-dasharray="4 3"/>',
        f'<text x="243" y="395" text-anchor="middle" font-size="10.8" fill="{AMBER}">Weicher radialer Übergang zwischen 70 % und 90 % des Radius</text>',

        # Rechts oben: 6144 x 2048 Atlas-Layout
        f'<rect x="478" y="76" width="394" height="122" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="496" y="102" font-size="13" font-weight="620" fill="{TEXT}">Schatten-Atlas (6144 × 2048 · 3 × 2048²)</text>',
        f'<rect x="496" y="114" width="114" height="66" rx="5" fill="#1d2f2b" stroke="{GREEN}" stroke-width="1.5"/>',
        f'<text x="553" y="144" text-anchor="middle" font-size="11.5" font-weight="620" fill="{TEXT}">Tile 0</text>',
        f'<text x="553" y="162" text-anchor="middle" font-size="10" fill="{GREEN}">2048² · 4,5 m</text>',
        f'<rect x="618" y="114" width="114" height="66" rx="5" fill="#1a2c36" stroke="{CYAN}" stroke-width="1.5"/>',
        f'<text x="675" y="144" text-anchor="middle" font-size="11.5" font-weight="620" fill="{TEXT}">Tile 1</text>',
        f'<text x="675" y="162" text-anchor="middle" font-size="10" fill="{CYAN}">2048² · 15 m</text>',
        f'<rect x="740" y="114" width="114" height="66" rx="5" fill="#1d2738" stroke="{BLUE}" stroke-width="1.5"/>',
        f'<text x="797" y="144" text-anchor="middle" font-size="11.5" font-weight="620" fill="{TEXT}">Tile 2</text>',
        f'<text x="797" y="162" text-anchor="middle" font-size="10" fill="{BLUE}">2048² · 46 m</text>',

        # Rechts Mitte: PCSS
        box(478, 210, 394, 92, "PCSS — Physikalisch weiche Halbschatten", [
            "1. 13-Tap Blocker-Suche bestimmt Abstand zum Schattenwerfer.",
            "2. Halbschattenbreite wächst mit dem Abstand (0,62–13,0 Texel).",
            "3. 24-Tap Vogel-Scheibe + 8×8 Blue-Noise verhindert Streifen."
        ], accent=AMBER),

        # Rechts Unten: Kontaktschatten
        box(478, 314, 394, 92, "Screen-Space-Kontaktschatten (contactMain)", [
            "Ergänzt den Atlas im Nahbereich (0–12 m, weich ab 8 m).",
            "8 kurze Raymarch-Schritte zur Sonne (2,2–8,5 cm Reichweite):",
            "verankert Grashalme, Kiesel & Roboterfüße direkt am Boden."
        ], accent=PURPLE),
    ]
    return svg_wrap(900, 426, "CSM Schatten-Kaskaden, PCSS und Kontaktschatten", "\n".join(body))


def make_meshlet_hiz_culling() -> str:
    body = [
        header(
            "GPU-Meshlets, Two-Pass Hi-Z Culling & Bindless-4K (WIND-30)",
            "Bis zu 5,82 Mio. Quelldreiecke im Felsental · 80 % verworfen · 0 fehlende Sichtbarkeitspixel"
        ),
        # Obere Kette: Pass 1
        box(28, 80, 178, 96, "1. Meshlet-Cluster", [
            "WM01 Binärformat:",
            "≤ 64 Vertices / ≤ 124 Tri",
            "Sphere + Kegel (40 B;",
            "GPU-Candidate: 48 B)"
        ], accent=CYAN),
        f'<line x1="206" y1="128" x2="230" y2="128" stroke="{MUTED}" stroke-width="1.8" marker-end="url(#arr)"/>',
        box(232, 80, 210, 96, "2. Pass 1: classifyClusters", [
            "① LOD nach Pixelgröße (0..2)",
            "② Frustum (+ 1 Px Rand)",
            "③ Backface-Normalenkegel",
            "④ Vorframe-Hi-Z-Tiefentest"
        ], accent=BLUE),
        f'<line x1="442" y1="108" x2="478" y2="108" stroke="{GREEN}" stroke-width="1.8" marker-end="url(#arr-green)"/>',
        f'<text x="459" y="100" text-anchor="middle" font-size="10" fill="{GREEN}">sichtbar</text>',
        box(480, 76, 184, 64, "Pass-1 Indirect Draw", [
            "cliffVertex + cliffPixel",
            "Bindless-4K (32 Slots)"
        ], accent=GREEN),

        # Verdeckte Cluster -> Deferred
        f'<path d="M 442 152 L 462 152 L 462 214 L 478 214" fill="none" stroke="{AMBER}" stroke-width="1.8" marker-end="url(#arr-amber)"/>',
        f'<text x="415" y="198" font-size="10" fill="{AMBER}">vorläufig verdeckt</text>',
        box(480, 180, 184, 68, "Deferred-Liste", [
            "Nicht sofort wegwerfen!",
            "Könnte durch Kamerabewegung",
            "neu aufgedeckt sein."
        ], accent=AMBER),

        # Hi-Z Build
        f'<line x1="664" y1="108" x2="690" y2="108" stroke="{MUTED}" stroke-width="1.8" marker-end="url(#arr)"/>',
        box(692, 76, 180, 92, "3. Hi-Z-Pyramide", [
            "reduceDepth (hiz.slang)",
            "Aktueller Tiefenpuffer:",
            "4×4 Max, dann 2×2 Max",
            "bis 1×1 Pyramide"
        ], accent=PURPLE),

        # Pass 2 Recovery
        f'<line x1="782" y1="168" x2="782" y2="196" stroke="{PURPLE}" stroke-width="1.8" marker-end="url(#arr)"/>',
        f'<line x1="664" y1="226" x2="690" y2="226" stroke="{AMBER}" stroke-width="1.8" marker-end="url(#arr-amber)"/>',
        box(692, 198, 180, 86, "4. Pass 2: recoverClusters", [
            "Prüft Deferred-Liste gegen",
            "aktuelle Hi-Z-Pyramide →",
            "Pass-2 Indirect Draw",
            "→ 0 Aufdeckungs-Löcher"
        ], accent=CORAL),

        # Unten: Bindless 4K-Materialien & 4 Finishes
        f'<rect x="28" y="302" width="844" height="106" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="46" y="326" font-size="13" font-weight="620" fill="{TEXT}">Bindless-4K-Materialsystem (32 Textur-Slots × 4 Oberflächen-Finishes)</text>',
        box(46, 338, 250, 56, "9 residente 4K-Kartensätze (13 Mips)", [
            "6 Felsen-Scans + Flusskiesel + Moosfels",
            "+ Waldboden (NonUniformResourceIndex)"
        ], fill=PANEL2, accent=CYAN, title_size=11.2, line_size=10),
        box(314, 338, 256, 56, "4 kombinierbare Cliff-Finishes", [
            "bare (nackt) · moss (Moos) ·",
            "scree (Geröll) · humus (Waldboden)"
        ], fill=PANEL2, accent=GREEN, title_size=11.2, line_size=10),
        box(588, 338, 266, 56, "Wichtige Grenze (MSAA)", [
            "Two-Pass Hi-Z nur bei single_sample aktiv,",
            "da 4×-MSAA Sample-Zero-Resolve nicht konservativ ist."
        ], fill=PANEL2, accent=AMBER, title_size=11.2, line_size=10),
    ]
    return svg_wrap(900, 426, "GPU-Meshlets, Two-Pass Hi-Z Culling und Bindless-4K-Materialien", "\n".join(body))


def make_heightmap_ground_blending() -> str:
    body = [
        header(
            "Organisches 4K-Height-Map-Boden-Blending & Triplanar-Projektion (WIND-21)",
            "Statt flacher Alpha-Überblendung setzen sich erhabene Kiesel und Felsrippen per Höhenkarte natürlich durch"
        ),
        # Links oben: Lineares Alpha-Blending (Problem)
        f'<rect x="28" y="76" width="408" height="148" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="46" y="102" font-size="13" font-weight="620" fill="{CORAL}">Klassisch: Lineares Alpha-Blending (flach / verwaschen)</text>',
        f'<rect x="46" y="120" width="372" height="58" rx="6" fill="#2e3b30" stroke="{BORDER}"/>',
        f'<rect x="210" y="120" width="208" height="58" rx="6" fill="#5e5246" fill-opacity="0.55"/>',
        f'<text x="125" y="153" text-anchor="middle" font-size="11.5" fill="{TEXT}">Moos / Waldboden</text>',
        f'<text x="315" y="153" text-anchor="middle" font-size="11.5" fill="{TEXT}">Kies / Fels (halbtransparent)</text>',
        f'<text x="46" y="204" font-size="11" fill="{MUTED}">Übergang wirkt wie aufgeklebte Folie — Steine und Erde mischen sich matschig.</text>',

        # Rechts oben: Height-Map-Blending (Wind Engine)
        f'<rect x="456" y="76" width="416" height="148" rx="10" fill="{PANEL}" stroke="{GREEN}" stroke-width="1.4"/>',
        f'<text x="474" y="102" font-size="13" font-weight="620" fill="{GREEN}">Wind Engine: Height-Map-Wettbewerb (reliefMix)</text>',
        # Bodenprofil-Querschnitt mit Kieseln & Erde
        f'<rect x="474" y="120" width="380" height="58" rx="6" fill="#243026" stroke="{BORDER}"/>',
        # Kiesel-Kuppen ragen ueber Moos/Erde heraus
        f'<ellipse cx="555" cy="158" rx="22" ry="13" fill="{ROCK}" stroke="{MUTED}"/>',
        f'<ellipse cx="604" cy="162" rx="18" ry="11" fill="{ROCK}" stroke="{MUTED}"/>',
        f'<ellipse cx="655" cy="154" rx="26" ry="16" fill="{ROCK}" stroke="{MUTED}"/>',
        f'<ellipse cx="712" cy="151" rx="28" ry="17" fill="{ROCK}" stroke="{MUTED}"/>',
        f'<ellipse cx="772" cy="153" rx="30" ry="17" fill="{ROCK}" stroke="{MUTED}"/>',
        f'<ellipse cx="822" cy="156" rx="24" ry="14" fill="{ROCK}" stroke="{MUTED}"/>',
        # Erde/Moos fuellt die Fugen links staerker als rechts
        f'<path d="M 474 148 Q 520 146 575 156 Q 625 166 680 172 L 854 176 L 854 178 L 474 178 Z" fill="#3a5238" fill-opacity="0.88"/>',
        f'<text x="474" y="204" font-size="11" fill="{MUTED}">4K-Displacement-Karten (R8, 13 Mips): Moos sitzt in Fugen, Steinkuppen bleiben scharf.</text>',

        # Unten: 4 Bausteine des Boden-Shaders (ground_blend.slang & ground_root.slang)
        box(28, 242, 198, 126, "1. Triplanar (pow 5)", [
            "Projiziert Texturen aus",
            "X-, Y- und Z-Richtung.",
            "Keine Verzerrung an",
            "Steilwänden und für",
            "Phase-2-Voxel bereit."
        ], accent=CYAN),
        box(242, 242, 200, 126, "2. Anti-Tiling", [
            "Sanfter Domain-Warp",
            "(groundMacroWarp) plus",
            "gedrehte 0,29× Makro-",
            "Helligkeitsmodulation",
            "bricht Kachelmuster auf."
        ], accent=BLUE),
        box(458, 242, 198, 126, "3. Vier 4K-Materialien", [
            "0: ganges_river_pebbles",
            "1: mossy_rock",
            "2: forest_floor",
            "3: stony_dirt_path",
            "(geteilt: ~171 MiB VRAM)"
        ], accent=AMBER),
        box(672, 242, 200, 126, "4. Wurzel-Harmonisierung", [
            "ground_root.slang teilt",
            "exakt denselben Farbton",
            "mit Grashalmen (0–9,5 cm)",
            "→ kein dunkler Schnitt",
            "am Halmansatz."
        ], accent=GREEN),
    ]
    return svg_wrap(900, 386, "Organisches 4K-Height-Map-Boden-Blending und Triplanar-Projektion", "\n".join(body))


def make_terrain_chunk_boundary() -> str:
    body = [
        header(
            "Die TerrainChunkMesh-Grenze — Vorbereitung auf 3D-Voxel-Terraforming",
            "Kein Modul außerhalb von world_core darf ein 2,5D-Höhenfeld direkt lesen (geprüft per Clang-AST & ninja -t deps)"
        ),
        # Links: world_core Innenleben (austauschbar)
        f'<rect x="28" y="78" width="290" height="316" rx="10" fill="{PANEL}" stroke="{CYAN}" stroke-width="1.6"/>',
        f'<text x="46" y="104" font-size="13.5" font-weight="650" fill="{CYAN}">Intern in engine/world_core/src/</text>',
        box(46, 120, 254, 108, "Heute (Phase 0 / Phase 1)", [
            "4 Chunks à 32 × 32 m (SW, SE, NW, NE)",
            "Ganzzahl-Millimeter-Höhenraster",
            "+ 1-Zellen-Halo für nahtfreie Normalen",
            "ShoreGraph (Ufer-Feuchte ohne Inseln)"
        ], fill=PANEL2, accent=GREEN),
        f'<text x="173" y="252" text-anchor="middle" font-size="11.5" font-weight="600" fill="{AMBER}">↕  Backend später austauschbar</text>',
        box(46, 266, 254, 108, "Zukunft (Phase 2 — geplant)", [
            "3D-Voxel- / SDF-Chunk-Backend",
            "Höhlen, Überhänge, Tunnel, Bögen",
            "erzeugt exakt dasselbe Dreiecksnetz",
            "ohne Umbau von Physik oder Grafik"
        ], fill=PANEL2, stroke=BORDER_STRONG, accent=PURPLE),

        # Mitte: Harte Vertragswand
        f'<rect x="348" y="78" width="204" height="316" rx="10" fill="#1c2730" stroke="{AMBER}" stroke-width="2"/>',
        f'<text x="450" y="105" text-anchor="middle" font-size="13" font-weight="650" fill="{AMBER}">Öffentliche Grenze</text>',
        f'<text x="450" y="123" text-anchor="middle" font-size="11" font-family="{MONO}" fill="{TEXT}">TerrainChunkMesh</text>',
        box(364, 140, 172, 114, "Explizite Geometrie", [
            "• positions (Vec3)",
            "• normals (Vec3)",
            "• triangles + material_id",
            "• shore (ShoreSample)",
            "• water (WaterVertex×3)"
        ], fill=PANEL, title_size=11.5, line_size=10.5),
        box(364, 268, 172, 108, "Strahl-Abfragen", [
            "• raycast(orig, dir, max)",
            "• surface_below(orig, max)",
            "Verboten außerhalb:",
            "height(x,z), heightfield"
        ], fill=PANEL, stroke=CORAL, title_size=11.5, line_size=10.5),

        # Pfeil links -> Mitte
        f'<line x1="318" y1="236" x2="346" y2="236" stroke="{CYAN}" stroke-width="2.2" marker-end="url(#arr-cyan)"/>',

        # Rechts: 4 Konsumenten
        box(586, 78, 286, 68, "sim_core (Jolt Physics)", ["Liest ausschließlich Dreiecksnetze", "(MeshShape) + per-Triangle Material-IDs"], accent=BLUE),
        box(586, 160, 286, 68, "render_vk (Vulkan & Triplanar)", ["Triplanares 4K-Shading ohne UV-Annahme;", "WindObstacles rasterisiert Dreiecke"], accent=CYAN),
        box(586, 242, 286, 68, "placement_core (Wege & Wiese)", ["surface_below() für Wegstreifen, Props,", "Wiesen-Wurzeln & WindShelterGrid"], accent=GREEN),
        box(586, 324, 286, 70, "Automatische Durchsetzung (CI)", ["contracts.terrain_boundary: Clang-AST,", "ninja -t deps + Regex-Scan + 4 Negativtests"], accent=AMBER),

        # Pfeile Mitte -> Rechts
        f'<line x1="552" y1="112" x2="584" y2="112" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        f'<line x1="552" y1="194" x2="584" y2="194" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        f'<line x1="552" y1="276" x2="584" y2="276" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        f'<line x1="552" y1="358" x2="584" y2="358" stroke="{AMBER}" stroke-width="1.6" stroke-dasharray="4 3" marker-end="url(#arr-amber)"/>',
    ]
    return svg_wrap(900, 414, "TerrainChunkMesh-Grenze für 3D-Terraforming", "\n".join(body))


def make_bridge_fracture_physics() -> str:
    body = [
        header(
            "6-Bohlen-Holzsteg: Lastverteilung, Durchbiegung & Bohlenbruch (WIND-5 / WIND-9)",
            "Jolt Physics (60 Hz) koppelt Kontakte an Euler-Bernoulli-Balken in nature_sim · Opferbohle wechselt Static → Dynamic"
        ),
        f'<rect x="28" y="76" width="844" height="222" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        # Wasser unter dem Steg
        f'<rect x="195" y="236" width="510" height="54" rx="4" fill="{WATER}" fill-opacity="0.45"/>',
        f'<path d="M 195 236 Q 260 231 325 236 T 455 236 T 585 236 T 705 236" fill="none" stroke="{WATER_LIGHT}" stroke-width="2"/>',
        f'<text x="450" y="274" text-anchor="middle" font-size="11.5" fill="{CYAN}">See mit Auftrieb (1.000 kg/m³) &amp; LakeWaveField-Wellen</text>',

        # Linkes & rechtes Ufer + Widerlager (Abutments)
        f'<polygon points="36,290 36,192 200,192 238,290" fill="#3a454d" stroke="{BORDER_STRONG}"/>',
        f'<polygon points="864,290 864,192 700,192 662,290" fill="#3a454d" stroke="{BORDER_STRONG}"/>',
        f'<rect x="150" y="176" width="76" height="18" rx="3" fill="#705943" stroke="{AMBER}"/>',
        f'<rect x="674" y="176" width="76" height="18" rx="3" fill="#705943" stroke="{AMBER}"/>',
        f'<text x="188" y="216" text-anchor="middle" font-size="10.8" fill="{MUTED}">Widerlager West</text>',
        f'<text x="712" y="216" text-anchor="middle" font-size="10.8" fill="{MUTED}">Widerlager Ost</text>',

        # Intakte Balken (Hintergrund-Spur)
        f'<rect x="230" y="176" width="440" height="14" rx="2" fill="#8b6b4a" fill-opacity="0.35" stroke="{MUTED}" stroke-dasharray="4 3"/>',
        # Gebogene / gebrochene Opferbohle (Bohle 0)
        f'<path d="M 230 183 Q 450 212 670 183" fill="none" stroke="{AMBER}" stroke-width="5" stroke-linecap="round"/>',
        # Bruchstelle in der Mitte
        f'<path d="M 444 188 L 451 200 L 445 208 L 456 218" fill="none" stroke="{CORAL}" stroke-width="2.6"/>',
        # Kugel / Last von oben
        f'<circle cx="450" cy="144" r="24" fill="#c76e43" stroke="{TEXT}" stroke-width="1.5"/>',
        f'<text x="450" y="148" text-anchor="middle" font-size="10.5" font-weight="620" fill="{TEXT}">Kugel / Fuß</text>',
        f'<line x1="450" y1="168" x2="450" y2="196" stroke="{CORAL}" stroke-width="2.2" marker-end="url(#arr-coral)"/>',
        f'<text x="530" y="152" font-size="11.5" font-weight="600" fill="{CORAL}">Stoßimpuls → Biegemoment</text>',
        f'<text x="530" y="168" font-size="10.8" fill="{MUTED}">σ_max ≥ strength_pa → BreakEvent</text>',
        f'<text x="242" y="166" font-size="10.8" fill="{AMBER}">6 Bohlen (0,44 × 0,08 m) · Bohle 0 = Opferbohle (E = 1,15 GPa)</text>',

        # 4 Schritte unten
        box(28, 314, 198, 86, "1. Jolt Kontakt", ["SupportContact liefert", "Kontaktpunkt & Impuls", "(60 Hz, 4 Substeps)"], accent=BLUE),
        f'<line x1="226" y1="357" x2="242" y2="357" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(244, 314, 198, 86, "2. BridgeAssembly", ["Ordnet Kontakt einer", "Bohle zu (±1 mm Z) und", "rechnet Euler-Bernoulli"], accent=AMBER),
        f'<line x1="442" y1="357" x2="458" y2="357" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(460, 314, 198, 86, "3. Bruch & Freigabe", ["release_box() schaltet", "Static → Dynamic um,", "Impuls drückt ins Wasser"], accent=CORAL),
        f'<line x1="658" y1="357" x2="674" y2="357" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(676, 314, 196, 86, "4. Auftrieb & Wellen", ["550 kg/m³ Holz schwimmt,", "1.100 kg/m³ sinkt;", "erzeugt Welle & Spritzer"], accent=CYAN),
    ]
    return svg_wrap(900, 418, "6-Bohlen-Holzsteg Physik und Bruchmechanik", "\n".join(body))


def make_command_undo_history() -> str:
    body = [
        header(
            "Befehlsprozessor: Transaktionen, Undo/Redo & Revisionen (world_core)",
            "Append-Only-Log (max. 1.024 Einträge) · Permanenter ID-Schutz · Deterministischer world_hash"
        ),
        f'<rect x="28" y="76" width="844" height="172" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="46" y="102" font-size="13" font-weight="620" fill="{TEXT}">Verlauf in world_core (Log vs. aktiver History-Cursor)</text>',
        # Log-Kette
        box(46, 118, 128, 62, "Rev 1 · stroke-1", ["terrain.stroke", "aktiv (Idx 0)"], fill=PANEL2, accent=GREEN, title_size=11, line_size=10),
        f'<line x1="174" y1="149" x2="196" y2="149" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(198, 118, 128, 62, "Rev 2 · lake-1", ["lake (Mulde)", "aktiv (Idx 1)"], fill=PANEL2, accent=GREEN, title_size=11, line_size=10),
        f'<line x1="326" y1="149" x2="348" y2="149" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(350, 118, 128, 62, "Rev 3 · path-1", ["path (Weg)", "verworfen bei Branch"], fill="#242024", stroke=CORAL, accent=CORAL, title_size=11, line_size=10),
        f'<line x1="478" y1="149" x2="500" y2="149" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(502, 118, 128, 62, "Rev 4 · undo-1", ["undo", "cursor: 3 → 2"], fill=PANEL2, accent=AMBER, title_size=11, line_size=10),
        f'<line x1="630" y1="149" x2="652" y2="149" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(654, 118, 198, 62, "Rev 5 · rock-1 (neu)", ["place (rock)", "aktiv (Idx 2) · Redo-Zweig weg"], fill=PANEL2, accent=CYAN, title_size=11, line_size=10),

        # Cursor-Pfeil & Hash-Hinweis
        f'<text x="46" y="212" font-size="11.5" fill="{GREEN}">Aktiver Weltzustand (effective): [stroke-1, lake-1, rock-1]</text>',
        f'<text x="46" y="232" font-size="11" fill="{MUTED}">ID „path-1“ bleibt im ID-Set dauerhaft gesperrt (DUPLICATE_ID). Undo nach Rev 5 liefert wieder exakt denselben world_hash wie nach Rev 2.</text>',

        # Unten 3 Garantien
        box(28, 266, 270, 102, "1. Atomare Transaktionen", [
            "Jede Änderung baut eine Kopie.",
            "Bei Schema- oder Layout-Fehler bleibt",
            "der letzte gültige Snapshot unangetastet.",
            "Speichern via temp + fsync + rename."
        ], accent=GREEN),
        box(315, 266, 270, 102, "2. Optimistische Sperre (CAS)", [
            "--if-revision N (und --if-generation)",
            "verhindern stille Überschreibungen",
            "zwischen Editor-Pinsel, Datei-Reload",
            "und worldctl --ipc (REVISION_CONFLICT)."
        ], accent=AMBER),
        box(602, 266, 270, 102, "3. Generational Handles", [
            "world::Handle = (slot, generation).",
            "Undo macht alte Handles ungültig;",
            "Redo vergibt eine neue Generation.",
            "Kein versehentlicher Stale-Zugriff."
        ], accent=CYAN),
    ]
    return svg_wrap(900, 386, "Befehlsprozessor, Undo/Redo und Revisionsmodell", "\n".join(body))


def make_unit07_kinematics() -> str:
    body = [
        header(
            "Standard-Roboter unit-07: Maße, Drehpunkte & 2-Gelenk-Bein-IK (WIND-8)",
            "Arbeitshöhe 1.000 mm · 23 Gelenke (14 in Spec + 9 gespiegelt) · 275 kg Jolt-Kapsel · 18-Punkt-Sohlenprüfung"
        ),
        # Links: Schematische Front-/Seiten-Darstellung mit Hoehenskala
        f'<rect x="28" y="76" width="420" height="346" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
        f'<text x="46" y="102" font-size="13" font-weight="620" fill="{TEXT}">Gelenk-Hierarchie &amp; Höhen (mm)</text>',
        # Hoehenskala links
        f'<line x1="88" y1="382" x2="88" y2="122" stroke="{BORDER_STRONG}" stroke-width="1.5"/>',
        # Bodenlinie
        f'<line x1="60" y1="382" x2="420" y2="382" stroke="{GREEN}" stroke-width="2"/>',
        f'<text x="415" y="398" text-anchor="end" font-size="10.5" fill="{GREEN}">Boden / Steg (Z = 0 mm)</text>',

        # Jolt-Kapsel (gestrichelt um Roboter)
        f'<rect x="190" y="160" width="110" height="222" rx="55" fill="{CYAN}" fill-opacity="0.08" stroke="{CYAN}" stroke-width="1.4" stroke-dasharray="5 4"/>',
        f'<text x="310" y="176" font-size="10.5" fill="{CYAN}">Jolt-Kapsel (r=188 mm)</text>',

        # Antenne (864 mm -> y=157 bis 1000 mm -> y=122)
        f'<line x1="258" y1="158" x2="266" y2="124" stroke="{AMBER}" stroke-width="2.4"/>',
        f'<circle cx="266" cy="124" r="4" fill="{AMBER}"/>',
        # Orange Schulter-Booms bis 1000 mm (Boom Pivot 907 mm -> y=146)
        f'<line x1="202" y1="146" x2="180" y2="238" stroke="{AMBER}" stroke-width="6" stroke-linecap="round"/>',
        f'<line x1="288" y1="146" x2="310" y2="238" stroke="{AMBER}" stroke-width="6" stroke-linecap="round"/>',
        # Kopf (Head Pivot 618 mm -> y=221)
        f'<rect x="218" y="160" width="54" height="58" rx="10" fill="#2c3a44" stroke="{TEXT}" stroke-width="1.5"/>',
        f'<rect x="226" y="176" width="38" height="14" rx="4" fill="{CYAN}"/>',
        # Brust / Torso (Chest 473 mm -> y=259, Pelvis 423 mm -> y=272)
        f'<rect x="206" y="220" width="78" height="46" rx="10" fill="#374854" stroke="{TEXT}" stroke-width="1.5"/>',
        f'<rect x="218" y="268" width="54" height="18" rx="6" fill="#2c3a44" stroke="{MUTED}" stroke-width="1.3"/>',
        # Unterarme (Elbow 551 -> y=238, Palm 431 -> y=270, Jaw 394 -> y=280)
        f'<line x1="180" y1="238" x2="176" y2="274" stroke="{MUTED}" stroke-width="4.5" stroke-linecap="round"/>',
        f'<line x1="310" y1="238" x2="314" y2="274" stroke="{MUTED}" stroke-width="4.5" stroke-linecap="round"/>',
        # Beine (Hip 423 -> y=272, Knee 251 -> y=317, Ankle 67 -> y=365)
        f'<line x1="226" y1="274" x2="218" y2="317" stroke="{TEXT}" stroke-width="6" stroke-linecap="round"/>',
        f'<line x1="218" y1="317" x2="222" y2="365" stroke="{TEXT}" stroke-width="5.5" stroke-linecap="round"/>',
        f'<rect x="206" y="366" width="32" height="16" rx="4" fill="#2c3a44" stroke="{GREEN}" stroke-width="1.4"/>',
        f'<line x1="264" y1="274" x2="272" y2="317" stroke="{TEXT}" stroke-width="6" stroke-linecap="round"/>',
        f'<line x1="272" y1="317" x2="268" y2="365" stroke="{TEXT}" stroke-width="5.5" stroke-linecap="round"/>',
        f'<rect x="252" y="366" width="32" height="16" rx="4" fill="#2c3a44" stroke="{GREEN}" stroke-width="1.4"/>',

        # Exakte Pivot-Punkte & Beschriftungen links (docs/agents/default-robot-spec.json)
        f'<circle cx="202" cy="146" r="3.5" fill="{AMBER}"/><text x="82" y="150" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">907 mm</text><text x="95" y="150" font-size="10.2" fill="{AMBER}">Boom.L/.R</text>',
        f'<circle cx="258" cy="160" r="3.5" fill="{AMBER}"/><text x="82" y="168" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">864 mm</text><text x="95" y="168" font-size="10.2" fill="{TEXT}">Antenna</text>',
        f'<circle cx="245" cy="221" r="3.5" fill="{AMBER}"/><text x="82" y="218" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">618 mm</text><text x="95" y="218" font-size="10.2" fill="{TEXT}">Head (Mount 584)</text>',
        f'<circle cx="180" cy="238" r="3.5" fill="{AMBER}"/><text x="82" y="241" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">551 mm</text><text x="95" y="241" font-size="10.2" fill="{TEXT}">Elbow.L/.R</text>',
        f'<circle cx="245" cy="259" r="3.5" fill="{AMBER}"/><text x="82" y="262" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">473 mm</text><text x="95" y="262" font-size="10.2" fill="{TEXT}">Chest</text>',
        f'<circle cx="245" cy="274" r="3.5" fill="{AMBER}"/><text x="82" y="282" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">423 mm</text><text x="95" y="282" font-size="10.2" fill="{TEXT}">Pelvis / Hip (Palm 431)</text>',
        f'<circle cx="218" cy="317" r="3.5" fill="{AMBER}"/><text x="82" y="321" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">251 mm</text><text x="95" y="321" font-size="10.2" fill="{TEXT}">Knee.L/.R</text>',
        f'<circle cx="222" cy="365" r="3.5" fill="{GREEN}"/><text x="82" y="369" text-anchor="end" font-size="10" font-family="{MONO}" fill="{MUTED}">67 mm</text><text x="95" y="369" font-size="10.2" fill="{GREEN}">Ankle.L/.R</text>',
        f'<text x="82" y="130" text-anchor="end" font-size="10" font-family="{MONO}" fill="{AMBER}">1000 mm</text>',

        # Rechts: 4 Technik-Karten
        box(468, 76, 404, 76, "1. Starre Baugruppen (210 Teile · 44.482 Tri)", [
            "Keine Skinning-Gewichte: jedes Teil hängt an genau einem",
            "Gelenk. Pivot-Genauigkeit beim GLB-Import < 0,001 mm."
        ], accent=CYAN),
        box(468, 164, 404, 78, "2. Analytische 2-Gelenk-IK & 18-Punkt-Sohle", [
            "Kosinussatz löst Hüfte→Knie→Knöchel exakt ohne Dehnung.",
            "18 Randpunkte pro Sohle tasten Gelände + Steg-Durchbiegung ab."
        ], accent=GREEN),
        box(468, 254, 404, 78, "3. Gang, Federn & Lastkopplung", [
            "Gehen 1,04 m/s · Sprint 2,25 m/s · 4 gedämpfte Federn",
            "(Becken, Brust, Antenne, Blick). Fußimpulse drücken Gras & Steg."
        ], accent=AMBER),
        box(468, 344, 404, 78, "4. Vier Ausrüstungs-Modi (Assets)", [
            "Basis-GLB spielbar in Vulkan/Jolt. Combat, Flight und",
            "Terraforming liegen als validierte GLBs + Vorschauen vor."
        ], accent=PURPLE),
    ]
    return svg_wrap(900, 440, "Standard-Roboter unit-07 Kinematik und Gelenk-Pivots", "\n".join(body))


def make_sph_water_pipeline() -> str:
    body = [
        header(
            "250K GPU SPH-SWE Wasser-, Stromschnellen- & Wasserfall-Pipeline (WIND-18 / 24)",
            "15 Compute-Kernel (sph.slang & rapids.slang) · 64K / 128K / 250K Partikel · Massenerhaltung ohne Drift"
        ),
        # Zeile 1: Partikel-Physik (Substep-Schleife 2x/3x pro Tick)
        f'<rect x="28" y="74" width="844" height="128" rx="10" fill="{PANEL}" stroke="{BLUE}" stroke-width="1.5"/>',
        f'<text x="46" y="98" font-size="12.5" font-weight="620" fill="{BLUE}">A. Partikel-Substeps pro 60-Hz-Tick (3× bei 250K → dt = 1/180 s · 2× bei 64K/128K)</text>',
        box(46, 110, 145, 76, "1. Spatial Hash", ["sphHash → Scan", "Blocks → Offsets", "→ sphSort (65K Bins)"], fill=PANEL2, accent=CYAN, title_size=11, line_size=9.8),
        f'<line x1="191" y1="148" x2="210" y2="148" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(212, 110, 145, 76, "2. Poly6-Dichte", ["sphDensity (3×3)", "Höhe h + peakCFL", "250.000 Partikel"], fill=PANEL2, accent=BLUE, title_size=11, line_size=9.8),
        f'<line x1="357" y1="148" x2="376" y2="148" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(378, 110, 160, 76, "3. Kräfte & Impulse", ["sphForce: -g∇(h+H)", "Viskosität, Pumpe,", "128 Jolt-Kontakte"], fill=PANEL2, accent=BLUE, title_size=11, line_size=9.8),
        f'<line x1="538" y1="148" x2="557" y2="148" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(559, 110, 148, 76, "4. SDF & Freifall", ["sphContact: Fels-SDF", "(<5 mm), Klippen-", "absprung & Landung"], fill=PANEL2, accent=AMBER, title_size=11, line_size=9.8),
        f'<line x1="707" y1="148" x2="726" y2="148" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(728, 110, 128, 76, "5. Rückführung", ["Gelandete Säulen", "kehren in den", "Partikelstrom zurück"], fill=PANEL2, accent=GREEN, title_size=11, line_size=9.8),

        # Zeile 2: Oberflaeche, Schaum & Wasserfall-Vorhaenge
        f'<rect x="28" y="220" width="844" height="148" rx="10" fill="{PANEL}" stroke="{CYAN}" stroke-width="1.5"/>',
        f'<text x="46" y="244" font-size="12.5" font-weight="620" fill="{CYAN}">B. Oberflächen-Rekonstruktion, Schaum-Advektion &amp; Ballistische Vorhänge (einmal pro Frame)</text>',
        box(46, 258, 186, 94, "6. Feld & Nässe", ["sphGather → sphBlur", "(25-Tap) → sphSurface", "1 Basis + 8 Nässe-Ebenen", "(32 cm Band & Trocknen)"], fill=PANEL2, accent=CYAN, title_size=11, line_size=10),
        f'<line x1="232" y1="305" x2="254" y2="305" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(256, 258, 194, 94, "7. Schaum & Sediment", ["sphTransport → sphDetail", "Semi-Lagrange-Advektion", "3 phasenversetzte UV-Charts", "(kein Kachel-Rutschen)"], fill=PANEL2, accent=GREEN, title_size=11, line_size=10),
        f'<line x1="450" y1="305" x2="472" y2="305" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(474, 258, 186, 94, "8. Wasserfall & Gischt", ["sphJets + sphSheet", "32-Segment-Vorhänge", "(id=9) + Aerosol-Gischt", "(id=10) + Wind-Drift"], fill=PANEL2, accent=AMBER, title_size=11, line_size=10),
        f'<line x1="660" y1="305" x2="682" y2="305" stroke="{MUTED}" stroke-width="1.5" marker-end="url(#arr)"/>',
        box(684, 258, 172, 94, "9. Grafik-Pässe", ["waterMain (Brechung,", "Kaustik, Schaum) +", "mistMain (Single-Sample", "Vorwärts-Streulicht)"], fill=PANEL2, accent=PURPLE, title_size=11, line_size=10),

        # Verbindungspfeil A -> B
        f'<line x1="450" y1="202" x2="450" y2="218" stroke="{CYAN}" stroke-width="2" marker-end="url(#arr-cyan)"/>',
    ]
    return svg_wrap(900, 388, "250K GPU SPH-SWE Wasser- und Wasserfall-Pipeline", "\n".join(body))


def make_acceptance_workflow() -> str:
    body = [
        header(
            "Abnahme- & Cross-Review-Ablauf eines Tickets",
            "Keine grünen Unit-Tests als Bildbeweis · Ein versiegeltes Paket + SHA-256-Pin für beide blinden Prüfer"
        ),
        box(28, 82, 152, 92, "1. CPU & Verträge", ["verify_cpu.py:", "4 Presets (ASan/TSan),", "Header-, Terrain- &", "Privacy-Prüfung"], accent=GREEN, title_size=11.5, line_size=10),
        f'<line x1="180" y1="128" x2="202" y2="128" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        box(204, 82, 152, 92, "2. GPU-Gesundheit", ["wind_doctor.py:", "Vulkan 1.3, Sync-Layer,", "GPU-Lock, VRAM-Guard", "ohne offenes Fenster"], accent=CYAN, title_size=11.5, line_size=10),
        f'<line x1="356" y1="128" x2="378" y2="128" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        box(380, 82, 156, 92, "3. 30-s-Vorprüfung", ["preflight_visual.py &", "wind_eyes.py: Sichtbar-,", "Bewegung-, Flimmer- &", "Clip-Test vor Benchmark"], accent=AMBER, title_size=11.5, line_size=10),
        f'<line x1="536" y1="128" x2="558" y2="128" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        box(560, 82, 152, 92, "4. 15 Benchmarks", ["5 Szenen × 3 Starts", "(je 1.800 Frames, 1080p)", "0 Sync-Fehler, 0 Heap,", "0 Desktop-Fenster"], accent=BLUE, title_size=11.5, line_size=10),
        f'<line x1="712" y1="128" x2="734" y2="128" stroke="{MUTED}" stroke-width="1.6" marker-end="url(#arr)"/>',
        box(736, 82, 136, 92, "5. Einfrieren", ["acceptance_bundle.py", "schreibgeschütztes", "bundle.json +", "SHA-256-Pin"], accent=PURPLE, title_size=11.5, line_size=10),

        # Verzweigung auf die 2 blinden Pruefer
        f'<path d="M 804 174 L 804 206 L 235 206 L 235 224" fill="none" stroke="{PURPLE}" stroke-width="1.7" marker-end="url(#arr)"/>',
        f'<path d="M 804 206 L 655 206 L 655 224" fill="none" stroke="{PURPLE}" stroke-width="1.7" marker-end="url(#arr)"/>',
        f'<text x="510" y="199" text-anchor="middle" font-size="10.8" fill="{PURPLE}">Identisches bundle.json + separater externer SHA-256-Pin (Max. 2 Runden)</text>',

        box(48, 226, 380, 92, "6a. Blinde Technik- & Vulkan-Prüfung (0 % GPU)", [
            "Prüft Code-Diff, Architekturgesetze, Sync-Validierung,",
            "Speicherbudgets, alle 15 Benchmark-Protokolle und",
            "SHA-256-Integrität (acceptance_bundle.py --verify)."
        ], accent=CYAN),
        box(470, 226, 380, 92, "6b. Blinde Sicht- & Look-Prüfung (Cross-Model)", [
            "Inspiziert Vorher/Nachher-Bilder, 400-%-Lupen, Röntgen-",
            "und Flimmerkarten sowie Filmframes ohne Blick in die",
            "Implementierung — deckt echte Bildfehler gnadenlos auf."
        ], accent=AMBER),

        f'<rect x="48" y="336" width="802" height="42" rx="8" fill="{PANEL2}" stroke="{GREEN}"/>',
        f'<text x="449" y="362" text-anchor="middle" font-size="12" font-weight="600" fill="{GREEN}">Beide Prüfer = 0 Blocker  →  Feature-Branch pushen &amp; PR mit hochgeladenen Belegmedien öffnen</text>',
    ]
    return svg_wrap(900, 398, "Abnahme- und Cross-Review-Ablauf", "\n".join(body))


def make_save_replay_camera() -> str:
    body = [
        header(
            "SavePackage (v1 → v2), ReplayTape & CameraRigSync (replay_core)",
            "Prüfsummengesichertes JSON (FNV-1a64 + SHA-256 · max. 8 MiB) · 0 Heap-Allokationen beim Abspielen"
        ),
        box(28, 78, 258, 140, "1. SavePackage (v1 → v2)", [
            "• Migration v1 → v2 erhält Undo/Redo",
            "• IEEE-754-32-Bit-Wörter (auch -0.0)",
            "• max. 128 Körper · 100.000 Spuren",
            "• max. 128 Bohlenbrüche (eindeutig)",
            "• Prüft FNV-1a64 + SHA-256 über",
            "  kanonisches JSON (mit \\n)"
        ], accent=GREEN),
        f'<line x1="286" y1="148" x2="318" y2="148" stroke="{MUTED}" stroke-width="1.8" marker-end="url(#arr)"/>',
        box(320, 78, 260, 140, "2. ReplayTape & Playback", [
            "• Verankert Startwelt über world_hash",
            "  + start_scene_sha256 (inkl. Redo-Ast)",
            "• Bis 65.536 TickEvents (monoton)",
            "• prepare() validiert vorab auf Kopie",
            "• Playback::next(): 0 Allokationen,",
            "  hält input_bits & liefert Snapshots"
        ], accent=CYAN),
        f'<line x1="580" y1="148" x2="612" y2="148" stroke="{MUTED}" stroke-width="1.8" marker-end="url(#arr)"/>',
        box(614, 78, 258, 140, "3. CameraRigSync (60 Hz)", [
            "• Exakte Integer-Nanosekunden:",
            "  tick × 10⁹ / 60 (0 Zeitdrift)",
            "• 3 synchronisierte Posen (Z-up):",
            "  player (55°), observer (48°),",
            "  overview (106°, volle ±32 m Welt)",
            "• Export: capture_views & manifest"
        ], accent=BLUE),

        # Untere Leiste: F9-Sofort-Repro im Editor
        f'<rect x="28" y="240" width="844" height="106" rx="10" fill="{PANEL}" stroke="{AMBER}" stroke-width="1.4"/>',
        f'<text x="46" y="266" font-size="13" font-weight="620" fill="{AMBER}">Host-Schicht im Editor: Sofort-Repro per F9 (tools/capture/repro.cpp)</text>',
        box(46, 278, 250, 54, "Taste F9 im Play-Modus", [
            "Sichert Welt, Kamera & Material-",
            "Flags um den aktuellen motion_tick"
        ], fill=PANEL2, accent=AMBER, title_size=11, line_size=10),
        f'<line x1="296" y1="305" x2="324" y2="305" stroke="{AMBER}" stroke-width="1.6" marker-end="url(#arr-amber)"/>',
        box(326, 278, 260, 54, "CPU-Nachsimulation (±30 Ticks)", [
            "Roboter: bit-identisch (sonst REPRO_FAILED)",
            "Kugel: diagnose_contacts() + Stichproben"
        ], fill=PANEL2, accent=CYAN, title_size=11, line_size=10),
        f'<line x1="586" y1="305" x2="614" y2="305" stroke="{AMBER}" stroke-width="1.6" marker-end="url(#arr-amber)"/>',
        box(616, 278, 238, 54, "Atomare Datei runs/repro-*.json", [
            "In < 5 s rein auf CPU nachspielbar",
            "(ohne GPU, ideal für Fehleranalysen)"
        ], fill=PANEL2, accent=GREEN, title_size=11, line_size=10),
    ]
    return svg_wrap(900, 366, "SavePackage, ReplayTape, CameraRigSync und F9-Repro", "\n".join(body))


def make_platform_ipc_isolation() -> str:
    body = [
        header(
            "Linux-Plattformschicht: GPU-Lock, Unix-IPC, Watcher & Headless-Isolation",
            "platform_pc ohne Grafik-SDK · 1 GPU-Prozess pro Maschine · 0 Desktop-Fenster bei Agenten-Tests"
        ),
        # 4 Karten in 2x2
        box(28, 76, 412, 134, "1. Exklusiver GPU-Lock (platform::GpuLock)", [
            "• Datei: /tmp/wind-engine-gpu.lock (O_NOFOLLOW, st_nlink == 1)",
            "• flock(LOCK_EX | LOCK_NB): 2. Prozess bricht sofort ab",
            "  → Exit-Code 5 (GPU_BUSY) · Datei wird nie gelöscht (Inode fix)",
            "• Editor GPU-Pause: erst renderer.shutdown(), dann Lock frei",
            "• Während Pause läuft die UI rein auf CPU (software.cpp)"
        ], accent=CORAL),
        box(460, 76, 412, 134, "2. Lokales IPC (platform::Channel & SocketPath)", [
            "• AF_UNIX + SOCK_SEQPACKET (max. 64 KiB Paket, chmod 0600)",
            "• SO_PEERCRED & lstat: nur derselbe Linux-Benutzer darf senden",
            "• Lange Pfade (≥ 108 B): /proc/self/fd/<fd>/<name> (ohne chdir)",
            "• Bis zu 4 Pakete/Frame · 2 s Peer-Timeout · CAS (--if-revision)",
            "• worldctl --ipc <sock> status | apply"
        ], accent=CYAN),
        box(28, 226, 412, 134, "3. Hot-Reload-Watcher (platform::Watcher)", [
            "• Linux inotify auf Elternordner (IN_ONLYDIR)",
            "  → überlebt atomares Umbenennen (temp + fsync + rename)",
            "• Gedeckelt auf 4 × 16 KiB/Frame (schützt UI vor Event-Flut)",
            "• Hintergrund-Job<Result> kompiliert Shader/Assets off-thread",
            "• Aktiv bei eigenen Szenen (--watch); blockiert bei GPU-Pause"
        ], accent=AMBER),
        box(460, 226, 412, 134, "4. Fensterlose Isolation (scripts/headless_window.py)", [
            "• Offscreen (--headless): kein SDL, kein Display, direkter Readback",
            "• Swapchain-Tests: bubblewrap (--unshare-net, eigene /tmp/.X11-unix)",
            "  + gamescope --backend headless (Lavapipe Compositor, echte GPU)",
            "• Host-Desktop-Wächter (X11 + KWin nach PID):",
            "  bricht sofort ab, sobald auch nur 1 Fenster am Desktop erscheint"
        ], accent=GREEN),
    ]
    return svg_wrap(900, 380, "Linux-Plattformschicht, IPC, Watcher und Headless-Isolation", "\n".join(body))


def make_gpu_pass_budgets() -> str:
    # Horizontales Balkendiagramm der 1080p Phase-0 GPU-Pass-Budgets gegen die 8,0-ms-Gesamtgrenze
    bars = [
        ("Gesamt-GPU-Budget (P95, 1080p nativ)", 8.0, 8.0, CORAL, "≤ 8,00 ms (Ziel ≥ 100 FPS)"),
        ("Wasser · 250K SPH Stromschnellen", 3.5, 8.0, BLUE, "≤ 3,50 ms (64K: 1,2 · 128K: 2,0)"),
        ("Opake Szene (Terrain, Felsen, Roboter)", 1.8, 8.0, GREEN, "≤ 1,80 ms (Regressions-Limit)"),
        ("Compute-Gras (grassCull + grassDraw)", 1.8, 8.0, GREEN, "≤ 1,80 ms (>100k Halme)"),
        ("Schatten-Atlas (+ Kontaktschatten)", 1.2, 8.0, AMBER, "≤ 1,10 ms Atlas / ≤ 1,20 ms ges."),
        ("Diffuse Global Illumination (GI)", 1.2, 8.0, PURPLE, "≤ 1,20 ms (128×128×64 Voxel)"),
        ("Post-Processing (P95 / P50 Doppel-Gate)", 1.1, 8.0, CORAL, "P50 ≤ 0,70 ms UND P95 ≤ 1,10 ms"),
        ("Wasser · Statischer See (WIND-9/19)", 1.0, 8.0, CYAN, "≤ 1,00 ms (Spiegel + Brechung)"),
        ("Volumetrischer Nebel (160×90×48 Froxel)", 0.8, 8.0, PURPLE, "≤ 0,80 ms (Bilanz ≤ 10⁻⁸ ms)"),
        ("Upload + Compute-Culling", 0.6, 8.0, CYAN, "≤ 0,60 ms (cull + grass_cull)"),
    ]
    body = [
        header(
            "Phase-0 GPU-Pass-Budgets bei 1080p (NVIDIA RTX 4070 Ti)",
            "Alle 15 Showcase-Review-Läufe: 300 Warmup + 1.800 Frames · Frame P99 ≤ 16,67 ms · 0 Heap-Allokationen"
        ),
        f'<rect x="28" y="76" width="844" height="334" rx="10" fill="{PANEL}" stroke="{BORDER}"/>',
    ]
    x_bar = 328
    max_w = 340
    # 8.0 ms Referenzlinie + Skala
    for ms in (0, 2, 4, 6, 8):
        gx = x_bar + (ms / 8.0) * max_w
        body.append(f'<line x1="{gx}" y1="92" x2="{gx}" y2="390" stroke="{BORDER}" stroke-width="1" stroke-dasharray="3 3"/>')
        body.append(f'<text x="{gx}" y="404" text-anchor="middle" font-size="10" font-family="{MONO}" fill="{MUTED}">{ms} ms</text>')

    y = 100
    for label, val, cap, color, note in bars:
        bw = (val / cap) * max_w
        body.append(f'<text x="316" y="{y + 14}" text-anchor="end" font-size="11.2" fill="{TEXT}">{escape(label)}</text>')
        body.append(f'<rect x="{x_bar}" y="{y + 2}" width="{bw:.1f}" height="16" rx="4" fill="{color}" fill-opacity="0.82"/>')
        if "Post-Processing" in label:
            # Markiere P50 = 0.70 ms innerhalb des 1.10-ms-Balkens
            p50_x = x_bar + (0.7 / cap) * max_w
            body.append(f'<line x1="{p50_x:.1f}" y1="{y}" x2="{p50_x:.1f}" y2="{y + 20}" stroke="{TEXT}" stroke-width="1.8"/>')
        body.append(f'<text x="{x_bar + max_w + 14}" y="{y + 14}" font-size="10.5" fill="{MUTED}">{escape(note)}</text>')
        y += 29

    return svg_wrap(900, 428, "Phase-0 GPU-Pass-Budgets bei 1080p", "\n".join(body))


DIAGRAMS = {
    "coordinate-system.svg": make_coordinate_system,
    "render-pipeline.svg": make_render_pipeline,
    "wind-field-lee-shadow.svg": make_wind_field_lee_shadow,
    "streaming-ring.svg": make_streaming_ring,
    "snell-window.svg": make_snell_window,
    "shadow-cascades.svg": make_shadow_cascades,
    "meshlet-hiz-culling.svg": make_meshlet_hiz_culling,
    "heightmap-ground-blending.svg": make_heightmap_ground_blending,
    "terrain-chunk-boundary.svg": make_terrain_chunk_boundary,
    "bridge-fracture-physics.svg": make_bridge_fracture_physics,
    "command-undo-history.svg": make_command_undo_history,
    "unit07-kinematics.svg": make_unit07_kinematics,
    "sph-water-pipeline.svg": make_sph_water_pipeline,
    "acceptance-workflow.svg": make_acceptance_workflow,
    "save-replay-camera.svg": make_save_replay_camera,
    "platform-ipc-isolation.svg": make_platform_ipc_isolation,
    "gpu-pass-budgets.svg": make_gpu_pass_budgets,
}


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    for name, fn in DIAGRAMS.items():
        path = OUT / name
        path.write_text(fn(), encoding="utf-8")
        print(f"wrote {path.relative_to(OUT.parent.parent.parent)} ({path.stat().st_size} B)")


if __name__ == "__main__":
    main()
