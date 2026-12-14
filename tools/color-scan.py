"""Find the colour space the panel actually wants.

    python tools\\color-scan.py

The ILI9341 does not tell you whether the module is wired for RGB or BGR, nor
whether the glass needs inverting; get either wrong and reds come out blue or
the whole screen looks like a photo negative. The firmware can flip both knobs
(mode 0..3, bit0 = BGR element order, bit1 = invert). This walks all four,
showing six labelled patches -- RED, GREEN, BLUE, WHITE, GRAY, BLACK -- for a
few seconds each, twice.

The correct mode is the one where the patch above "RED" is actually red and
"WHITE" is white. Bake it in with PANEL_DEFAULT_COLOR in firmware/src/panel.h
(or override per run with DSH_PANEL_COLOR=<n>).

Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402

HOLD_S = 6.0
ROUNDS = 2


def payload(seq: int, col: int, cal: int) -> dict:
    return {
        "v": 1,
        "seq": seq,
        "st": "idle",
        "el": 0,
        "tc": 0,
        "tool": "",
        "proj": "COLOUR",
        "note": "",
        "acts": 0,
        "col": col,
        "cal": cal,
    }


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

    print(f"{ROUNDS} rounds of 4 colour modes, {HOLD_S:.0f}s each")
    print("correct = the patch above RED is red, WHITE is white, GREEN is green")

    seq = 0
    for rnd in range(ROUNDS):
        for mode in range(4):
            seq += 1
            link.send(payload(seq, mode, 2))
            print(f"  round {rnd + 1}/{ROUNDS}  mode {mode}  "
                  f"(bgr={mode & 1} inv={(mode >> 1) & 1})")
            time.sleep(HOLD_S)

    # Leave it back on the good mode so the board is usable straight away.
    seq += 1
    link.send(payload(seq, 1, 0))
    time.sleep(0.5)

    for event in link.poll():
        print("device:", event)
    link.close()
    print("done - which mode had a red RED patch? set PANEL_DEFAULT_COLOR to it")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
