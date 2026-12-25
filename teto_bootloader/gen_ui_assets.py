#!/usr/bin/env python3
"""Generate crisp antialiased typography and official Xiaomi emblem for Pipa Boot Manager."""

from __future__ import annotations

import math
import re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

OUT_DIR = Path(__file__).resolve().parent

CHARS = [chr(c) for c in range(32, 127)] + ["\u00b7"]

FONT_CANDIDATES_TITLE = [
    r"C:\Windows\Fonts\seguisb.ttf",
    r"C:\Windows\Fonts\segoeuib.ttf",
    "/usr/share/fonts/truetype/ubuntu/UbuntuSans[wdth,wght].ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
]
FONT_CANDIDATES_SUB = [
    r"C:\Windows\Fonts\segoeui.ttf",
    r"C:\Windows\Fonts\calibri.ttf",
    "/usr/share/fonts/truetype/ubuntu/UbuntuSans[wdth,wght].ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
]
FONT_CANDIDATES_MONO = [
    r"C:\Windows\Fonts\CascadiaMono.ttf",
    r"C:\Windows\Fonts\consola.ttf",
    "/usr/share/fonts/truetype/ubuntu/UbuntuSansMono[wght].ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
]

# Official Xiaomi Mi 2021 squircle SVG path (24x24 viewBox, SimpleIcons).
XIAOMI_SVG_PATH = (
    "M12 0C8.016 0 4.756.255 2.493 2.516.23 4.776 0 8.033 0 12.012"
    "c0 3.98.23 7.235 2.494 9.497C4.757 23.77 8.017 24 12 24"
    "c3.983 0 7.243-.23 9.506-2.491C23.77 19.247 24 15.99 24 12.012"
    "c0-3.984-.233-7.243-2.502-9.504C19.234.252 15.978 0 12 0z"
    "M4.906 7.405h5.624c1.47 0 3.007.068 3.764.827.746.746.827 2.233.83 3.676"
    "v4.54a.15.15 0 0 1-.152.147h-1.947a.15.15 0 0 1-.152-.148V11.83"
    "c-.002-.806-.048-1.634-.464-2.051-.358-.36-1.026-.441-1.72-.458H7.158"
    "a.15.15 0 0 0-.151.147v6.98a.15.15 0 0 1-.152.148H4.906a.15.15 0 0 1-.15-.148"
    "V7.554a.15.15 0 0 1 .15-.149zm12.131 0h1.949a.15.15 0 0 1 .15.15v8.892"
    "a.15.15 0 0 1-.15.148h-1.949a.15.15 0 0 1-.151-.148V7.554a.15.15 0 0 1 .151-.149z"
    "M8.92 10.948h2.046c.083 0 .15.066.15.147v5.352a.15.15 0 0 1-.15.148H8.92"
    "a.15.15 0 0 1-.152-.148v-5.352a.15.15 0 0 1 .152-.147Z"
)

TOKEN_RE = re.compile(r"[MmLlHhVvCcSsQqTtAaZz]|[-+]?(?:\d*\.\d+|\d+)(?:[eE][-+]?\d+)?")


