"""DSH -> ESP32-S3-BOX-3 status panel bridge.

Runs as an ordinary user process.  It never writes to DSH's files: it only
reads the session log and writes to the serial port.

Examples:
    python bridge/main.py                 # normal operation
    python bridge/main.py --no-serial -v  # watch state only, no board needed
    python bridge/main.py --port COM6 -v
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from session_watch import SessionWatcher  # noqa: E402
from serial_link import SerialLink  # noqa: E402
from state import PanelState  # noqa: E402

HEARTBEAT_SECONDS = 1.0
LOOP_SECONDS = 0.1


def log(message: str) -> None:
    stamp = time.strftime("%H:%M:%S")
    print(f"[{stamp}] {message}", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="DSH status panel bridge")
    parser.add_argument("--port", help="serial port (default: auto-detect VID 303A)")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--no-serial", action="store_true", help="watch state only")
    parser.add_argument("--once", action="store_true", help="print state changes and exit never")
    parser.add_argument("-v", "--verbose", action="store_true")
    parser.add_argument(
        "--pause-file",
        default=os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), ".bridge-pause"),
    )
    args = parser.parse_args()

    watcher = SessionWatcher()
    panel = PanelState()
    link = None if args.no_serial else SerialLink(args.port, args.baud)

    log(f"watching {os.path.join(os.path.expanduser('~'), '.dsh', 'sessions')}")
    log("serial: disabled" if link is None else "serial: auto-detect ESP32-S3")

    last_push = 0.0
    last_stamp = 0.0
    paused = False

    try:
        while True:
            now = time.time()

            path, events = watcher.poll()
            for event in events:
                panel.on_event(event)
                if args.verbose:
                    etype = event.get("type")
                    data = event.get("data") or {}
                    extra = ""
                    if etype == "tool/call":
                        extra = f" tool={data.get('name')}"
                    elif etype == "turn/end":
                        extra = f" reason={(data.get('reason') or {}).get('kind')}"
                    elif etype == "approval/asked":
                        extra = f" tool={data.get('toolName')}"
                    log(f"evt {etype}{extra} -> {panel.st}")

            if link is not None:
                want_pause = os.path.exists(args.pause_file)
                if want_pause and not paused:
                    link.close()
                    paused = True
                    log("serial released (.bridge-pause present)")
                elif not want_pause and paused:
                    paused = False
                    log("serial re-acquired")

                if not paused:
                    for dev_event in link.poll():
                        if args.verbose:
                            log(f"dev {dev_event}")
                        panel.on_device_event(dev_event)

                    if panel.dirty or now - last_push >= HEARTBEAT_SECONDS:
                        payload = panel.payload()
                        if link.send(payload):
                            last_push = now
                            panel.dirty = False
                            if args.verbose:
                                log(f"push {json.dumps(payload)}")
                        elif args.verbose and now - last_stamp > 5:
                            last_stamp = now
                            log(f"serial not ready: {link.last_error}")

            elif args.verbose:
                payload = panel.payload()
                if payload["st"] != getattr(main, "_last_state", None):
                    main._last_state = payload["st"]  # type: ignore[attr-defined]
                    log(f"state {json.dumps(payload)}")

            time.sleep(LOOP_SECONDS)
    except KeyboardInterrupt:
        log("stopped")
    finally:
        if link is not None:
            link.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
