"""Play every cue on the panel so you can check the speaker.

    .venv\\Scripts\\python.exe tools\\beep-test.py

Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402

CUES = [
    ("working", "silent (no sound expected)"),
    ("done", "ding-dong: high blip, pause, higher blip"),
    ("approval", "three short urgent blips"),
    ("error", "two low buzzes"),
    ("idle", "back to idle (silent)"),
]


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

    seq = 0
    for state, description in CUES:
        seq += 1
        link.send(
            {
                "v": 1,
                "seq": seq,
                "st": state,
                "el": 0,
                "tc": 0,
                "tool": "",
                "proj": "TEST",
                "note": "",
                "acts": 0,
            }
        )
        print(f"  {state:<9} {description}")
        time.sleep(2.0)

    time.sleep(1.0)
    for event in link.poll():
        print("device:", event)
    link.close()
    print("done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
