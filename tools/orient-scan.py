"""Find the screen orientation that looks right way up.

    python tools\\orient-scan.py

The firmware can flip the framebuffer on either axis in software (mode 0..3,
bit0 = left/right, bit1 = up/down). This walks all four, showing a lopsided test
card for a few seconds each, twice. The card has a yellow block in the top-left,
a big "ORIENT n", and a red bar along the bottom -- note which n has the yellow
block genuinely top-left and the text readable, then bake it in:

    setx DSH_PANEL_ORIENT 2        (then restart the bridge)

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


def payload(seq: int, orient: int, cal: bool) -> dict:
    return {
        "v": 1,
        "seq": seq,
        "st": "idle",
        "el": 0,
        "tc": 0,
        "tool": "",
        "proj": "ORIENT",
        "note": "",
        "acts": 0,
        "o": orient,
        "cal": 1 if cal else 0,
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

    print(f"{ROUNDS} rounds of 4 orientations, {HOLD_S:.0f}s each")
    print("correct = yellow block top-left, 'TOP' top-right, red bar at the bottom")

    seq = 0
    for rnd in range(ROUNDS):
        for orient in range(4):
            seq += 1
            link.send(payload(seq, orient, True))
            print(f"  round {rnd + 1}/{ROUNDS}  orient {orient}  "
                  f"(flip_x={orient & 1} flip_y={(orient >> 1) & 1})")
            time.sleep(HOLD_S)

    # Back to normal, orientation 0, so the board is not left in calibration.
    seq += 1
    link.send(payload(seq, 0, False))
    time.sleep(0.5)

    for event in link.poll():
        print("device:", event)
    link.close()
    print("done - which orient had the yellow block top-left? set DSH_PANEL_ORIENT to it")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
