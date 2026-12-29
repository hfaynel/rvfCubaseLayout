#!/usr/bin/env python3
"""Génère src/ui/IconsData.h : sous-ensemble de la police d'icônes Lucide (licence ISC),
intégré dans la DLL (une quinzaine de Ko, pas besoin de compression), + une macro UTF-8 par icône (ICON_POWER...).

Ajouter une icône : ajouter son nom Lucide (https://lucide.dev/icons) dans ICONS, puis
    npm pack lucide-static && tar xzf lucide-static-*.tgz
    python tools/build_icons.py package/font
(nécessite `pip install fonttools`)."""
import json, sys, pathlib
from fontTools import subset

ICONS = [
    "power", "circle", "headphones", "ear", "pencil", "chevron-down", "chevron-right",
    "plus", "x", "trash-2", "search", "refresh-cw", "lock", "lock-open", "log-in", "log-out",
    "route", "timer", "notebook-pen", "audio-waveform", "audio-lines", "music", "piano",
    "folder", "settings-2", "sliders-horizontal", "volume-2", "volume-x", "ellipsis",
    "arrow-left-right", "move-horizontal", "zap", "send", "plug", "layers", "eye", "eye-off",
    "square-pen", "monitor-speaker", "radio", "circle-dot", "split", "link", "list",
    "spline", "folder-open", "chevrons-down-up", "chevrons-up-down", "crosshair", "palette",
    "arrow-up-down", "keyboard-music", "triangle", "chevron-up", "settings", "repeat", "pin", "pin-off",
    "pipette", "shuffle", "dices", "import", "blend", "aperture", "copy", "rotate-ccw", "minus",
]

font_dir = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "package/font")
info = json.loads((font_dir / "info.json").read_text())
root = pathlib.Path(__file__).resolve().parent.parent

codes = {}
for name in ICONS:
    if name not in info:
        sys.exit(f"icône inconnue dans Lucide : {name}")
    codes[name] = int(info[name]["encodedCode"].lstrip("\\"), 16)

opts = subset.Options()
opts.drop_tables += ["GSUB", "GPOS", "GDEF"]
opts.notdef_outline = True
font = subset.load_font(str(font_dir / "lucide.ttf"), opts)
sub = subset.Subsetter(opts)
sub.populate(unicodes=list(codes.values()))
sub.subset(font)
out_ttf = root / "build_icons_subset.ttf"
font.save(str(out_ttf))
data = out_ttf.read_bytes()
out_ttf.unlink()

lo, hi = min(codes.values()), max(codes.values())
lines = [
    "#pragma once",
    "// GÉNÉRÉ par tools/build_icons.py — ne pas modifier à la main.",
    "// Icônes Lucide (https://lucide.dev), licence ISC.",
    f"// {len(codes)} icônes, police de {len(data)} octets.",
    "",
    f"#define ICON_MIN 0x{lo:04X}",
    f"#define ICON_MAX 0x{hi:04X}",
]
for name, cp in codes.items():
    macro = "ICON_" + name.upper().replace("-", "_")
    utf8 = "".join(f"\\x{b:02x}" for b in chr(cp).encode("utf-8"))
    lines.append(f'#define {macro:<26} "{utf8}"')
lines += ["", f"inline constexpr unsigned int kIconsFontSize = {len(data)};",
          "alignas(4) inline constexpr unsigned char kIconsFont[] = {"]
for i in range(0, len(data), 20):
    lines.append("    " + ",".join(f"0x{b:02x}" for b in data[i:i + 20]) + ",")
lines.append("};")
(root / "src" / "ui" / "IconsData.h").write_text("\n".join(lines) + "\n", encoding="utf-8")
print(f"{len(codes)} icônes -> {len(data)} octets")
