"""Colour wizard: the panel asks, you tap.

    python tools\\color-wizard.py

The screen shows "PLEASE CHOOSE RED" with six swatches (red, green, blue, cyan,
magenta, yellow). Tap whichever swatch looks red to you; the same for green and
blue. From the three picks the tool works out which channel permutation the panel
is applying, pushes the matching colour mode, and asks once more to verify.

Ends by printing the mode to bake into firmware/src/panel.h.

Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402

# Swatch intent, same order as s_choose_swatches in firmware/src/ui.c.
SWATCHES = [
    ("red", (255, 0, 0)),
    ("green", (0, 255, 0)),
    ("blue", (0, 0, 255)),
    ("cyan", (0, 255, 255)),
    ("magenta", (255, 0, 255)),
    ("yellow", (255, 255, 0)),
]
ASKED = ["red", "green", "blue"]

KEEPALIVE_S = 1.5
TAP_TIMEOUT_S = 60.0


class Panel:
    def __init__(self, link: SerialLink) -> None:
        self.link = link
        self.seq = 0

    def send(self, **extra) -> None:
        self.seq += 1
        body = {"v": 1, "seq": self.seq, "st": "idle", "proj": "COLOUR"}
        body.update(extra)
        self.link.send(body)

    def ask(self, which: int, mode: int) -> int | None:
        """Show the chooser for `which` and return the swatch index 1..6."""
        keep = {"cal": 6, "ch": which, "col": mode}
        self.send(**keep)
        last = time.time()
        deadline = last + TAP_TIMEOUT_S
        while time.time() < deadline:
            if time.time() - last >= KEEPALIVE_S:
                self.send(**keep)
                last = time.time()
            for event in self.link.poll():
                if event.get("ev") != "tap" or int(event.get("n", 0)) == 0:
                    continue
                idx = swatch_at(int(event.get("x", -1)), int(event.get("y", -1)))
                if idx is None:
                    continue
                return idx
            time.sleep(0.05)
        return None


def swatch_at(x: int, y: int) -> int | None:
    """Mirror of the CHOOSE_* geometry in ui.c."""
    if y < 44 or y > 210:
        return None
    col = 0 if x < 104 else (1 if x < 208 else 2)
    row = 0 if y < 116 else 1
    if x < 0:
        return None
    return row * 3 + col + 1


def interpret(pick: int) -> tuple[bool, bool]:
    """Which knobs are wrong, judged from "tap the swatch that looks red".

    pick 1 (red) says the panel agrees with us; 3 (blue) means the red channel
    and blue channel are swapped; 4 (cyan) means the picture is inverted; 6
    (yellow) means both.
    """
    return pick in (3, 6), pick in (4, 6)


def main() -> int:
    port = find_panel_port()
    print(f"panel: {port}")
    if not port:
        print("not found - is the board plugged in?")
        return 1

    link = SerialLink()
    if not link.ensure():
        print(f"cannot open: {link.last_error}")
        return 1

    panel = Panel(link)
    mode = 1  # bgr, not inverted: the firmware default

    picks: list[int | None] = []
    for which, name in enumerate(ASKED):
        print(f"  please choose {name.upper()} - tap it on the panel", end="", flush=True)
        pick = panel.ask(which, mode)
        picks.append(pick)
        print(f" -> swatch {pick}" if pick else " -> no tap, giving up")
        if pick is None:
            panel.send(cal=0)
            link.close()
            return 1

    print("\npicks:", ", ".join(f"{ASKED[i]}={SWATCHES[p - 1][0]}" for i, p in enumerate(picks)))

    swap, invert = interpret(picks[0])
    print(f"red picked swatch {picks[0]} ({SWATCHES[picks[0] - 1][0]}) => "
          f"swap={swap} invert={invert}")

    if swap:
        mode ^= 1
    if invert:
        mode ^= 2
    print(f"applying colour mode {mode} (bgr={mode & 1} inv={(mode >> 1) & 1})")

    print("  check: please choose RED again", end="", flush=True)
    check = panel.ask(0, mode)
    print(f" -> swatch {check}" if check else " -> no tap")

    panel.send(cal=0)
    time.sleep(0.3)
    link.close()

    if check == 1:
        print(f"\nconfirmed. bake PANEL_DEFAULT_COLOR = {mode}u into firmware/src/panel.h")
        return 0
    if check is None:
        print("\nno confirmation tap - rerun and tap more carefully")
        return 1
    print(f"\nnot confirmed (red again picked {check}). Rerun the wizard.")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
