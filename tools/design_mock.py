"""Design mocks for the panel UI.

Everything here is drawn with *aliased* primitives on a 320x240 canvas, using
the same two bitmap-font sizes the firmware has (8x16 and 16x32), so a mock and
the real panel cannot drift apart by accident.  The primitives are the ones
firmware/src/ui.c will grow: rect, rounded-rect, circle, thick line, text.

    python tools/design_mock.py            # writes docs/design/*.png

Output is ASCII only, on purpose: the firmware has no CJK font yet.
"""

from __future__ import annotations

import math
import os

from PIL import Image, ImageDraw, ImageFont

try:  # the firmware's own CJK bitmap cells, so this mock cannot drift from it
    import gen_cjk_font
except Exception:  # pragma: no cover - mock-only convenience
    gen_cjk_font = None

W, H = 320, 240
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "docs", "design")
FONT_DIR = os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")

# ---------------------------------------------------------------------------
# palette
# ---------------------------------------------------------------------------

INK = (24, 24, 28)
CREAM = (246, 242, 232)
CREAM_SH = (214, 208, 196)

STATES = {
    "idle": {"bg": (32, 34, 39), "strip": (24, 26, 30), "acc": (139, 147, 161), "label": "IDLE"},
    "working": {"bg": (18, 42, 68), "strip": (13, 32, 53), "acc": (79, 163, 247), "label": "WORKING"},
    "approval": {"bg": (58, 37, 8), "strip": (44, 28, 6), "acc": (245, 165, 36), "label": "APPROVAL"},
    "question": {"bg": (40, 22, 64), "strip": (28, 10, 52), "acc": (199, 146, 255), "label": "QUESTION"},
    "done": {"bg": (17, 52, 33), "strip": (12, 40, 25), "acc": (61, 220, 132), "label": "DONE"},
    "error": {"bg": (58, 20, 20), "strip": (44, 15, 15), "acc": (255, 92, 92), "label": "ERROR"},
    "offline": {"bg": (28, 28, 32), "strip": (22, 22, 25), "acc": (120, 120, 128), "label": "NO LINK"},
}

_font_cache: dict[tuple[bool, int], ImageFont.FreeTypeFont] = {}


def font(bold: bool, px: int) -> ImageFont.FreeTypeFont:
    key = (bold, px)
    if key not in _font_cache:
        name = "consolab.ttf" if bold else "consola.ttf"
        _font_cache[key] = ImageFont.truetype(os.path.join(FONT_DIR, name), px)
    return _font_cache[key]


# ---------------------------------------------------------------------------
# firmware-shaped primitives (no anti-aliasing anywhere)
# ---------------------------------------------------------------------------


def rect(d: ImageDraw.ImageDraw, x: int, y: int, w: int, h: int, c) -> None:
    if w > 0 and h > 0:
        d.rectangle([x, y, x + w - 1, y + h - 1], fill=c)


def _row_inset(row: int, h: int, r: int) -> int:
    """Horizontal inset of a rounded rect at `row` -- the C loop does the same."""
    if r <= 0:
        return 0
    if row < r:
        dy = r - row - 0.5
    elif row >= h - r:
        dy = row - (h - r) + 0.5
    else:
        return 0
    inner = math.isqrt(max(0, int(r * r - dy * dy)))
    return r - inner


