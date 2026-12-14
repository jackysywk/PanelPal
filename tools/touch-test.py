"""Live touch test: put the panel in touch-test mode and print every tap.

    python tools\\touch-test.py [seconds]

The screen shows "TOUCH TEST" with a crosshair that follows your finger and the
mapped x/y. Taps are also printed here, so the PC side can confirm the same
numbers. Tap the MUTE box in the top-right once to check the hot corner works,
then tap elsewhere.

Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402

KEEPALIVE_S = 2.0


def payload(seq: int) -> dict:
    return {
        "v": 1,
        "seq": seq,
        "st": "idle",
        "el": 0,
        "tc": 0,
        "tool": "",
        "proj": "TOUCH",
        "note": "",
        "acts": 0,
        "cal": 3,
    }


def main() -> int:
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 60.0

    port = find_panel_port()
    print(f"panel: {port}")
    if not port:
        print("not found - is the board plugged in?")
        return 1

    link = SerialLink()
    if not link.ensure():
        print(f"cannot open: {link.last_error}")
        return 1

    print(f"touch test for {seconds:.0f}s - tap the screen, tap MUTE top-right too")

    seq = 0
    t0 = time.time()
    last_send = 0.0
    taps = 0
    idle_samples = 0
    while time.time() - t0 < seconds:
        now = time.time()
        if now - last_send >= KEEPALIVE_S:
            seq += 1
            link.send(payload(seq))
            last_send = now

        for event in link.poll():
            ev = event.get("ev")
            if ev == "tap":
                taps += 1
                print(f"  tap {taps}: x={event.get('x')} y={event.get('y')} "
                      f"raw=({event.get('rx')},{event.get('ry')}) "
                      f"st=0x{int(event.get('st', 0)):02X} n={event.get('n')}")
            elif ev == "tdiag":
                detail = str(event.get("d", ""))
                # Skip the idle samples: over a long window they are all-zero
                # noise, and only the ones with a live report matter.
                body = detail.split("raw=", 1)[-1]
                if body.strip("0"):
                    print(f"  raw: {detail}")
                else:
                    idle_samples += 1
            elif ev == "boot":
                print(f"  boot: touch={event.get('touch')}")
        time.sleep(0.1)

    # Back to the normal status screen.
    seq += 1
    link.send({**payload(seq), "cal": 0})
    time.sleep(0.3)
    link.close()
    print(f"done - {taps} taps seen, {idle_samples} idle samples skipped")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
