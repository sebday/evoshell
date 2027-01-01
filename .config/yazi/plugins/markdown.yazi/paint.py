#!/usr/bin/env python3
"""Rasterize a Yazi markdown preview pane: text rows plus pasted images."""

import hashlib
import json
import os
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

FONT_REG = "/usr/share/fonts/TTF/CaskaydiaMonoNerdFont-Regular.ttf"
FONT_BOLD = "/usr/share/fonts/TTF/CaskaydiaMonoNerdFont-Bold.ttf"
FONT_ITAL = "/usr/share/fonts/TTF/CaskaydiaMonoNerdFont-Italic.ttf"
FONT_BI = "/usr/share/fonts/TTF/CaskaydiaMonoNerdFont-BoldItalic.ttf"

# role: color key, bold, italic, dim, underline, strike
ROLES = {
    "plain": ("foreground", False, False, False, False, False),
    "h1": ("cyan", True, False, False, False, False),
    "h2": ("blue", True, False, False, False, False),
    "h3": ("magenta", True, False, False, False, False),
    "h4": ("yellow", True, False, False, False, False),
    "bold": ("foreground", True, False, False, False, False),
    "italic": ("foreground", False, True, False, False, False),
    "bold_italic": ("foreground", True, True, False, False, False),
    "strike": ("foreground", False, False, True, False, True),
    "code": ("yellow", False, False, False, False, False),
    "link": ("cyan", False, False, False, True, False),
    "link_bold": ("cyan", True, False, False, True, False),
    "img": ("magenta", False, False, True, False, False),
    "bullet": ("cyan", True, False, False, False, False),
    "check_on": ("green", True, False, False, False, False),
    "check_off": ("muted", False, False, False, False, False),
    "rule": ("muted", False, False, False, False, False),
    "quote_bar": ("cyan", False, False, True, False, False),
    "quote_txt": ("foreground", False, True, True, False, False),
    "code_frame": ("muted", False, False, False, False, False),
    "code_lang": ("blue", True, False, False, False, False),
    "code_body": ("green", False, False, False, False, False),
    "code_comment": ("muted", False, True, False, False, False),
    "tbl_border": ("muted", False, False, False, False, False),
    "tbl_head": ("cyan", True, False, False, False, False),
    "fm_key": ("blue", True, False, False, False, False),
    "fm_val": ("foreground", False, False, True, False, False),
}

FALLBACK = {
    "foreground": "#ede4e6",
    "background": "#0b0708",
    "muted": "#6e555b",
    "accent": "#e01e3b",
    "cyan": "#d4757f",
    "blue": "#d93b58",
    "magenta": "#c94a6a",
    "yellow": "#e89b4a",
    "green": "#5ec28b",
}


def parse_hex(value, fallback):
    text = str(value or fallback).strip()
    if text.startswith("#"):
        text = text[1:]
    if len(text) != 6:
        text = fallback[1:]
    return tuple(int(text[i : i + 2], 16) for i in (0, 2, 4))


def load_theme(path):
    colors = dict(FALLBACK)
    try:
        data = json.loads(Path(path).read_text())
    except (OSError, json.JSONDecodeError):
        data = {}
    for key in FALLBACK:
        if isinstance(data.get(key), str):
            colors[key] = data[key]
    return {key: parse_hex(colors[key], FALLBACK[key]) for key in FALLBACK}


def dim_color(color, background):
    return tuple(int(c * 0.55 + b * 0.45) for c, b in zip(color, background))


def font_for(bold, italic, size):
    if bold and italic:
        path = FONT_BI
    elif bold:
        path = FONT_BOLD
    elif italic:
        path = FONT_ITAL
    else:
        path = FONT_REG
    return ImageFont.truetype(path, size)


def scaled_image(path, draw_w, draw_h, cache_dir):
    try:
        mtime = os.stat(path).st_mtime_ns
    except OSError:
        return None
    key = hashlib.sha1(f"{path}\0{mtime}\0{draw_w}\0{draw_h}".encode()).hexdigest()
    cached = cache_dir / f"scaled-{key}.png"
    if cached.exists():
        try:
            return Image.open(cached).convert("RGBA")
        except OSError:
            pass
    try:
        src = Image.open(path).convert("RGBA")
    except OSError:
        return None
    if src.size != (draw_w, draw_h):
        src = src.resize((draw_w, draw_h), Image.Resampling.BILINEAR)
    tmp = cached.with_name(cached.name + ".part")
    src.save(tmp, "PNG", compress_level=1)
    tmp.replace(cached)
    return src


def paste_image(canvas, item, cache_dir):
    path = item.get("path") or ""
    draw_w = max(1, int(item["w"]))
    draw_h = max(1, int(item["h"]))
    src = scaled_image(path, draw_w, draw_h, cache_dir)
    if src is None:
        return
    cx = max(0, int(item["cx"]))
    cy = max(0, int(item["cy"]))
    cw = max(1, int(item["cw"]))
    ch = max(1, int(item["ch"]))
    crop = src.crop((cx, cy, min(draw_w, cx + cw), min(draw_h, cy + ch)))
    canvas.paste(crop, (int(item["x"]), int(item["y"])), crop)


def main():
    if len(sys.argv) != 3:
        print("usage: paint.py SPEC.json OUT.png", file=sys.stderr)
        return 2
    spec = json.loads(Path(sys.argv[1]).read_text())
    pane_w = max(1, int(spec["pane_w"]))
    pane_h = max(1, int(spec["pane_h"]))
    cell_w = float(spec["cell_w"])
    cell_h = float(spec["cell_h"])
    font_px = max(10, int(round(cell_w / 0.5859375)))
    theme = load_theme(spec.get("theme") or "")
    background = theme["background"]

    canvas = Image.new("RGBA", (pane_w, pane_h), background + (255,))
    draw = ImageDraw.Draw(canvas)
    fonts = {
        (False, False): font_for(False, False, font_px),
        (True, False): font_for(True, False, font_px),
        (False, True): font_for(False, True, font_px),
        (True, True): font_for(True, True, font_px),
    }
    ascent, descent = fonts[(False, False)].getmetrics()
    text_h = ascent + descent

    for row, spans in enumerate(spec.get("lines") or []):
        y = row * cell_h + max(0.0, (cell_h - text_h) / 2.0)
        col = 0
        for span in spans:
            role = span[0] if span else "plain"
            text = span[1] if len(span) > 1 else ""
            color_key, bold, italic, dim, underline, strike = ROLES.get(role, ROLES["plain"])
            color = theme.get(color_key, theme["foreground"])
            if dim:
                color = dim_color(color, background)
            font = fonts[(bold, italic)]
            for ch in text:
                x = col * cell_w
                draw.text((x, y), ch, font=font, fill=color + (255,))
                if underline:
                    uy = y + ascent + 1
                    draw.line((x, uy, x + cell_w, uy), fill=color + (255,), width=1)
                if strike:
                    sy = y + ascent * 0.62
                    draw.line((x, sy, x + cell_w, sy), fill=color + (255,), width=1)
                col += 1

    out = Path(sys.argv[2])
    cache_dir = out.parent
    for item in spec.get("images") or []:
        paste_image(canvas, item, cache_dir)

    tmp = out.with_name(out.name + ".part")
    canvas.save(tmp, "PNG", compress_level=1)
    tmp.replace(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
