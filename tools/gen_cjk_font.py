"""Generate the 16x16 CJK bitmap font header for the panel firmware.

The firmware draws text by hand (no LVGL), so it needs font data.  This
script renders the CJK block of Noto Sans TC at 14 px into 16x16 1-bit cells
and writes a C header that `firmware/src/ui.c` includes:

    python tools/gen_cjk_font.py            # writes firmware/src/font_cjk.h

Coverage: the CJK Unified Ideographs block (U+4E00..U+9FFF, which includes the
Cantonese characters used in Hong Kong writing) plus CJK punctuation, kana and
fullwidth forms.  The bitmap is derived from Noto Sans TC (SIL Open Font
License 1.1, (c) 2014-2021 Adobe, Reserved Font Name "Source"); the generated
header carries that notice.  Run this again only when the coverage or the
rendering changes -- the output is checked in, so a normal build needs no font.

Cell format matches font_8x16.h / font_16x32.h: cell_h rows of cell_w/8 bytes,
one byte per 8 horizontal pixels, MSB = leftmost pixel.  A 16x16 glyph is 32
bytes.  U+4E00..U+9FFF is contiguous so the firmware indexes it directly; the
small extra set uses a sorted code table (binary search).
"""

from __future__ import annotations

import argparse
import os
import sys

from PIL import Image, ImageDraw, ImageFont

CELL_W = 16
CELL_H = 16
PX = 14            # font size that fits the 16 px cell without clipping descenders
WEIGHT = 600       # SemiBold: readable at 16 px on the 320x240 panel
BASELINE = 13      # baseline row in the cell (anchor "ls")
THRESHOLD = 128

URO_FIRST = 0x4E00
URO_LAST = 0x9FFF
URO_COUNT = URO_LAST - URO_FIRST + 1

# Punctuation, symbols, kana and fullwidth forms that appear in questions.
EXTRA_RANGES = [
    (0x00B7, 0x00B7),   # middle dot
    (0x00D7, 0x00D7),   # multiplication sign
    (0x2010, 0x2027),   # dashes, quotes, ellipsis
    (0x2030, 0x203B),   # per mille, primes, reference mark
    (0x2190, 0x21FF),   # arrows
    (0x25A0, 0x25CF),   # geometric shapes (bullet, circles, squares)
    (0x2605, 0x2606),   # filled / hollow star
    (0x3000, 0x303F),   # CJK symbols and punctuation
    (0x3040, 0x30FF),   # hiragana + katakana
    (0xFF01, 0xFF5E),   # fullwidth ASCII variants
    (0xFFE0, 0xFFE5),   # fullwidth currency signs
]

DEFAULT_FONTS = [
    "NotoSansTC-VF.ttf",
    "NotoSansSC-VF.ttf",
    "NotoSansCJK-VF.ttf",
]
FONT_DIRS = [
    os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts"),
    ".",
]


def find_font(explicit: str | None = None) -> str:
    """Return a usable CJK font path (explicit arg > CJK_FONT env > defaults)."""
    candidates: list[str] = []
    if explicit:
        candidates.append(explicit)
    env = os.environ.get("CJK_FONT")
    if env:
        candidates.append(env)
    candidates.extend(DEFAULT_FONTS)
    for name in candidates:
        if os.path.isabs(name):
            if os.path.exists(name):
                return name
            continue
        for directory in FONT_DIRS:
            path = os.path.join(directory, name)
            if os.path.exists(path):
                return path
    raise SystemExit("CJK font not found; pass --font <path> or set CJK_FONT")


def load_font(path: str) -> ImageFont.FreeTypeFont:
    font = ImageFont.truetype(path, PX)
    try:
        font.set_variation_by_axes([WEIGHT])
    except (AttributeError, OSError):
        pass  # static font: keep its default instance
    return font


def render_glyph(font: ImageFont.FreeTypeFont, ch: str) -> bytes:
    """Render one character into the 16x16 cell as 16 rows x 2 bytes."""
    cell = Image.new("L", (CELL_W, CELL_H), 0)
    ImageDraw.Draw(cell).text((0, BASELINE), ch, font=font, fill=255, anchor="ls")
    pixels = cell.load()
    out = bytearray()
    for row in range(CELL_H):
        hi = 0
        lo = 0
        for x in range(CELL_W):
            if pixels[x, row] >= THRESHOLD:
                if x < 8:
                    hi |= 1 << (7 - x)
                else:
                    lo |= 1 << (15 - x)
        out += bytes((hi, lo))
    return bytes(out)


