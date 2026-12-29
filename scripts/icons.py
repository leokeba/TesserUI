#!/usr/bin/env python3
"""Writes src/tesserui/lvgl_icons.h: the web's icons, as an LVGL font.

    uv run --with resvg-py --with pillow python scripts/icons.py

web/src/icons.ts draws them as strokes on a 24x24 grid. A screen gets the
same ones, 16 pixels wide with 4 bits of opacity, in a font of one glyph each:
a label shows one, in its text's color. Run again when icons.ts changes.
"""
import io
import re
from pathlib import Path

import resvg_py
from PIL import Image

SIZE = 16
FIRST = 0xE000  # private use, away from LVGL's symbols (U+F000)
ROOT = Path(__file__).resolve().parent.parent


def draw(path):
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{SIZE}" height="{SIZE}" viewBox="0 0 24 24" fill="none" '
           f'stroke="#fff" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="{path}"/></svg>')
    image = Image.open(io.BytesIO(bytes(resvg_py.svg_to_bytes(svg_string=svg))))
    pixels = image.convert("RGBA").getchannel("A").tobytes()
    nibbles = [(p + 8) // 17 for p in pixels]
    return bytes(nibbles[i] << 4 | nibbles[i + 1] for i in range(0, len(nibbles), 2))


def main():
    source = (ROOT / "web/src/icons.ts").read_text()
    icons = sorted(re.findall(r"^  '?([\w-]+)'?: '([^']+)',$", source, re.M))
    size = SIZE * SIZE // 2
    out = ["// Written by scripts/icons.py from web/src/icons.ts: don't edit.",
           "#pragma once", "", "namespace tesserui {", "",
           f"constexpr uint32_t kFirstIcon = 0x{FIRST:X};",
           "// In the order of their glyphs, which is the alphabet's.",
           "constexpr const char* const kIconNames[] = {"]
    out += [f'    "{name}",' for name, _ in icons]
    out += ["};", f"constexpr int kIconSize = {SIZE};", "constexpr uint8_t kIconBitmaps[] = {"]
    for name, path in icons:
        data = draw(path)
        assert len(data) == size and any(data), name
        out.append(f"    // {name}")
        out += ["    " + " ".join(f"0x{b:02x}," for b in data[i:i + 16]) for i in range(0, size, 16)]
    out += ["};", "// The first is LVGL's \"no glyph\".", "constexpr lv_font_fmt_txt_glyph_dsc_t kIconGlyphs[] = {", "    {0, 0, 0, 0, 0, 0},"]
    out += [f"    {{{i * size}, {SIZE * 16}, {SIZE}, {SIZE}, 0, 0}}," for i in range(len(icons))]
    out += ["};", "", "}  // namespace tesserui", ""]
    (ROOT / "src/tesserui/lvgl_icons.h").write_text("\n".join(out))
    print(f"{len(icons)} icons, {len(icons) * size} bytes")


main()