def rrect(d: ImageDraw.ImageDraw, x: int, y: int, w: int, h: int, r: int, c) -> None:
    r = max(0, min(r, w // 2, h // 2))
    for row in range(h):
        inset = _row_inset(row, h, r)
        rect(d, x + inset, y + row, w - 2 * inset, 1, c)


def rrect_frame(d, x, y, w, h, r, c, thickness=2) -> None:
    """Outline only, drawn as a big rounded rect minus a smaller one."""
    rrect(d, x, y, w, h, r, c)
    rrect(d, x + thickness, y + thickness, w - 2 * thickness, h - 2 * thickness,
          max(0, r - thickness), (0, 0, 0))
    # the caller's background shows through the hole; we punch it with a mask
    # trick instead: re-fill is done by `frame` below.


def frame(d, x, y, w, h, r, color, bg, thickness=2) -> None:
    rrect(d, x, y, w, h, r, color)
    rrect(d, x + thickness, y + thickness, w - 2 * thickness, h - 2 * thickness,
          max(0, r - thickness), bg)


def circle(d: ImageDraw.ImageDraw, cx: int, cy: int, r: int, c) -> None:
    if r > 0:
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=c)


def line(d: ImageDraw.ImageDraw, x0: int, y0: int, x1: int, y1: int, t: int, c) -> None:
    """Thick line from square stamps -- the firmware's Bresenham equivalent."""
    steps = max(abs(x1 - x0), abs(y1 - y0), 1)
    half = max(0, t // 2)
    for i in range(steps + 1):
        x = round(x0 + (x1 - x0) * i / steps)
        y = round(y0 + (y1 - y0) * i / steps)
        rect(d, x - half, y - half, t, t, c)


def text(d, x: int, y: int, s: str, c, big: bool = False) -> None:
    d.text((x, y if big else y - 1), s, font=font(big, 28 if big else 13), fill=c)


def text_w(s: str, big: bool = False) -> int:
    return len(s) * (17 if big else 8)


def text_center(d, y: int, s: str, c, big: bool = False) -> None:
    text(d, (W - text_w(s, big)) // 2, y, s, c, big)


def cjk_cell(d, x: int, y: int, ch: str, c) -> int:
    """Draw one 16x16 CJK cell from the firmware's own bitmap data."""
    glyph = gen_cjk_font.mock_glyph(ch) if gen_cjk_font is not None else None
    if glyph is None:
        text(d, x, y, "?", c)
        return 8
    for row in range(16):
        hi = glyph[row * 2]
        lo = glyph[row * 2 + 1]
        for bit in range(8):
            if hi & (0x80 >> bit):
                rect(d, x + bit, y + row, 1, 1, c)
            if lo & (0x80 >> bit):
                rect(d, x + 8 + bit, y + row, 1, 1, c)
    return 16


def text_mixed(d, x: int, y: int, s: str, c) -> None:
    """ASCII via the 8x16 stand-in, CJK via the exact firmware bitmap cells."""
    for ch in s:
        if ord(ch) < 0x80:
            # One character at a time keeps the 8 px advance the firmware uses.
            text(d, x, y, ch, c)
            x += 8
        else:
            x += cjk_cell(d, x, y, ch, c)


def mixed_w(s: str) -> int:
    return sum(8 if ord(ch) < 0x80 else 16 for ch in s)


def wrap_text(s: str, cols: int, max_lines: int) -> list[str]:
    """Word-wrap like ui.c's draw_wrapped: break on spaces, clip after max_lines."""
    lines: list[str] = []
    rest = s
    while rest and len(lines) < max_lines:
        if len(rest) <= cols or len(lines) == max_lines - 1:
            lines.append(rest[:cols].rstrip())
            break
        cut = rest.rfind(" ", 0, cols + 1)
        if cut <= 0:
            cut = cols
        lines.append(rest[:cut].rstrip())
        rest = rest[cut:].lstrip()
    return [line for line in lines if line]


def ask_chunks(ask: str) -> list[str]:
    """Page split mirroring ui.c: 50 chars on page 1, 152 on every page after."""
    chunks: list[str] = []
    rest = ask
    capacity = 50
    while rest:
        if len(rest) <= capacity:
            chunks.append(rest)
            break
        cut = rest.rfind(" ", 0, capacity + 1)
        if cut <= 0:
            cut = capacity
        chunks.append(rest[:cut])
        rest = rest[cut:].lstrip()
        capacity = 152
    return chunks


# ---------------------------------------------------------------------------
# the mascot: one body, four moods, four candidate species
# ---------------------------------------------------------------------------

MOOD_EYES = {
    "idle": "sleep",
    "working": "focus",
    "approval": "wide",
    "done": "happy",
    "error": "cross",
    "offline": "sleep",
}


def _eyes(d, kind: str, cx: int, cy: int, s: int, mood: str) -> None:
    gap = max(6, int(s * 0.185))
    ew = max(4, int(s * 0.145))
    eh = max(6, int(s * 0.205))
    style = MOOD_EYES.get(mood, "focus")
    for sign in (-1, 1):
        ex = cx + sign * gap
        if style == "sleep":
            rrect(d, ex - ew // 2, cy - 1, ew, max(3, eh // 3), max(1, eh // 6), INK)
        elif style == "focus":
            rrect(d, ex - ew // 2, cy - eh // 2, ew, eh, ew // 2, INK)
        elif style == "wide":
            rrect(d, ex - ew // 2 - 1, cy - eh // 2 - 2, ew + 2, eh + 3,
                  (ew + 2) // 2, INK)
            rect(d, ex - 1, cy - eh // 2 - 1, 3, 3, CREAM)  # catch-light
        elif style == "happy":
            line(d, ex - ew // 2 - 1, cy + 2, ex, cy - eh // 4, 3, INK)
            line(d, ex, cy - eh // 4, ex + ew // 2 + 1, cy + 2, 3, INK)
        elif style == "cross":
            line(d, ex - ew // 2, cy - eh // 3, ex + ew // 2, cy + eh // 3, 3, INK)
            line(d, ex + ew // 2, cy - eh // 3, ex - ew // 2, cy + eh // 3, 3, INK)


def _mouth(d, cx: int, cy: int, s: int, mood: str) -> None:
    w = max(8, int(s * 0.22))
    if mood in ("done",):
        rect(d, cx - w // 2, cy, w, 3, INK)
        rect(d, cx - w // 2 - 2, cy - 2, 3, 3, INK)
        rect(d, cx + w // 2 - 1, cy - 2, 3, 3, INK)
    elif mood == "approval":
        circle(d, cx, cy, max(3, int(s * 0.06)), INK)
        circle(d, cx, cy, max(1, int(s * 0.03)), CREAM)
    elif mood == "error":
        for i in range(4):
            rect(d, cx - w // 2 + i * (w // 4), cy + (2 if i % 2 else 0), w // 8 + 1, 3, INK)
    elif mood == "working":
        rect(d, cx - w // 3, cy, (2 * w) // 3, 3, INK)
    else:
        rect(d, cx - w // 4, cy, w // 2, 3, INK)


def mascot(d, kind: str, x: int, y: int, s: int, mood: str, acc,
           t: float = 0.0, bg=(0, 0, 0)) -> None:
    """Draw one mascot with its top-left at (x, y) inside an s*s box."""
    if kind == "barry":
        barry(d, x, y, s, mood, acc, t)
        return
    bob = int(round(1.6 * math.sin(t * 3.0))) if mood == "working" else 0
    cx = x + s // 2
    y += bob

    if kind == "box":
        bw, bh = int(s * 0.80), int(s * 0.62)
        bx, by = cx - bw // 2, y + int(s * 0.24)
        line(d, cx - 1, by - int(s * 0.14), cx - 1, by + 2, 3, INK)
        circle(d, cx, by - int(s * 0.16), max(2, int(s * 0.05)), acc)
        for sign in (-1, 1):
            rrect(d, cx + sign * int(s * 0.22) - int(s * 0.09), by + bh - 4,
                  int(s * 0.18), int(s * 0.09), 3, INK)
        rrect(d, bx, by, bw, bh, int(s * 0.17), INK)
        rrect(d, bx + 3, by + 3, bw - 6, bh - 6, int(s * 0.14), CREAM)
        rect(d, bx + 6, by + 5, bw - 12, 2, (255, 255, 255))
        _eyes(d, kind, cx, by + int(bh * 0.42), s, mood)
        _mouth(d, cx, by + int(bh * 0.68), s, mood)
        # arms
        aw = max(3, int(s * 0.05))
        for sign in (-1, 1):
            ax = bx + (0 if sign < 0 else bw) - aw // 2 * 1
            ay = by + int(bh * 0.55)
            if mood == "approval" and sign > 0:
                line(d, ax, ay, ax + sign * int(s * 0.10), ay - int(s * 0.16), aw + 2, INK)
                circle(d, ax + sign * int(s * 0.11), ay - int(s * 0.18), max(2, int(s * 0.035)), CREAM)
            else:
                rect(d, ax - aw // 2, ay, aw, int(s * 0.16), INK)
        return

    if kind == "ghost":
        bw, bh = int(s * 0.74), int(s * 0.64)
        bx, by = cx - bw // 2, y + int(s * 0.22)
        circle(d, cx, by + bw // 2, bw // 2, INK)
        rect(d, bx, by + bw // 2, bw, bh - bw // 2, INK)
        circle(d, cx, by + bw // 2, bw // 2 - 3, CREAM)
        rect(d, bx + 3, by + bw // 2, bw - 6, bh - bw // 2 - 3, CREAM)
        # scalloped hem
        for i in range(3):
            hx = bx + int(bw * (i + 0.5) / 3)
            circle(d, hx, by + bh - 1, int(bw / 7), bg)
        _eyes(d, kind, cx, by + int(bw * 0.46), s, mood)
        _mouth(d, cx, by + int(bw * 0.72), s, mood)
        return

    if kind == "cat":
        fine = s >= 60
        hw, hh = int(s * 0.80), int(s * 0.62)
        bx, by = cx - hw // 2, y + int(s * 0.27)
        for sign in (-1, 1):
            ex = cx + sign * int(hw * 0.30)
            d.polygon([(ex - int(s * 0.165), by + 12), (ex + int(s * 0.165), by + 12),
                       (ex, by - int(s * 0.225))], fill=INK)
            d.polygon([(ex - int(s * 0.095), by + 10), (ex + int(s * 0.095), by + 10),
                       (ex, by - int(s * 0.145))], fill=ACC_SOFT)
        rrect(d, bx, by, hw, hh, int(hh * 0.46), INK)
        rrect(d, bx + 3, by + 3, hw - 6, hh - 6, int(hh * 0.44), CREAM)
        _eyes(d, kind, cx, by + int(hh * 0.42), s, mood)
        # pink nose + "w" mouth
        ny = by + int(hh * 0.58)
        d.polygon([(cx - 3, ny), (cx + 3, ny), (cx, ny + 4)], fill=(224, 118, 132))
        if mood == "approval":
            circle(d, cx, ny + 13, max(3, int(s * 0.045)), INK)
            circle(d, cx, ny + 13, max(1, int(s * 0.018)), CREAM)
        elif mood == "error":
            for i in range(4):
                rect(d, cx - 10 + i * 5, ny + 10 + (2 if i % 2 else 0), 3, 3, INK)
        else:
            line(d, cx, ny + 4, cx - 4, ny + 9, 2, INK)
            line(d, cx, ny + 4, cx + 4, ny + 9, 2, INK)
        if fine:
            for sign in (-1, 1):
                for k in (-1, 0, 1):
                    yy = by + int(hh * 0.60) + k * 6
                    line(d, cx + sign * int(hw * 0.32), yy,
                         cx + sign * int(hw * 0.56), yy - 2, 2, (150, 146, 152))
        return

    # slime
    bw, bh = int(s * 0.92), int(s * 0.56)
    bx, by = cx - bw // 2, y + int(s * 0.32)
    d.ellipse([bx, by, bx + bw - 1, by + bh - 1], fill=INK)
    d.ellipse([bx + 3, by + 3, bx + bw - 4, by + bh - 4], fill=CREAM)
    circle(d, cx - int(bw * 0.26), by + int(bh * 0.62), max(3, int(s * 0.05)), (244, 176, 176))
    circle(d, cx + int(bw * 0.26), by + int(bh * 0.62), max(3, int(s * 0.05)), (244, 176, 176))
    _eyes(d, kind, cx, by + int(bh * 0.42), s, mood)
    _mouth(d, cx, by + int(bh * 0.66), s, mood)


ACC_SOFT = (232, 168, 176)

FUR = (216, 168, 106)       # sandy coat
FUR_D = (166, 122, 72)      # ear backs, shading
MUZZLE = (247, 234, 211)    # cream muzzle and chest
EAR_IN = (232, 190, 158)
DARK = (34, 24, 18)         # nose, eyes, mouth
TONGUE = (231, 126, 140)
COLLAR = (240, 122, 34)     # the orange collar from the photo

KINDS = [("barry", "BARRY  --  the dog"), ("box", "BOX  --  little robot"),
         ("ghost", "GHOST  --  soft"), ("cat", "CAT  --  familiar")]


def ear(d, ex: int, base: int, tipx: int, tipy: int, hb: int, ht: int, color) -> None:
    """One ear with a blunted, rounded tip -- Barry's were never sharp points."""
    d.polygon([(ex - hb, base), (ex + hb, base),
               (tipx + ht, tipy + ht), (tipx - ht, tipy + ht)], fill=color)
    circle(d, tipx, tipy + ht, ht, color)


def barry(d, x: int, y: int, s: int, mood: str, acc, t: float = 0.0) -> None:
    """Barry: sandy dog, big erect ears, cream muzzle, orange collar.

    Built from the reference photo -- the collar and the open, tongue-out grin
    are what make him recognisable at 46 px, so those survive every size.
    """
    bob = int(round(1.6 * math.sin(t * 3.0))) if mood == "working" else 0
    y += bob
    cx = x + s // 2
    hw, hh = int(s * 0.72), int(s * 0.58)
    bx, by = cx - hw // 2, y + int(s * 0.31)
    grey = mood == "offline"
    fur = (120, 120, 124) if grey else FUR
    fur_d = (92, 92, 96) if grey else FUR_D
    cream = (170, 170, 172) if grey else MUZZLE
    dark = (60, 60, 62) if grey else DARK

    # Ears first: the head covers their base.
    # Asymmetric on purpose -- his left ear (screen left) sat lower and angled
    # out, the right one stood up taller. Copies of that are what make a drawing
    # say "this dog" instead of "a dog".
    droop = mood in ("error", "offline")
    ear_in = EAR_IN if not grey else (110, 110, 114)
    for sign in (-1, 1):
        ex = cx + sign * int(hw * 0.34)
        base = by + int(s * 0.22)
        if droop:
            apex, tilt = base + int(s * 0.04), 0
        elif sign < 0:                       # his left: shorter, leaning out
            apex, tilt = y + int(s * 0.145), -int(s * 0.095)
        else:                                # his right: tall and upright
            apex, tilt = y + int(s * 0.010), int(s * 0.030)
        tipx = ex + tilt
        ear(d, ex, base, tipx, apex, int(s * 0.16), max(3, int(s * 0.045)), fur_d)
        ear(d, ex, base + int(s * 0.02), tipx + sign * int(s * 0.01),
            apex + int(s * 0.12), int(s * 0.09), max(2, int(s * 0.025)), ear_in)

    rrect(d, bx, by, hw, hh, int(hh * 0.42), fur)

    # muzzle: wide, pale, covering the lower half of the face
    mw, mh = int(hw * 0.70), int(hh * 0.40)
    mx, my = cx - mw // 2, by + int(hh * 0.40)
    rrect(d, mx, my, mw, mh, int(mh * 0.45), cream)

    # eyes
    gx, ey = int(hw * 0.26), by + int(hh * 0.33)
    er = max(2, int(s * 0.045))
    for sign in (-1, 1):
        ex = cx + sign * gx
        if mood == "done":
            line(d, ex - er - 1, ey + 1, ex, ey - er, 2, dark)
            line(d, ex, ey - er, ex + er + 1, ey + 1, 2, dark)
        elif mood == "error":
            line(d, ex - er, ey - er, ex + er, ey + er, 2, dark)
            line(d, ex + er, ey - er, ex - er, ey + er, 2, dark)
        elif mood in ("idle", "offline"):
            rect(d, ex - er, ey - 1, 2 * er + 1, max(2, er // 2), dark)
        else:
            circle(d, ex, ey, er, dark)
            if er >= 3:
                circle(d, ex - 1, ey - 1, max(1, er // 3), (255, 255, 255))

    # nose
    nw = max(4, int(s * 0.10))
    ny = my + int(mh * 0.08)
    rrect(d, cx - nw // 2, ny, nw, int(nw * 0.8), max(1, nw // 3), dark)

    # mouth: Barry's grin is the signature
    mouth_y = ny + int(nw * 0.8)
    if mood != "error":
        # His grin is the widest thing on his face -- it spans almost the whole
        # muzzle and the tongue hangs past the jaw. That is the expression the
        # photo is about, so it is drawn on every state and the eyes do the rest.
        mwid, mh2 = int(mw * 0.82), max(5, int(mh * 0.55))
        mx2 = cx - mwid // 2
        rrect(d, mx2, mouth_y, mwid, mh2, max(2, mh2 * 40 // 100), dark)
        if mh2 >= 6:
            tw, th = mwid - max(4, mwid // 6), max(4, mh2 * 72 // 100)
            rrect(d, cx - tw // 2 + max(1, mwid // 14), mouth_y + mh2 - th,
                  tw, th + max(1, mh2 // 5), max(1, th // 2),
                  (200, 200, 204) if grey else TONGUE)
    else:
        rect(d, cx - 5, mouth_y + 1, 11, 2, dark)

    # collar: bottom edge of the head, the way it sits in the photo
    coll_h = max(4, int(hh * 0.16))
    cy2 = by + hh - coll_h
    rrect(d, bx + 1, cy2, hw - 2, coll_h, 3, (110, 110, 114) if grey else COLLAR)
    if coll_h >= 6 and not grey:
        rect(d, bx + 4, cy2 + 1, hw - 8, 1, (255, 168, 96))

    # the printed bandana that hung from the collar (only when big enough to read)
    if s >= 70:
        bw2 = int(hw * 0.21)
        btop = cy2 + coll_h
        band = (176, 176, 180) if grey else (246, 244, 238)
        d.polygon([(cx - bw2, btop), (cx + bw2, btop),
                   (cx, btop + int(s * 0.10))], fill=band)
        if not grey:
            circle(d, cx - bw2 // 2, btop + int(s * 0.03), max(1, int(s * 0.014)),
                   (198, 72, 60))
            circle(d, cx + bw2 // 3, btop + int(s * 0.045), max(1, int(s * 0.011)),
                   (58, 96, 168))


# ---------------------------------------------------------------------------
# chrome
# ---------------------------------------------------------------------------


def top_bar(d, st: dict, sessions: int, muted: bool, back: bool = False,
            title: str = "DSH") -> None:
    rect(d, 0, 0, W, 24, st["strip"])
    rect(d, 0, 23, W, 1, (0, 0, 0))
    x = 8
    if back:
        # "<" back chevron, 22x22 tap target
        line(d, x + 9, 7, x + 3, 12, 3, (232, 236, 240))
        line(d, x + 3, 12, x + 9, 17, 3, (232, 236, 240))
        x += 18
    text(d, x, 4, title, (232, 236, 240))
    if sessions > 1 and not back:
        text(d, x + 40, 4, f"{sessions} SESSIONS", st["acc"])


def button(d, x: int, y: int, w: int, h: int, label: str, icon: str,
           fill, edge, txt, pressed: bool = False) -> None:
    """Rounded, outlined, with a top light edge -- reads as a physical key."""
    if pressed:
        y += 3
        fill = tuple(max(0, c - 40) for c in fill)
        h -= 3
    rect(d, x + 2, y + 3, w, h, (0, 0, 0))            # drop shadow
    rrect(d, x, y, w, h, 12, edge)
    rrect(d, x + 2, y + 2, w - 4, h - 4, 10, fill)
    rect(d, x + 6, y + 3, w - 12, 2, (255, 255, 255))  # gloss
    icx = x + 20
    icy = y + h // 2
    if icon == "check":
        line(d, icx - 8, icy, icx - 2, icy + 7, 4, txt)
        line(d, icx - 2, icy + 7, icx + 9, icy - 8, 4, txt)
    elif icon == "cross":
        line(d, icx - 8, icy - 8, icx + 8, icy + 8, 4, txt)
        line(d, icx + 8, icy - 8, icx - 8, icy + 8, 4, txt)
    elif icon == "back":
        line(d, icx + 5, icy - 8, icx - 3, icy, 4, txt)
        line(d, icx - 3, icy, icx + 5, icy + 8, 4, txt)
    elif icon in ("speaker", "speaker_muted"):
        rect(d, icx - 9, icy - 3, 4, 7, txt)
        d.polygon([(icx - 5, icy - 4), (icx + 2, icy - 9), (icx + 2, icy + 9),
                   (icx - 5, icy + 4)], fill=txt)
        if icon == "speaker_muted":
            line(d, icx - 2, icy - 9, icx + 10, icy + 9, 3, (255, 120, 120))
    tx = x + 34 + max(0, (w - 34 - text_w(label)) // 2)
    text(d, tx, y + h // 2 - 8, label, txt)


# ---------------------------------------------------------------------------
# screens
# ---------------------------------------------------------------------------


# A long approval text that needs a second page (same shape the plugin sends).
LONG_ASK = ("pwsh: esptool -p COM6 -b 921600 write-flash 0x0 backup/hiit_box3-16MB.bin "
            "--flash-mode dio --flash-size 16MB --verify")

# What the plugin sends for a real ask_user_question call (the stock-analysis
# example): question and header lines, then every option label, no descriptions.
QUESTION_TEXT = (
    "1/2 市場範圍: 你想分析今日（2026-12-14）哪個股市？\n"
    "- 港股（恒指/科指）\n"
    "- 台股（加權指數）\n"
    "- A 股（上證/深證/創業板）\n"
    "- 美股（道指/納指/標普）\n"
    "- 全市場綜合\n"
    "2/2 分析重點: 希望重點看什麼？\n"
    "- 大盤指數與資金面\n"
    "- 板塊與領漲領跌\n"
    "- 個股亮點與消息\n"
    "- 操作策略與展望")

# Question text geometry, mirroring firmware/src/ui.c (UI_Q_*).
Q_X0, Q_W0 = 112, 200
Q_X1, Q_W1 = 12, 296
Q_Y, Q_LINE_H, Q_LINES = 62, 20, 4


def _q_line_start(s: str, i: int) -> int:
    while i < len(s) and s[i] in " \t\n":
        i += 1
    return i


def _q_line_len(s: str, i: int, max_w: int) -> int:
    start = i
    w = 0
    while i < len(s) and s[i] != "\n":
        cw = 8 if ord(s[i]) < 0x80 else 16
        if w + cw > max_w:
            break
        w += cw
        i += 1
    if i == start and i < len(s) and s[i] != "\n":
        return start + 1
    if i < len(s) and s[i] != "\n" and ord(s[i]) < 0x80 and s[i] not in " \t":
        j = i
        while j > start and s[j - 1] not in " \t\n":
            j -= 1
        if j > start:
            i = j
    return i


def _q_page_offset(s: str, page: int) -> int:
    i = 0
    width = Q_W0
    for _ in range(page):
        for _ in range(Q_LINES):
            i = _q_line_start(s, i)
            if i >= len(s):
                break
            i = _q_line_len(s, i, width)
        width = Q_W1
    return _q_line_start(s, i)


def question_pages(s: str) -> int:
    if not s:
        return 0
    i = 0
    pages = 0
    width = Q_W0
    while pages < 9:
        i = _q_line_start(s, i)
        if i >= len(s):
            break
        pages += 1
        for _ in range(Q_LINES):
            i = _q_line_start(s, i)
            if i >= len(s):
                break
            i = _q_line_len(s, i, width)
        width = Q_W1
    return pages


def draw_question(d, s: str, page: int = 0) -> None:
    pages = question_pages(s)
    if pages == 0:
        return
    page = min(page, pages - 1)
    width = Q_W0 if page == 0 else Q_W1
    x = Q_X0 if page == 0 else Q_X1
    i = _q_page_offset(s, page)
    for line in range(Q_LINES):
        i = _q_line_start(s, i)
        if i >= len(s):
            break
        end = _q_line_len(s, i, width)
        chunk = s[i:end].rstrip(" \t")
        if chunk:
            text_mixed(d, x, Q_Y + line * Q_LINE_H, chunk, (238, 242, 246))
        i = end
    if pages > 1:
        hint = f"{page + 1}/{pages}  tap for more"
        text(d, W - 12 - text_w(hint), 150, hint, (150, 158, 168))
    text(d, 12, 150, "answer on PC", (150, 158, 168))


def state_screen(state: str, kind: str = "barry", elapsed: int = 137,
                 tool: str = "pwsh", tools: int = 7, files: int = 3,
                 sessions: int = 1, muted: bool = False, t: float = 0.0,
                 proj: str = "ESP-32", idx: int = 1, ask: str = "",
                 ask_page: int = 0, question: str = "",
                 q_page: int = 0) -> Image.Image:
    st = STATES[state]
    img = Image.new("RGB", (W, H), st["bg"])
    d = ImageDraw.Draw(img)
    top_bar(d, st, sessions, muted, back=False, title=proj)
    if sessions > 1:
        pos = f"{idx}/{sessions}"
        text(d, W - 16 - text_w(pos), 4, pos, (170, 176, 184))

    chunks = ask_chunks(ask) if ask else []
    full_width = (state == "approval" and ask_page > 0 and len(chunks) > 1) \
        or (state == "question" and bool(question) and q_page > 0)

    # ---- mascot, left column (page 2+ of a long approval text drops him)
    if not full_width:
        mascot(d, kind, 14, 34, 88, state, st["acc"], t, st["bg"])

    # ---- right column: state, task, timer
    rx = 12 if full_width else 112
    label = st["label"]
    text(d, rx, 30, label, st["acc"] if state != "idle" else (200, 205, 212), True)

    if state == "offline":
        text(d, rx, 76, "no USB link", (170, 170, 178))
        text(d, rx, 96, "plug the cable", (140, 140, 148))
    elif state == "idle":
        text(d, rx, 76, "no active turn", (186, 192, 200))
        # Only promise a list when there is one (same rule as ui.c).
        if sessions >= 2:
            text(d, rx, 96, "BACK for the list", (150, 156, 164))
    elif state == "approval" and ask:
        # Two 25-column lines beside the mascot: what ALLOW would let through.
        if full_width:
            chunk = chunks[min(ask_page, len(chunks) - 1)]
            for i, line in enumerate(wrap_text(chunk, 38, 4)):
                text(d, 12, 70 + i * 20, line, (238, 242, 246))
        else:
            for i, line in enumerate(wrap_text(ask, 25, 2)):
                text(d, rx, 70 + i * 20, line, (238, 242, 246))
            if tool and not ask.startswith(tool):
                text(d, rx, 116, tool, (150, 158, 168))
        if len(chunks) > 1:
            hint = f"{min(ask_page, len(chunks) - 1) + 1}/{len(chunks)}  tap for more"
            text(d, W - 12 - text_w(hint), 150, hint, (150, 158, 168))
    elif state == "question" and question:
        draw_question(d, question, q_page)
    else:
        title = tool if tool else (
            "waiting for you" if state == "approval"
            else "question on PC" if state == "question" else "-")
        text(d, rx, 72, title[:22], (238, 242, 246))
        mm, ss = divmod(elapsed, 60)
        text(d, rx, 92, f"{mm:02d}:{ss:02d}  {tools} tools", (198, 206, 214))
        text(d, rx, 112, f"{files} files changed", (150, 158, 168))

    # ---- bottom row: left is always "back", right is always sound
    mut = "speaker_muted" if muted else "speaker"
    mut_fill = (140, 40, 40) if muted else (46, 50, 58)
    mut_edge = (250, 120, 120) if muted else (120, 128, 140)
    if state == "approval":
        button(d, 8, 168, 116, 56, "ALLOW", "check",
               (30, 130, 78), (86, 235, 160), (255, 255, 255))
        button(d, 132, 168, 96, 56, "DENY", "cross",
               (140, 40, 40), (250, 120, 120), (255, 255, 255))
        button(d, 236, 168, 76, 56, "MUTE", mut, mut_fill, mut_edge, (255, 255, 255))
    else:
        if sessions >= 2:
            button(d, 14, 176, 96, 48, "BACK", "back",
                   (46, 50, 58), (120, 128, 140), (232, 238, 244))
        if state in ("done", "error"):
            button(d, 118, 176, 84, 48, "OK", "check",
                   (28, 108, 66) if state == "done" else (108, 36, 36),
                   (86, 235, 160) if state == "done" else (250, 120, 120),
                   (255, 255, 255))
        button(d, 210, 176, 96, 48, "MUTE", mut, mut_fill, mut_edge, (255, 255, 255))

    return img


def sessions_screen(kind: str = "barry", muted: bool = False) -> Image.Image:
    st = STATES["idle"]
    img = Image.new("RGB", (W, H), st["bg"])
    d = ImageDraw.Draw(img)
    top_bar(d, st, 4, muted)

    rows = [
        ("approval", "ESP-32", "run_code", "02:13", True),
        ("working", "web-app", "pwsh", "00:47", False),
        ("done", "docs", "-", "12:05", False),
    ]
    y = 30
    for state, proj, tool, tm, sel in rows:
        s2 = STATES[state]
        if sel:
            rrect(d, 6, y, W - 12, 54, 12, (46, 50, 58))
            frame(d, 6, y, W - 12, 54, 12, s2["acc"], (46, 50, 58), 1)
        mascot(d, kind, 12, y + 4, 46, state, s2["acc"], 0.0, st["bg"])
        text(d, 66, y + 9, proj, (238, 242, 246))
        text(d, 66, y + 29, tool, (150, 158, 168))
        text(d, W - 16 - text_w(s2["label"]), y + 9, s2["label"], s2["acc"])
        text(d, W - 16 - text_w(tm), y + 29, tm, (176, 184, 192))
        y += 58

    rect(d, 0, H - 26, W, 26, st["strip"])
    text(d, 8, H - 21, "tap a row to open", (150, 158, 168))
    for i in range(2):
        px = W - 40 + i * 14
        circle(d, px, H - 13, 4 if i == 0 else 3, st["acc"] if i == 0 else (70, 74, 82))
    return img


def poster_screen(kind: str = "barry", state: str = "approval") -> Image.Image:
    st = STATES[state]
    img = Image.new("RGB", (W, H), st["bg"])
    d = ImageDraw.Draw(img)
    rect(d, 0, 0, W, 3, st["acc"])
    mascot(d, kind, 110, 16, 100, state, st["acc"], 0.0, st["bg"])
    text_center(d, 128, st["label"], st["acc"], True)
    text_center(d, 164, "run_code wants to run", (230, 234, 240))
    button(d, 24, 188, 130, 44, "YES", "check", (30, 130, 78), (86, 235, 160), (255, 255, 255))
    button(d, 166, 188, 130, 44, "NO", "cross", (140, 40, 40), (250, 120, 120), (255, 255, 255))
    return img


# ---------------------------------------------------------------------------
# sheets
# ---------------------------------------------------------------------------


def sheet(path: str, tiles: list[tuple[Image.Image, str]], cols: int,
          pad: int = 10, label_h: int = 18) -> None:
    tw, th = tiles[0][0].size
    rows = (len(tiles) + cols - 1) // cols
    img = Image.new("RGB", (cols * (tw + pad) + pad,
                            rows * (th + pad + label_h) + pad), (14, 14, 16))
    d = ImageDraw.Draw(img)
    for i, (tile, caption) in enumerate(tiles):
        x = pad + (i % cols) * (tw + pad)
        y = pad + (i // cols) * (th + pad + label_h)
        img.paste(tile, (x, y))
        text(d, x + 2, y + th + 3, caption, (170, 176, 184))
    img.save(path)


def main() -> int:
    os.makedirs(OUT_DIR, exist_ok=True)

    # 1) mascot candidates x three moods
    moods = ["working", "approval", "done"]
    tiles = []
    for key, name in KINDS:
        for mood in moods:
            st = STATES[mood]
            tile = Image.new("RGB", (150, 150), st["bg"])
            d = ImageDraw.Draw(tile)
            mascot(d, key, 25, 18, 100, mood, st["acc"], 0.3, st["bg"])
            text(d, 6, 130, mood.upper(), st["acc"])
            tiles.append((tile, f"{name.split('  ')[0].lower()} / {mood}"))
    sheet(os.path.join(OUT_DIR, "mascots.png"), tiles, cols=3, pad=8)

    # 1b) the mascot in every state it can be in
    cat_tiles = []
    for state, st in STATES.items():
        tile = Image.new("RGB", (150, 150), st["bg"])
        d = ImageDraw.Draw(tile)
        mascot(d, "barry", 25, 16, 100, state, st["acc"], 0.0, st["bg"])
        text(d, 6, 132, st["label"], st["acc"])
        cat_tiles.append((tile, f"barry / {state}"))
    sheet(os.path.join(OUT_DIR, "barry-moods.png"), cat_tiles, cols=3, pad=8)

    # 2) layout candidates
    lay = [
        (state_screen("working", sessions=2, t=0.2), "A working"),
        (state_screen("approval", sessions=2), "A approval (no ask)"),
        (state_screen("approval", sessions=2, tool="pwsh", elapsed=133,
                      ask="pwsh: python tools/restore-flash.cmd"), "A approval + ask"),
        (state_screen("question", question=QUESTION_TEXT), "A question page 1"),
        (state_screen("done", sessions=1), "A done"),
        (state_screen("idle", sessions=1), "A idle"),
        (sessions_screen(), "B sessions"),
        (poster_screen(), "C poster"),
    ]
    sheet(os.path.join(OUT_DIR, "layouts.png"), lay, cols=2, pad=10)

    # 3) individual, for close inspection
    for name, img in [
        ("a-working", state_screen("working", sessions=2, t=0.2)),
        ("a-approval", state_screen("approval", sessions=2)),
        ("a-approval-ask", state_screen("approval", sessions=2, tool="pwsh", elapsed=133,
                                        ask="pwsh: python tools/restore-flash.cmd")),
        ("a-approval-ask2", state_screen("approval", sessions=2, tool="pwsh", elapsed=133,
                                         ask=LONG_ASK, ask_page=1)),
        ("a-question", state_screen("question", question=QUESTION_TEXT)),
        ("a-question2", state_screen("question", question=QUESTION_TEXT, q_page=1)),
        ("a-done", state_screen("done")),
        ("a-error", state_screen("error", elapsed=63, tools=2)),
        ("a-offline", state_screen("offline")),
        ("b-sessions", sessions_screen()),
        ("c-poster", poster_screen()),
    ]:
        img.save(os.path.join(OUT_DIR, f"{name}.png"))

    for f in sorted(os.listdir(OUT_DIR)):
        print(os.path.join(OUT_DIR, f))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
