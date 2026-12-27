#!/usr/bin/env python3
"""Bake proportional UI fonts for the PSPNDS frontend."""

from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "src/frontend/psp/ui_font.h"

FONTS = [
    ("Ui", "/System/Library/Fonts/HelveticaNeue.ttc", 13, 0),
    ("Hd", "/System/Library/Fonts/HelveticaNeue.ttc", 18, 10),
    ("Title", "/System/Library/Fonts/Palatino.ttc", 20, 2),
]


def bake_face(path, size, index):
    font = ImageFont.truetype(path, size, index=index)
    ascent, descent = font.getmetrics()
    glyphs = []
    atlas = bytearray()
    for code in range(32, 127):
        ch = chr(code)
        bbox = font.getbbox(ch)
        advance = int(round(font.getlength(ch)))
        if bbox is None:
            glyphs.append((0, 0, 0, 0, max(advance, 4), 0))
            continue
        x0, y0, x1, y1 = bbox
        w = max(0, x1 - x0)
        h = max(0, y1 - y0)
        if w == 0 or h == 0:
            glyphs.append((0, 0, 0, 0, max(advance, 4), len(atlas)))
            continue
        img = Image.new("L", (w, h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((-x0, -y0), ch, font=font, fill=255)
        offset = len(atlas)
        atlas.extend(img.tobytes())
        glyphs.append((w, h, x0, y0, max(advance, 1), offset))
    return ascent, descent, glyphs, atlas


def bake_wordmark():
    font = ImageFont.truetype("/System/Library/Fonts/HelveticaNeue.ttc", 20, index=1)
    text = "PSPNDS"
    bbox = font.getbbox(text)
    x0, y0, x1, y1 = bbox
    w, h = x1 - x0, y1 - y0
    img = Image.new("L", (w, h), 0)
    ImageDraw.Draw(img).text((-x0, -y0), text, font=font, fill=255)
    return w, h, img.tobytes()


def c_bytes(data, width=16):
    lines = []
    for i in range(0, len(data), width):
        chunk = ", ".join(f"{b:3d}" for b in data[i : i + width])
        lines.append("\t" + chunk + ",")
    return "\n".join(lines)


def main():
    parts = [
        "#pragma once",
        "",
        "#include <stdint.h>",
        "",
        "struct UiGlyph {",
        "	uint8_t w, h;",
        "	int8_t xoff, yoff;",
        "	uint8_t advance;",
        "	uint16_t offset;",
        "};",
        "",
    ]
    for name, path, size, index in FONTS:
        ascent, descent, glyphs, atlas = bake_face(path, size, index)
        parts.append(f"static const int kFont{name}Ascent = {ascent};")
        parts.append(f"static const int kFont{name}Descent = {descent};")
        parts.append(f"static const UiGlyph kFont{name}[95] = {{")
        for w, h, xoff, yoff, advance, offset in glyphs:
            parts.append(
                f"	{{ {w:2d}, {h:2d}, {xoff:3d}, {yoff:3d}, {advance:2d}, {offset:5d} }},"
            )
        parts.append("};")
        parts.append(f"static const uint8_t kFont{name}Atlas[{len(atlas)}] = {{")
        parts.append(c_bytes(atlas))
        parts.append("};")
        parts.append("")
        print(f"{name}: ascent={ascent} atlas={len(atlas)}")

    w, h, mark = bake_wordmark()
    parts.append(f"static const int kWordmarkW = {w};")
    parts.append(f"static const int kWordmarkH = {h};")
    parts.append(f"static const uint8_t kWordmark[{len(mark)}] = {{")
    parts.append(c_bytes(mark))
    parts.append("};")
    parts.append("")
    OUT.write_text("\n".join(parts))
    print(f"wrote {OUT} wordmark={w}x{h}")


if __name__ == "__main__":
    main()
