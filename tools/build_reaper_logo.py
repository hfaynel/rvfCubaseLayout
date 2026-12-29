#!/usr/bin/env python3
"""Génère src/ui/ReaperLogoData.h à partir de tools/reaper-logo.svg : chaque forme pleine du logo devient un
polygone (courbes et arcs aplatis), coordonnées ramenées à 0..1 sur la boîte englobante du logo.
Le Hub le dessine en vectoriel avec ImGui (AddConcavePolyFilled), net à toutes les tailles.

    python tools/build_reaper_logo.py
"""
import math, pathlib, re

ROOT = pathlib.Path(__file__).resolve().parent.parent
SVG = ROOT / "tools" / "reaper-logo.svg"
OUT = ROOT / "src" / "ui" / "ReaperLogoData.h"
CURVE_STEPS = 12      # segments par courbe de Bézier
MIN_AREA = 50.0       # sous-chemins minuscules ignorés (unités du viewBox)

TOKEN = re.compile(r"[MmLlHhVvCcSsQqTtAaZz]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?")


def arc_points(x1, y1, rx, ry, phi, fa, fs, x2, y2):
    """Arc SVG (paramétrage par extrémités) -> points, sans le premier."""
    if rx == 0 or ry == 0:
        return [(x2, y2)]
    phi = math.radians(phi)
    c, s = math.cos(phi), math.sin(phi)
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    x1p, y1p = c * dx + s * dy, -s * dx + c * dy
    rx, ry = abs(rx), abs(ry)
    lam = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry)
    if lam > 1:
        rx, ry = rx * math.sqrt(lam), ry * math.sqrt(lam)
    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    co = math.sqrt(max(0.0, num / den)) if den else 0.0
    if fa == fs:
        co = -co
    cxp, cyp = co * rx * y1p / ry, -co * ry * x1p / rx
    cx = c * cxp - s * cyp + (x1 + x2) / 2
    cy = s * cxp + c * cyp + (y1 + y2) / 2

    def ang(ux, uy, vx, vy):
        a = math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
        return a

    t1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dt = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if not fs and dt > 0:
        dt -= 2 * math.pi
    elif fs and dt < 0:
        dt += 2 * math.pi
    n = max(2, int(abs(dt) / (math.pi / 32)) + 1)
    pts = []
    for i in range(1, n + 1):
        t = t1 + dt * i / n
        x, y = rx * math.cos(t), ry * math.sin(t)
        pts.append((c * x - s * y + cx, s * x + c * y + cy))
    return pts


def parse_path(d):
    toks = TOKEN.findall(d)
    i, cmd = 0, None
    x = y = sx = sy = 0.0
    lcx = lcy = None   # dernier point de contrôle (S / T)
    contours, cur = [], []

    def num():
        nonlocal i
        v = float(toks[i]); i += 1
        return v

    while i < len(toks):
        if re.fullmatch(r"[A-Za-z]", toks[i]):
            cmd = toks[i]; i += 1
        rel = cmd.islower()
        C = cmd.upper()
        if C == "Z":
            if cur: contours.append(cur)
            cur = []
            x, y = sx, sy
            lcx = None
            continue
        if C == "M":
            nx, ny = num(), num()
            if rel: nx += x; ny += y
            if cur: contours.append(cur)
            cur = [(nx, ny)]
            x, y, sx, sy = nx, ny, nx, ny
            cmd = "l" if rel else "L"
            lcx = None
        elif C == "L":
            nx, ny = num(), num()
            if rel: nx += x; ny += y
            cur.append((nx, ny)); x, y = nx, ny; lcx = None
        elif C == "H":
            nx = num() + (x if rel else 0)
            cur.append((nx, y)); x = nx; lcx = None
        elif C == "V":
            ny = num() + (y if rel else 0)
            cur.append((x, ny)); y = ny; lcx = None
        elif C in "CS":
            if C == "C":
                x1, y1 = num(), num()
                if rel: x1 += x; y1 += y
            else:
                x1, y1 = (2 * x - lcx, 2 * y - lcy) if lcx is not None else (x, y)
            x2, y2, nx, ny = num(), num(), num(), num()
            if rel: x2 += x; y2 += y; nx += x; ny += y
            for k in range(1, CURVE_STEPS + 1):
                t = k / CURVE_STEPS; u = 1 - t
                cur.append((u**3 * x + 3*u*u*t * x1 + 3*u*t*t * x2 + t**3 * nx,
                            u**3 * y + 3*u*u*t * y1 + 3*u*t*t * y2 + t**3 * ny))
            lcx, lcy = x2, y2; x, y = nx, ny
        elif C in "QT":
            if C == "Q":
                x1, y1 = num(), num()
                if rel: x1 += x; y1 += y
            else:
                x1, y1 = (2 * x - lcx, 2 * y - lcy) if lcx is not None else (x, y)
            nx, ny = num(), num()
            if rel: nx += x; ny += y
            for k in range(1, CURVE_STEPS + 1):
                t = k / CURVE_STEPS; u = 1 - t
                cur.append((u*u * x + 2*u*t * x1 + t*t * nx, u*u * y + 2*u*t * y1 + t*t * ny))
            lcx, lcy = x1, y1; x, y = nx, ny
        elif C == "A":
            rx, ry, phi, fa, fs, nx, ny = num(), num(), num(), num(), num(), num(), num()
            if rel: nx += x; ny += y
            cur.extend(arc_points(x, y, rx, ry, phi, int(fa), int(fs), nx, ny))
            x, y = nx, ny; lcx = None
        else:
            raise ValueError("commande non gérée : " + cmd)
    if cur: contours.append(cur)
    return contours