def _arc_points(x0: float, y0: float, rx: float, ry: float, phi_deg: float,
                fa: int, fs: int, x: float, y: float, steps: int = 12) -> list[tuple[float, float]]:
    if (x0 == x and y0 == y) or rx == 0 or ry == 0:
        return [(x, y)]
    rx, ry = abs(rx), abs(ry)
    phi = math.radians(phi_deg % 360.0)
    cp, sp = math.cos(phi), math.sin(phi)
    dx2, dy2 = (x0 - x) / 2.0, (y0 - y) / 2.0
    x1p = cp * dx2 + sp * dy2
    y1p = -sp * dx2 + cp * dy2
    lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
    if lam > 1.0:
        s = math.sqrt(lam)
        rx *= s
        ry *= s
    num = max(0.0, rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p)
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    coef = math.sqrt(num / den) if den > 1e-12 else 0.0
    if fa == fs:
        coef = -coef
    cxp = coef * (rx * y1p / ry)
    cyp = coef * -(ry * x1p / rx)
    cx = cp * cxp - sp * cyp + (x0 + x) / 2.0
    cy = sp * cxp + cp * cyp + (y0 + y) / 2.0

    def vec_ang(ux: float, uy: float, vx: float, vy: float) -> float:
        dot = ux * vx + uy * vy
        mag = math.hypot(ux, uy) * math.hypot(vx, vy)
        ang = math.acos(max(-1.0, min(1.0, dot / max(1e-12, mag))))
        return -ang if (ux * vy - uy * vx) < 0 else ang

    t1 = vec_ang(1.0, 0.0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dt = vec_ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if fs == 0 and dt > 0:
        dt -= 2.0 * math.pi
    elif fs == 1 and dt < 0:
        dt += 2.0 * math.pi

    pts = []
    for i in range(1, steps + 1):
        t = t1 + dt * (i / steps)
        px = cp * rx * math.cos(t) - sp * ry * math.sin(t) + cx
        py = sp * rx * math.cos(t) + cp * ry * math.sin(t) + cy
        pts.append((px, py))
    return pts


def parse_svg_subpaths(d: str) -> list[list[tuple[float, float]]]:
    tokens = TOKEN_RE.findall(d)
    subpaths: list[list[tuple[float, float]]] = []
    cur: list[tuple[float, float]] = []
    cx = cy = sx = sy = 0.0
    i = 0
    cmd = ""
    while i < len(tokens):
        t = tokens[i]
        if t.isalpha():
            cmd = t
            i += 1
            if cmd in ("Z", "z"):
                if cur:
                    cur.append((sx, sy))
                    subpaths.append(cur)
                    cur = []
                cx, cy = sx, sy
            continue

        rel = cmd.islower()
        uc = cmd.upper()
        if uc == "M":
            x, y = float(tokens[i]), float(tokens[i + 1])
            i += 2
            if rel and subpaths or (rel and cur):
                x += cx
                y += cy
            elif rel:
                x += cx
                y += cy
            if cur:
                subpaths.append(cur)
            cx, cy = x, y
            sx, sy = x, y
            cur = [(x, y)]
            cmd = "l" if rel else "L"
        elif uc == "L":
            x, y = float(tokens[i]), float(tokens[i + 1])
            i += 2
            if rel:
                x += cx
                y += cy
            cx, cy = x, y
            cur.append((cx, cy))
        elif uc == "H":
            x = float(tokens[i])
            i += 1
            cx = (cx + x) if rel else x
            cur.append((cx, cy))
        elif uc == "V":
            y = float(tokens[i])
            i += 1
            cy = (cy + y) if rel else y
            cur.append((cx, cy))
        elif uc == "C":
            x1, y1, x2, y2, x, y = (float(tokens[i + k]) for k in range(6))
            i += 6
            if rel:
                x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy
            x0, y0 = cx, cy
            for s in range(1, 25):
                u = s / 24.0
                v = 1.0 - u
                px = v**3 * x0 + 3 * v**2 * u * x1 + 3 * v * u**2 * x2 + u**3 * x
                py = v**3 * y0 + 3 * v**2 * u * y1 + 3 * v * u**2 * y2 + u**3 * y
                cur.append((px, py))
            cx, cy = x, y
        elif uc == "A":
            rx = float(tokens[i]); ry = float(tokens[i + 1]); phi = float(tokens[i + 2])
            fa = int(float(tokens[i + 3])); fs = int(float(tokens[i + 4]))
            x = float(tokens[i + 5]); y = float(tokens[i + 6])
            i += 7
            if rel:
                x += cx; y += cy
            cur.extend(_arc_points(cx, cy, rx, ry, phi, fa, fs, x, y))
            cx, cy = x, y
        else:
            raise ValueError(f"Unsupported SVG command {cmd}")
    if cur:
        subpaths.append(cur)
    return subpaths


def rasterize_svg_mask(d: str, out_size: int, ss: int = 8) -> Image.Image:
    W = out_size * ss
    scale = W / 24.0
    subpaths = [[(x * scale, y * scale) for x, y in sp] for sp in parse_svg_subpaths(d)]
    edges = []
    for sp in subpaths:
        for k in range(len(sp) - 1):
            x0, y0 = sp[k]
            x1, y1 = sp[k + 1]
            if y0 == y1:
                continue
            if y0 > y1:
                x0, y0, x1, y1 = x1, y1, x0, y0
            edges.append((y0, y1, x0, (x1 - x0) / (y1 - y0)))

    mask_hi = Image.new("L", (W, W), 0)
    px = mask_hi.load()
    for y in range(W):
        yf = y + 0.5
        xs = []
        for y0, y1, x0, slope in edges:
            if y0 <= yf < y1:
                xs.append(x0 + (yf - y0) * slope)
        xs.sort()
        for j in range(0, len(xs) - 1, 2):
            a = max(0, int(math.floor(xs[j] + 0.5)))
            b = min(W, int(math.floor(xs[j + 1] + 0.5)))
            for x in range(a, b):
                px[x, y] = 255
    return mask_hi.resize((out_size, out_size), Image.Resampling.LANCZOS)


def make_xiaomi_logo(size: int = 108) -> Image.Image:
    """Official Xiaomi squircle (#FF6900) with crisp white 'mi' interior."""
    outer_mask = rasterize_svg_mask(XIAOMI_SVG_PATH, size, ss=8)
    # Squircle base color #FF6900; fill the interior 'mi' cutout with pure white by masking inside the outer squircle.
    squircle_only = rasterize_svg_mask(XIAOMI_SVG_PATH.split("M4.906")[0], size, ss=8)
    white_bg = Image.new("RGBA", (size, size), (255, 255, 255, 255))
    orange_fg = Image.new("RGBA", (size, size), (0xFF, 0x69, 0x00, 255))
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    # First fill the outer squircle with crisp white (for the 'mi' letters).
    out.paste(white_bg, (0, 0), squircle_only)
    # Composite the orange squircle minus cutouts on top.
    orange_layer = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    orange_layer.paste(orange_fg, (0, 0), outer_mask)
    return Image.alpha_composite(out, orange_layer)


def pick_font(candidates: list[str], size: int) -> ImageFont.FreeTypeFont:
    for p in candidates:
        if Path(p).is_file():
            return ImageFont.truetype(p, size=size)
    return ImageFont.load_default()


def pack_font(name: str, font: ImageFont.FreeTypeFont, line_h: int) -> tuple[str, str]:
    ascent, _descent = font.getmetrics()
    glyph_meta = []
    bitmap = bytearray()

    for ch in CHARS:
        cp = ord(ch)
        adv = max(4, int(round(font.getlength(ch))))
        bbox = font.getbbox(ch)
        if ch == " " or not bbox or bbox[2] <= bbox[0] or bbox[3] <= bbox[1]:
            glyph_meta.append((cp, adv, 0, 0, 0, 0, 0))
            continue

        x0, y0, x1, y1 = bbox
        gw = x1 - x0
        gh = y1 - y0
        im = Image.new("L", (gw + 2, gh + 2), 0)
        draw = ImageDraw.Draw(im)
        draw.text((1 - x0, 1 - y0), ch, font=font, fill=255)
        raw = list(getattr(im, "get_flattened_data", im.getdata)())
        w, h = im.size
        offset = len(bitmap)
        bitmap.extend(raw)
        glyph_meta.append((cp, adv, w, h, x0 - 1, y0 - 1, offset))

    h_lines = [
        f"extern const struct ui_glyph {name}_glyphs[{len(glyph_meta)}];",
        f"extern const uint8_t {name}_bitmap[{max(1, len(bitmap))}];",
        f"#define {name.upper()}_COUNT {len(glyph_meta)}u",
        f"#define {name.upper()}_LINE_H {line_h}",
        f"#define {name.upper()}_ASCENT {ascent}",
    ]

    c_lines = [f"const uint8_t {name}_bitmap[{max(1, len(bitmap))}] = {{"]
    if bitmap:
        for i in range(0, len(bitmap), 16):
            row = ",".join(f"0x{b:02x}" for b in bitmap[i : i + 16])
            c_lines.append(f"\t{row},")
    else:
        c_lines.append("\t0x00,")
    c_lines.append("};")
    c_lines.append(f"const struct ui_glyph {name}_glyphs[{len(glyph_meta)}] = {{")
    for cp, adv, w, h, ox, oy, off in glyph_meta:
        c_lines.append(f"\t{{ 0x{cp:04x}u, {adv}, {w}, {h}, {ox}, {oy}, {off}u }},")
    c_lines.append("};")
    return "\n".join(h_lines), "\n".join(c_lines)


def main() -> None:
    font_title = pick_font(FONT_CANDIDATES_TITLE, 38)
    font_sub = pick_font(FONT_CANDIDATES_SUB, 24)
    font_mono = pick_font(FONT_CANDIDATES_MONO, 20)

    th, tc = pack_font("ui_font_title", font_title, 48)
    sh, sc = pack_font("ui_font_sub", font_sub, 32)
    mh, mc = pack_font("ui_font_mono", font_mono, 26)

    logo = make_xiaomi_logo(104)
    px = list(getattr(logo, "get_flattened_data", logo.getdata)())
    logo_c = [f"const uint32_t xiaomi_logo_argb[{logo.width * logo.height}] = {{"]
    row = []
    for r, g, b, a in px:
        val = (a << 24) | (r << 16) | (g << 8) | b
        row.append(f"0x{val:08x}u")
        if len(row) == 8:
            logo_c.append("\t" + ",".join(row) + ",")
            row = []
    if row:
        logo_c.append("\t" + ",".join(row) + ",")
    logo_c.append("};")

    hdr = """#pragma once
#include <stdint.h>

struct ui_glyph {
\tuint32_t cp;
\tuint8_t adv;
\tuint8_t w;
\tuint8_t h;
\tint8_t ox;
\tint8_t oy;
\tuint32_t offset;
};

struct ui_font {
\tconst struct ui_glyph *glyphs;
\tunsigned count;
\tconst uint8_t *bitmap;
\tint line_h;
\tint ascent;
};

""" + th + "\n\n" + sh + "\n\n" + mh + f"""

#define XIAOMI_LOGO_W {logo.width}
#define XIAOMI_LOGO_H {logo.height}
extern const uint32_t xiaomi_logo_argb[{logo.width * logo.height}];

extern const struct ui_font g_font_title;
extern const struct ui_font g_font_sub;
extern const struct ui_font g_font_mono;
"""

    src = """#include "ui_assets.h"

""" + tc + "\n\n" + sc + "\n\n" + mc + "\n\n" + "\n".join(logo_c) + "\n\n" + """const struct ui_font g_font_title = {
\tui_font_title_glyphs,
\tUI_FONT_TITLE_COUNT,
\tui_font_title_bitmap,
\tUI_FONT_TITLE_LINE_H,
\tUI_FONT_TITLE_ASCENT
};

const struct ui_font g_font_sub = {
\tui_font_sub_glyphs,
\tUI_FONT_SUB_COUNT,
\tui_font_sub_bitmap,
\tUI_FONT_SUB_LINE_H,
\tUI_FONT_SUB_ASCENT
};

const struct ui_font g_font_mono = {
\tui_font_mono_glyphs,
\tUI_FONT_MONO_COUNT,
\tui_font_mono_bitmap,
\tUI_FONT_MONO_LINE_H,
\tUI_FONT_MONO_ASCENT
};
"""

    (OUT_DIR / "ui_assets.h").write_text(hdr, encoding="utf-8", newline="\n")
    (OUT_DIR / "ui_assets.c").write_text(src, encoding="utf-8", newline="\n")
    print(f"Generated ui_assets.h ({len(hdr)} B) and ui_assets.c ({len(src)} B)")


if __name__ == "__main__":
    main()