# ---- importable helpers (tools/design_mock.py uses the exact same bitmaps) ----

_mock_font: ImageFont.FreeTypeFont | None = None
_mock_glyphs: dict[str, bytes] = {}


def mock_glyph(ch: str) -> bytes | None:
    """Bitmap of one character for the design mock; None when not covered."""
    global _mock_font
    cp = ord(ch)
    covered = URO_FIRST <= cp <= URO_LAST or any(a <= cp <= b for a, b in EXTRA_RANGES)
    if not covered:
        return None
    if _mock_font is None:
        _mock_font = load_font(find_font())
    cached = _mock_glyphs.get(ch)
    if cached is None:
        cached = render_glyph(_mock_font, ch)
        _mock_glyphs[ch] = cached
    return cached


def _fmt_glyph(glyph: bytes) -> str:
    return "{" + ",".join("0x%02x" % b for b in glyph) + "}"


def emit(font: ImageFont.FreeTypeFont, out_path: str) -> tuple[int, int]:
    """Write the header.  Returns (total glyphs, file bytes)."""
    extras: list[tuple[int, bytes]] = []
    for first, last in EXTRA_RANGES:
        for cp in range(first, last + 1):
            extras.append((cp, render_glyph(font, chr(cp))))

    lines: list[str] = [
        "/* Generated by tools/gen_cjk_font.py -- do not edit by hand.",
        " *",
        " * Source font: Noto Sans TC (variable) weight %d @ %d px." % (WEIGHT, PX),
        " * Copyright (c) 2014-2021 Adobe (http://www.adobe.com/), with Reserved",
        " * Font Name 'Source'. Licensed under the SIL Open Font License, Version",
        " * 1.1 (http://scripts.sil.org/OFL). This bitmap is derived from that",
        " * font and is distributed under the same license.",
        " *",
        " * 16x16 cells, 2 bytes per row, MSB = leftmost pixel, rows top to bottom.",
        " * U+4E00..U+9FFF is contiguous (direct index); the rest uses a sorted",
        " * code table.",
        " */",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "#define FONT_CJK_W %d" % CELL_W,
        "#define FONT_CJK_H %d" % CELL_H,
        "#define FONT_CJK_GLYPH_BYTES %d" % (CELL_H * (CELL_W // 8)),
        "#define FONT_CJK_URO_FIRST 0x%04Xu" % URO_FIRST,
        "#define FONT_CJK_URO_COUNT %d" % URO_COUNT,
        "#define FONT_CJK_EXTRA_COUNT %d" % len(extras),
        "",
        "static const uint8_t font_cjk_uro[FONT_CJK_URO_COUNT][FONT_CJK_GLYPH_BYTES] = {",
    ]
    for cp in range(URO_FIRST, URO_LAST + 1):
        lines.append("    %s," % _fmt_glyph(render_glyph(font, chr(cp))))
    lines.append("};")
    lines.append("")
    lines.append("static const uint32_t font_cjk_extra_codes[FONT_CJK_EXTRA_COUNT] = {")
    row: list[str] = []
    for cp, _ in extras:
        row.append("0x%04Xu" % cp)
        if len(row) == 12:
            lines.append("    " + ", ".join(row) + ",")
            row = []
    if row:
        lines.append("    " + ", ".join(row) + ",")
    lines.append("};")
    lines.append("")
    lines.append("static const uint8_t font_cjk_extra_glyphs[FONT_CJK_EXTRA_COUNT][FONT_CJK_GLYPH_BYTES] = {")
    for _, glyph in extras:
        lines.append("    %s," % _fmt_glyph(glyph))
    lines.append("};")
    lines.append("")

    data = "\n".join(lines)
    with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(data)
    return URO_COUNT + len(extras), os.path.getsize(out_path)


def main(argv: list[str] | None = None) -> int:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description="generate the panel CJK font header")
    parser.add_argument("--font", help="path to a TTF/TTC CJK font (default: Noto Sans TC)")
    parser.add_argument("--out", default=os.path.join(root, "firmware", "src", "font_cjk.h"))
    args = parser.parse_args(argv)

    font_path = find_font(args.font)
    font = load_font(font_path)
    count, size = emit(font, args.out)
    print("%s -> %s (%d glyphs, %d bytes)" % (os.path.basename(font_path), args.out, count, size))
    return 0


if __name__ == "__main__":
    sys.exit(main())
