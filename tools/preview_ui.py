"""Render a 1:1 mock of the panel UI to a PNG.

This is the design reference for firmware/src/ui.c: same 320x240 canvas, same
bitmap fonts, same palette.  Useful to iterate on the layout without flashing.

    python tools/preview_ui.py [state]
"""

from __future__ import annotations

import os
import sys

from PIL import Image, ImageDraw, ImageFont

W, H = 320, 240
FONT_DIR = os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")

PALETTE = {
    "idle": (0x1F, 0x3B, 0x2F),
    "working": (0x1E, 0x4E, 0x8C),
    "approval": (0xA8, 0x5C, 0x00),
    "done": (0x1B, 0x7A, 0x3A),
    "error": (0x8C, 0x1F, 0x1F),
    "offline": (0x30, 0x30, 0x30),
}

LABELS = {
    "idle": "IDLE",
    "working": "WORKING",
    "approval": "APPROVAL",
    "done": "DONE",
    "error": "ERROR",
    "offline": "NO LINK",
}


def load(name: str, px: int) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(os.path.join(FONT_DIR, name), px)


def centered(draw: ImageDraw.ImageDraw, y: int, text: str, font, fill) -> None:
    left, top, right, bottom = draw.textbbox((0, 0), text, font=font)
    draw.text(((W - (right - left)) / 2 - left, y - top), text, font=font, fill=fill)


def render(state: str, elapsed: int = 137, tool: str = "pwsh", tools: int = 7, files: int = 3) -> Image.Image:
    bg = PALETTE.get(state, PALETTE["idle"])
    img = Image.new("RGB", (W, H), bg)
    draw = ImageDraw.Draw(img)

    # subtle top band
    draw.rectangle([0, 0, W, 22], fill=tuple(max(0, c - 14) for c in bg))
    draw.text((8, 4), "ESP-32", font=load("consola.ttf", 13), fill=(215, 220, 225))

    if state == "offline":
        centered(draw, 96, "NO LINK", load("consolab.ttf", 27), (190, 190, 190))
        centered(draw, 150, "check USB cable", load("consola.ttf", 13), (150, 150, 150))
        return img

    centered(draw, 46, LABELS[state], load("consolab.ttf", 27), (255, 255, 255))

    mm, ss = divmod(elapsed, 60)
    timer = f"{mm:02d}:{ss:02d}"
    centered(draw, 96, timer, load("consolab.ttf", 27), (255, 255, 255, 230))

    line = f"{tool}" if tool else ("waiting for you" if state == "approval" else "")
    if line:
        centered(draw, 152, line, load("consola.ttf", 13), (235, 240, 245))

    draw.line([12, 196, W - 12, 196], fill=tuple(max(0, c - 25) for c in bg), width=1)
    draw.text((12, 206), f"{tools} tools   {files} files", font=load("consola.ttf", 13), fill=(210, 215, 220))
    draw.text((W - 74, 206), "* USB", font=load("consola.ttf", 13), fill=(160, 200, 160))
    return img


def main() -> int:
    state = sys.argv[1] if len(sys.argv) > 1 else "working"
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = os.path.join(root, ".tmp", f"ui-{state}.png")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    render(state).save(out)
    print(out)

    # contact sheet of every state
    states = ["idle", "working", "approval", "done", "error", "offline"]
    sheet = Image.new("RGB", (W * 2 + 12, H * 3 + 24), (18, 18, 18))
    for i, s in enumerate(states):
        tile = render(s, elapsed=(137 if s in ("working", "approval") else 42))
        sheet.paste(tile, ((i % 2) * (W + 12), (i // 2) * (H + 12)))
    sheet_path = os.path.join(root, ".tmp", "ui-sheet.png")
    sheet.save(sheet_path)
    print(sheet_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
