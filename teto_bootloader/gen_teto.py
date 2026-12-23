#!/usr/bin/env python3
"""Convert teto.webp into RGB565+RLE C source/header for teto_bootloader."""
import sys
from pathlib import Path
from PIL import Image

TARGET_W = 512


def main() -> None:
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("teto.webp")
    out_dir = src.parent

    im = Image.open(src).convert("RGB")
    target_h = round(im.height * TARGET_W / im.width)
    im = im.resize((TARGET_W, target_h), Image.Resampling.LANCZOS)

    px = list(im.get_flattened_data())
    rgb565 = []
    for r, g, b in px:
        if r < 10 and g < 10 and b < 10:
            rgb565.append(0)
        else:
            rgb565.append(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))

    pairs = []
    i = 0
    n = len(rgb565)
    while i < n:
        c = rgb565[i]
        j = i + 1
        while j < n and rgb565[j] == c and (j - i) < 65535:
            j += 1
        pairs.append((j - i, c))
        i = j

    hdr = f"""#pragma once
#include <stdint.h>

#define TETO_IMG_W {TARGET_W}
#define TETO_IMG_H {target_h}
#define TETO_RLE_PAIRS {len(pairs)}u

extern const uint16_t teto_rle[TETO_RLE_PAIRS * 2u];
"""
    (out_dir / "teto_img.h").write_text(hdr)

    lines = [
        '#include "teto_img.h"',
        "",
        "const uint16_t teto_rle[TETO_RLE_PAIRS * 2u] = {",
    ]
    row = []
    for cnt, col in pairs:
        row.append(f"{cnt},0x{col:04x}")
        if len(row) == 8:
            lines.append("\t" + ",".join(row) + ",")
            row = []
    if row:
        lines.append("\t" + ",".join(row) + ",")
    lines.append("};")
    lines.append("")
    (out_dir / "teto_img.c").write_text("\n".join(lines))
    print(f"generated teto_img.{{h,c}}: {TARGET_W}x{target_h}, {len(pairs)} RLE pairs ({len(pairs)*4} bytes)")


if __name__ == "__main__":
    main()