def area(pts):
    return abs(sum(pts[i][0] * pts[i - 1][1] - pts[i - 1][0] * pts[i][1] for i in range(len(pts)))) / 2


def clean(pts):
    out = []
    for p in pts:
        if not out or abs(p[0] - out[-1][0]) > 1e-3 or abs(p[1] - out[-1][1]) > 1e-3:
            out.append(p)
    if len(out) > 1 and abs(out[0][0] - out[-1][0]) < 1e-3 and abs(out[0][1] - out[-1][1]) < 1e-3:
        out.pop()
    return out


def main():
    svg = SVG.read_text(encoding="utf-8")
    shapes = []
    for m in re.finditer(r"<path\b([^>]*)/>", svg):
        attrs = m.group(1)
        fill = re.search(r'fill="([^"]+)"', attrs)
        d = re.search(r'\bd="([^"]+)"', attrs)
        if not d:
            continue
        # couleur héritée du groupe : toutes les formes du logo ont leur propre fill
        col = fill.group(1) if fill else None
        if not col or col == "none":
            continue
        for c in parse_path(d.group(1)):
            c = clean(c)
            if len(c) >= 3 and area(c) >= MIN_AREA:
                shapes.append((col, c))

    xs = [p[0] for _, c in shapes for p in c]
    ys = [p[1] for _, c in shapes for p in c]
    x0, y0 = min(xs), min(ys)
    side = max(max(xs) - x0, max(ys) - y0)
    ox = x0 - (side - (max(xs) - x0)) / 2
    oy = y0 - (side - (max(ys) - y0)) / 2

    lines = [
        "#pragma once",
        "// Généré par tools/build_reaper_logo.py depuis tools/reaper-logo.svg : ne pas modifier à la main.",
        "// Logo REAPER en polygones (coordonnées 0..1, carré centré sur le logo), dans l'ordre de dessin.",
        "",
        "namespace rvf::reaperlogo {",
        "",
        "struct Shape { unsigned color; int first, count; };   // color : ImU32 (ABGR)",
        "",
        "inline constexpr float kPoints[] = {",
    ]
    table, first = [], 0
    for col, c in shapes:
        h = col.lstrip("#")
        if len(h) == 3:
            h = "".join(ch * 2 for ch in h)
        r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
        abgr = 0xFF000000 | (b << 16) | (g << 8) | r
        table.append(f"    {{ 0x{abgr:08X}u, {first}, {len(c)} }},   // {col}")
        row = []
        for px, py in c:
            row.append(f"{(px - ox) / side:.5f}f,{(py - oy) / side:.5f}f")
        for k in range(0, len(row), 6):
            lines.append("    " + ", ".join(row[k:k + 6]) + ",")
        first += len(c)
    lines += ["};", "", "inline constexpr Shape kShapes[] = {"] + table + ["};", "", "} // namespace rvf::reaperlogo", ""]
    OUT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"{len(shapes)} formes, {first} points -> {OUT}")


if __name__ == "__main__":
    main()
