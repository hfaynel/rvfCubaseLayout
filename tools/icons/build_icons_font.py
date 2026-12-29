#!/usr/bin/env python3
# Construit la police d'icônes rvf (rvfIcons.ttf) à partir des fichiers svg/<nom>.svg et de codepoints.json.
#
#   pip install fonttools skia-pathops
#   python tools/icons/build_icons_font.py               -> tools/icons/rvfIcons.ttf
#   python tools/icons/build_icons_font.py --header      -> idem + src/ui/RvfIconsData.h (police dans la DLL)
#   python tools/icons/build_icons_font.py --header-only -> src/ui/RvfIconsData.h depuis le rvfIcons.ttf existant
#                                                           (aucun module à installer)
#
# Les SVG sont dessinés sur une grille de 20 x 20 (1 unité = 1 pixel à 20 px). Éléments acceptés :
#   <path d fill fill-rule stroke stroke-width stroke-linecap stroke-linejoin>
#   <rect x y width height rx transform="rotate(a cx cy)" fill stroke stroke-width>
# Un élément plein (fill) suit sa règle de remplissage (evenodd : les sous-chemins imbriqués font des creux) ;
# un élément tracé (stroke) est converti en contour. Tous les éléments d'une icône sont additionnés.
import json
import math
import os
import re
import sys
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def load_build_modules():
    # Modules de construction, chargés seulement pour construire la police (pas pour --header-only)
    global pathops, FontBuilder, Cu2QuPen, TransformPen, TTGlyphPen, parse_path, Glyph, CAP, JOIN
    import pathops
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.cu2quPen import Cu2QuPen
    from fontTools.pens.transformPen import TransformPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.svgLib.path.parser import parse_path
    from fontTools.ttLib.tables._g_l_y_f import Glyph
    CAP = {"butt": pathops.LineCap.BUTT_CAP, "round": pathops.LineCap.ROUND_CAP, "square": pathops.LineCap.SQUARE_CAP}
    JOIN = {"miter": pathops.LineJoin.MITER_JOIN, "round": pathops.LineJoin.ROUND_JOIN, "bevel": pathops.LineJoin.BEVEL_JOIN}


def rounded_rect(x, y, w, h, r):
    if r <= 0:
        return f"M{x} {y}h{w}v{h}h{-w}z"
    return (f"M{x + r} {y}h{w - 2 * r}a{r} {r} 0 0 1 {r} {r}v{h - 2 * r}a{r} {r} 0 0 1 {-r} {r}"
            f"h{-(w - 2 * r)}a{r} {r} 0 0 1 {-r} {-r}v{-(h - 2 * r)}a{r} {r} 0 0 1 {r} {-r}z")


def rotation(transform):
    # « rotate(a cx cy) » -> matrice affine (seule transformation utilisée par les icônes)
    m = re.search(r"rotate\(\s*(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)\s*\)", transform or "")
    if not m:
        return None
    a, cx, cy = math.radians(float(m.group(1))), float(m.group(2)), float(m.group(3))
    c, s = math.cos(a), math.sin(a)
    return (c, s, -s, c, cx - c * cx + s * cy, cy - s * cx - c * cy)


def element_path(el):
    tag = el.tag.split("}")[-1]
    if tag == "path":
        d = el.get("d")
    elif tag == "rect":
        d = rounded_rect(*(float(el.get(k, 0)) for k in ("x", "y", "width", "height", "rx")))
    else:
        return None
    stroked = el.get("stroke") not in (None, "none")
    rule = pathops.FillType.EVEN_ODD if el.get("fill-rule") == "evenodd" and not stroked else pathops.FillType.WINDING
    p = pathops.Path(fillType=rule)
    pen = p.getPen()
    t = rotation(el.get("transform"))
    parse_path(d, TransformPen(pen, t) if t else pen)
    if stroked:
        p.stroke(float(el.get("stroke-width", 1)), CAP[el.get("stroke-linecap", "butt")],
                 JOIN[el.get("stroke-linejoin", "miter")], 4)
        p.convertConicsToQuads()
    p.simplify(fix_winding=True)
    return p


def icon_path(svg_file):
    out = None
    for el in ET.parse(svg_file).getroot().iter():
        p = element_path(el)
        if p is None:
            continue
        out = p if out is None else pathops.op(out, p, pathops.PathOp.UNION, fix_winding=True)
    return out


def write_header(ttf):
    # src/ui/RvfIconsData.h : la police en tableau d'octets, comme IconsData.h (Lucide)
    data = open(ttf, "rb").read()
    spec = json.load(open(os.path.join(HERE, "codepoints.json"), encoding="utf-8"))
    lines = [
        "#pragma once",
        "// GÉNÉRÉ par tools/icons/build_icons_font.py --header — ne pas modifier à la main.",
        "// Icônes rvf (style « Bloc précis »), sources : tools/icons/svg, codes : tools/icons/codepoints.json.",
        f"// {len(spec['icons'])} icônes, police de {len(data)} octets.",
        "",
        f"inline constexpr unsigned int kRvfIconsFontSize = {len(data)};",
        "alignas(4) inline constexpr unsigned char kRvfIconsFont[] = {",
    ]
    for i in range(0, len(data), 20):
        lines.append("    " + ",".join(f"0x{b:02x}" for b in data[i:i + 20]) + ",")
    lines.append("};")
    dst = os.path.join(ROOT, "src", "ui", "RvfIconsData.h")
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print(f"{dst} : {len(data)} octets")


def main():
    if "--header-only" in sys.argv:
        write_header(os.path.join(HERE, "rvfIcons.ttf"))
        return
    load_build_modules()
    spec = json.load(open(os.path.join(HERE, "codepoints.json"), encoding="utf-8"))
    unit = spec.get("unitsPerGrid", 62)          # 1 unité de la grille = `unit` unités de police (em = 1000)
    upm, top = 1000, 20 * unit - 200
    order, cmap, glyphs, metrics = [".notdef"], {}, {".notdef": Glyph()}, {}
    for name, codes in spec["icons"].items():
        svg = os.path.join(HERE, "svg", f"{name}.svg")
        if not os.path.exists(svg):
            print(f"  manquant : svg/{name}.svg", file=sys.stderr)
            continue
        tt = TTGlyphPen(None)
        icon_path(svg).draw(TransformPen(Cu2QuPen(tt, max_err=0.5, reverse_direction=True), (unit, 0, 0, -unit, 0, top)))
        gname = f"rvf_{name}"
        order.append(gname)
        glyphs[gname] = tt.glyph()
        for c in codes:
            cmap[int(c[2:], 16)] = gname
    fb = FontBuilder(upm, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    glyf = fb.font["glyf"]
    for n in order:
        g = glyf[n]
        g.recalcBounds(glyf)
        metrics[n] = (upm, int(getattr(g, "xMin", 0)) if g.numberOfContours else 0)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=top, descent=-200)
    fb.setupNameTable({"familyName": "rvf Icons", "styleName": "Regular", "uniqueFontIdentifier": "rvfIcons",
                       "fullName": "rvf Icons", "psName": "rvfIcons-Regular", "version": "Version 1.0",
                       "copyright": "Copyright (c) Herve Faynel / RVFAudio"})
    fb.setupOS2(sTypoAscender=top, sTypoDescender=-200, usWinAscent=top, usWinDescent=200)
    fb.setupPost()
    dst = os.path.join(HERE, "rvfIcons.ttf")
    fb.save(dst)
    print(f"{dst} : {len(order) - 1} icônes, {len(cmap)} codes")
    if "--header" in sys.argv:
        write_header(dst)


if __name__ == "__main__":
    main()
