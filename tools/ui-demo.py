"""Exercise the M4 panel UI with synthetic protocol-v2 payloads.

No DSH, no bridge -- this holds COM6 itself and pretends to be the host, so the
new screens can be looked at and touched before the plugin exists.

    python tools/ui-demo.py --scene home       # 4-session list
    python tools/ui-demo.py --scene approval   # biggest button, aid=42
    python tools/ui-demo.py --scene ask        # approval that says what it is for
    python tools/ui-demo.py --scene question   # AI is asking; preview on panel
    python tools/ui-demo.py --scene working    # single session, detail
    python tools/ui-demo.py --scene done
    python tools/ui-demo.py --scene error
    python tools/ui-demo.py --cycle            # rotate every 6 s

Whatever the board sends back is printed. Tapping APPROVE / DENY prints an
`act` line -- that is the whole round trip the plugin will use.

The bridge must not be running: it owns COM6 too.
"""

from __future__ import annotations

import argparse
import json
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # pragma: no cover
    sys.exit("pyserial missing: run with .venv\\Scripts\\python.exe")

LONG = {"i": "idle", "w": "working", "a": "approval", "q": "question",
        "d": "done", "e": "error"}
VID, PID = 0x303A, 0x1001


def find_port() -> str | None:
    for p in list_ports.comports():
        if p.vid == VID and p.pid == PID:
            return p.device
    return None


def rec(st: str, proj: str, tool: str, el: int, tc: int, acts: int) -> str:
    return f"{st}|{proj}|{tool}|{el}|{tc}|{acts}"


# The same text the plugin derives from a real ask_user_question call.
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

SCENES: dict[str, tuple[list[str], int, int, str, str]] = {
    # (session records, focus index, approval id, ask text, question text)
    "home": ([
        rec("a", "ESP-32", "run_code", 133, 7, 3),
        rec("w", "web-app", "pwsh", 47, 2, 0),
        rec("d", "docs", "-", 725, 11, 4),
        rec("i", "ledger", "-", 2470, 0, 0),
    ], 0, 0, "", ""),
    "lone": ([rec("w", "ESP-32", "pwsh", 137, 7, 3)], 0, 0, "", ""),
    "approval": ([
        rec("a", "ESP-32", "run_code", 133, 7, 3),
        rec("w", "web-app", "pwsh", 47, 2, 0),
        rec("d", "docs", "-", 725, 11, 4),
    ], 0, 42, "", ""),
    # Approval with the `ask` line the plugin sends: what ALLOW would let through.
    "ask": ([
        rec("a", "ESP-32", "pwsh", 133, 7, 3),
        rec("w", "web-app", "pwsh", 47, 2, 0),
    ], 0, 42, "pwsh: python tools/restore-flash.cmd", ""),
    "ask-short": ([rec("a", "ESP-32", "edit", 8, 1, 0)], 0, 42, "edit: src/ui.c", ""),
    # Long enough to need a second page (page 2 drops the mascot for full width).
    "ask-long": ([rec("a", "ESP-32", "pwsh", 133, 7, 3)], 0, 42,
                 "pwsh: esptool -p COM6 -b 921600 write-flash 0x0 backup/hiit_box3-16MB.bin "
                 "--flash-mode dio --flash-size 16MB --verify", ""),
    # AI asked a question: purple QUESTION, text paged, answer on the PC.
    "question": ([rec("q", "ESP-32", "-", 12, 3, 0)], 0, 0, "", QUESTION_TEXT),
    # A question next to another working session: BACK goes to the list.
    "question-multi": ([
        rec("q", "ESP-32", "-", 12, 3, 0),
        rec("w", "web-app", "pwsh", 47, 2, 0),
    ], 0, 0, "", QUESTION_TEXT),
    "working": ([rec("w", "ESP-32", "pwsh", 137, 7, 3)], 0, 0, "", ""),
    "done": ([rec("d", "ESP-32", "-", 42, 9, 4)], 0, 0, "", ""),
    "error": ([rec("e", "ESP-32", "run_command", 63, 2, 0)], 0, 0, "", ""),
    "idle": ([rec("i", "ESP-32", "-", 0, 0, 0)], 0, 0, "", ""),
}


def payload(seq: int, records: list[str], focus: int, aid: int, ask: str,
            question: str) -> str:
    n = len(records)
    focus = max(0, min(focus, n - 1))
    parts = records[focus].split("|")
    body = {
        "v": 2,
        "seq": seq,
        "st": LONG[parts[0]],
        "proj": parts[1],
        "tool": "" if parts[2] == "-" else parts[2],
        "el": int(parts[3]),
        "tc": int(parts[4]),
        "acts": int(parts[5]),
        "n": n,
        "f": focus,
        "aid": aid,
        "o": 2,
        "col": 1,
    }
    if ask:
        body["ask"] = ask
    if question:
        body["q"] = question
        body["qi"] = focus
    for i, r in enumerate(records):
        body[f"s{i}"] = r
    # Raw UTF-8, like the JS plugin's JSON.stringify: the panel's tiny reader
    # decodes both forms, but keeping the wire bytes honest is what we test.
    return "@D1|" + json.dumps(body, separators=(",", ":"), ensure_ascii=False) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description="panel UI demo")
    ap.add_argument("--port", help="serial port (default: auto-detect 303A:1001)")
    ap.add_argument("--scene", default="home", choices=sorted(SCENES))
    ap.add_argument("--cycle", action="store_true", help="rotate scenes every 6 s")
    ap.add_argument("--hold", type=float, default=0.0, help="exit after N seconds")
    args = ap.parse_args()

    port = args.port or find_port()
    if not port:
        return print("no ESP32-S3 USB serial device found") or 1

    order = ["home", "ask", "question", "approval", "working", "done", "error", "idle"]
    scene = args.scene
    seq = 0
    t0 = time.time()
    last_switch = t0
    last_push = 0.0
    print(f"{port}: scene={scene}{' (cycling)' if args.cycle else ''}", flush=True)

    with serial.Serial(port, 115200, timeout=0) as ser:
        while True:
            now = time.time()
            if args.hold and now - t0 > args.hold:
                break
            if args.cycle and now - last_switch > 6.0:
                last_switch = now
                scene = order[(order.index(scene) + 1) % len(order)]
                print(f"--- scene={scene}", flush=True)

            if now - last_push >= 1.0:
                last_push = now
                seq += 1
                records, focus, aid, ask, question = SCENES[scene]
                # re-tag elapsed so the timer looks alive while a scene is held
                bump = int(now - last_switch)
                if args.cycle:
                    records = [r.replace(f"|{r.split('|')[3]}|", f"|{int(r.split('|')[3]) + bump}|", 1)
                               for r in records]
                ser.write(payload(seq, records, focus, aid, ask, question).encode())
                ser.flush()

            line = ser.readline()
            if not line:
                time.sleep(0.02)
                continue
            text = line.decode("utf-8", "replace").strip()
            if text.startswith("@H1|"):
                print(text[4:], flush=True)
            elif text and args.scene:
                print(f"log: {text}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
