"""Sample the touch controller while the finger is down.

    python tools\\touch-diag.py [samples]

Hold a finger on the screen while this runs (~1.2 s of samples). Prints the raw
GT911 status byte, the point count, and the raw x/y so we can tell a bad read
from a bad mapping. Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402


def main() -> int:
    samples = int(sys.argv[1]) if len(sys.argv) > 1 else 10

    port = find_panel_port()
    print(f"panel: {port}")
    if not port:
        print("not found - is the board plugged in?")
        return 1

    link = SerialLink()
    if not link.ensure():
        print(f"cannot open: {link.last_error}")
        return 1

    print(f"sampling {samples} times - touch and HOLD the screen now")
    link.send({"v": 1, "seq": 1, "st": "idle", "proj": "DIAG", "diag": samples})

    deadline = time.time() + 2.0 + samples * 0.2
    got = 0
    while time.time() < deadline and got < samples:
        for event in link.poll():
            ev = event.get("ev")
            if ev == "tdiag":
                got += 1
                print(f"  {got:2d}: {event.get('d')}")
            elif ev == "tap":
                print(f"  tap: x={event.get('x')} y={event.get('y')} "
                      f"raw=({event.get('rx')},{event.get('ry')}) "
                      f"st=0x{int(event.get('st', 0)):02X} n={event.get('n')}")
        time.sleep(0.05)

    link.close()
    if got == 0:
        print("no tdiag events - firmware without diagnostics, or device busy")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
