"""Small, deterministic SVG charts for the fixed nature_sim probe grids."""

from collections import defaultdict

INK, DIM, PAPER = "#142a40", "#475d70", "#f7f9fa"
TEAL, ALERT = "#007d75", "#ba3b23"
RAMP = ("#132645", "#21467b", "#147a9c", "#169f94", "#7dcb82", "#f6df67", "#ffac49")


def label(x, y, value, size=15, color=INK, anchor="start", weight=400):
    return (f'<text x="{x}" y="{y}" text-anchor="{anchor}" font-size="{size}" '
            f'font-weight="{weight}" fill="{color}">{value}</text>')


def rect(x, y, w, h, color):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="{color}"/>'


def chart(title, subtitle, w, h, marks):
    return "\n".join([f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" '
                      f'viewBox="0 0 {w} {h}" font-family="DejaVu Sans, sans-serif">',
                      f"<title>{title}</title><desc>{subtitle}</desc>", rect(0, 0, w, h, PAPER),
                      rect(0, 0, 8, h, TEAL), label(42, 46, title, 28, weight=700),
                      label(43, 76, subtitle, 16, DIM), *marks, "</svg>", ""])


def color(fraction):
    position = min(max(fraction, 0), 1) * (len(RAMP) - 1)
    i = min(int(position), len(RAMP) - 2)
    a, b = [bytes.fromhex(c[1:]) for c in RAMP[i:i + 2]]
    return "#" + bytes(round(x + (y - x) * (position - i)) for x, y in zip(a, b)).hex()


def heatmap(x, y, nx, ny, dx, dy, values):
    paths = defaultdict(list)
    for i, value in enumerate(values):
        px, py = x + (i % nx) * dx, y + (ny - 1 - i // nx) * dy
        paths[round(value * 255)].append(f"M{px} {py}h{dx}v{dy}h-{dx}z")
    return [f'<path fill="{color(k / 255)}" d="{"".join(parts)}"/>' for k, parts in paths.items()]


def field(rows):
    marks = []
    for i, (name, factor, limit) in enumerate([("Wind speed   /   m/s", 1, 5),
                                                ("Tip bend   /   cm", 100, 30),
                                                ("Track depth   /   cm", 100, 15)]):
        x = 70 + 440 * i
        values = [r[i + 2] * factor for r in rows]
        marks += [label(x, 125, name, 19, weight=700),
                  label(x + 384, 125, f"peak {max(values):.2f}", 15, TEAL, "end", 700)]
        marks += heatmap(x, 148, 96, 48, 4, 4, (v / limit for v in values))
        for n in range(3):
            marks.append(label(x - 9, 345 - n * 96, f"{2.4 * n:g}", 13, DIM, "end"))
            marks.append(label(x + n * 192, 363, f"{4.8 * n:g}", 13, DIM, "middle"))
            marks.append(label(x + n * 192, 427, f"{limit * n / 2:g}", 14, INK, "middle"))
        marks += [rect(x + k * 4, 393, 4, 12, color(k / 95)) for k in range(96)]
    return chart("Wind and meadow at 2.0 s",
                 "Ground plane in metres   /   +X right, +Y up    ·    96 × 48 cells    ·    "
                 "Ten contacts on tick 1, then 119 ticks of recovery", 1370, 454, marks)


def front(rows):
    # CSV is time-major, the plot has time on the horizontal axis.
    series = [rows[i::81] for i in range(81)]
    marks = heatmap(78, 123, 61, 81, 12, 4, (r[2] / 90 for line in series for r in line))
    for i in range(7):
        marks.append(label(84 + i * 120, 472, i, 15, DIM, "middle"))
    for i in range(6):
        marks.append(label(64, 450 - i * 64, i * 2, 15, DIM, "end"))
    crossings, points = [], []
    for i, line in enumerate(series):
        j = next(j for j, r in enumerate(line) if r[2] >= 45)
        a, b = line[j - 1][2], line[j][2]
        crossings.append((j - 1 + (45 - a) / (b - a)) / 10)
        points.append(f"{84 + 120 * crossings[-1]:.2f},{445 - i * 4}")
    speed = 10 / (crossings[-1] - crossings[0])
    marks += [f'<polyline points="{" ".join(points)}" fill="none" stroke="white" stroke-width="3"/>',
              label(78, 110, "Distance (m)", 15, DIM), label(444, 501, "Time (s)", 16, INK, "middle"),
              label(851, 143, "Wind turn", 18, weight=700)]
    marks += [rect(853, 165 + i * 2, 18, 2, color(1 - i / 89)) for i in range(90)]
    for i in range(3):
        marks.append(label(882, 171 + i * 90, f"{90 - 45 * i}°", 15))
    marks += [label(851, 395, "White line", 15, weight=700), label(851, 418, "45° crossing", 15, DIM),
              label(851, 457, f"{speed:.2f} m/s", 21, TEAL, weight=700),
              label(851, 479, "Front speed", 15, DIM)]
    return chart("Travelling wind front", "Direction sampled every 0.1 s at 0.30 m above ground",
                 1024, 525, marks)


def bridge(rows):
    marks = [label(42, 124, "Plank", 16, weight=700), label(145, 124, "Load on 2 m span", 16, weight=700),
             label(475, 124, "Midspan sag (mm)", 16, weight=700),
             label(801, 124, "Peak stress (MPa)", 16, weight=700)]
    for i, (plank, pos, load, sag, stress, limit, broken) in enumerate(rows):
        y = 172 + i * 58
        shade = ALERT if broken else TEAL
        marks += [label(44, y + 6, f"{plank:02.0f}", 19, weight=700),
                  rect(145, y - 3, 140, 6, "#bbc8d3"),
                  f'<circle cx="{145 + 70 * pos}" cy="{y}" r="7" fill="{INK}"/>',
                  label(305, y + 5, f"{pos:.2f} m  ·  {load:g} N", 14),
                  rect(475, y - 8, 200, 16, "#dce6ed"), rect(475, y - 8, sag * 5, 16, "#356da1"),
                  label(690, y + 5, f"{sag:.2f}", 15),
                  rect(801, y - 8, 240, 16, "#dce6ed"), rect(801, y - 8, stress * 10, 16, shade),
                  label(1057, y + 5, f"{stress:.2f}", 15, shade, weight=700)]
        if broken:
            marks.append(label(1124, y + 5, "BREAK", 14, ALERT, weight=700))
    x = 801 + 10 * rows[0][5]
    marks += [f'<path d="M{x} 145v337" stroke="{ALERT}" stroke-width="2" stroke-dasharray="5 4"/>',
              label(x, 508, f"{rows[0][5]:g} MPa limit", 15, ALERT, "middle", 700)]
    return chart("Six independent planks", "Point loads on simply supported beams    ·    "
                 "Broken plank values are measured at failure", 1210, 536, marks)
