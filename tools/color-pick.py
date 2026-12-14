"""Hold the six-patch colour card on the panel while you look at it.

    python tools\\color-pick.py [seconds]

Shows RED, GREEN, BLUE, YELLOW, CYAN, MAGENTA as labelled patches, all at once,
so you can read off which labels do not match what the panel paints. Keeps the
screen up (and the link alive) until the time runs out or Ctrl+C.

Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402

KEEPALIVE_S = 2.0


def main() -> int:
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 300.0

    port = find_panel_port()
    print(f"panel: {port}")
    if not port:
        print("not found - is the board plugged in?")
        return 1

    link = SerialLink()
    if not link.ensure():
        print(f"cannot open: {link.last_error}")
        return 1

    print(f"holding the colour card for {seconds:.0f}s")
    print("RED GREEN BLUE / YELLOW CYAN MAGENTA - which labels are wrong?")

    seq = 0
    t0 = time.time()
    last_send = 0.0
    try:
        while time.time() - t0 < seconds:
            if time.time() - last_send >= KEEPALIVE_S:
                seq += 1
                link.send({"v": 1, "seq": seq, "st": "idle", "proj": "COLOUR", "cal": 5})
                last_send = time.time()
            for event in link.poll():
                if event.get("ev") == "tap":
                    print(f"  tap x={event.get('x')} y={event.get('y')}")
            time.sleep(0.1)
    finally:
        seq += 1
        link.send({"v": 1, "seq": seq, "st": "idle", "proj": "COLOUR", "cal": 0})
        time.sleep(0.3)
        link.close()
    print("done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
