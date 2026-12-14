#!/usr/bin/env python
"""Read the panel plugin's bring-up trace and say what it means.

The trace (`.panel-node.log` next to the project, plus the rotated
`.panel-node.log.1`) is the only record of what the ESP32-S3-BOX-3 did: every
device frame, every approval state transition, every port open/close. This tool
folds it into a short report and flags the handful of failure shapes that
actually happen in practice:

  * the port opened but the device never talked back (wrong COM port / bad flash)
  * heartbeats stopped for a while (reset, USB drop, KVM switch)
  * `serial/open-failed ... Access denied` (another program holds the port)
  * stale taps (`act/dropped`): the panel offered buttons that had already expired
  * an approval that was claimed but never won (the request is stuck)
  * the panel is muted for the whole trace (a silent panel looks broken)

Usage::

    python tools/check-trace.py                # the project trace
    python tools/check-trace.py some.log       # any trace file
    python tools/check-trace.py --verbose      # print the whole timeline
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from datetime import datetime, timezone
from pathlib import Path

PROJECT = Path(__file__).resolve().parent.parent
DEFAULT_TRACE = PROJECT / ".panel-node.log"
ROTATED = Path(str(DEFAULT_TRACE) + ".1")

LINE = re.compile(r"^(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z) (\S+)(?: (.*))?$")

# A live link pushes one frame per second and the device answers with a
# heartbeat every five seconds; anything much longer than that is a gap.
HEARTBEAT_GAP_S = 12.0


def read_lines(paths: list[Path]) -> list[tuple[datetime, str, str]]:
    """Parse every trace line, oldest first."""
    out: list[tuple[datetime, str, str]] = []
    for path in paths:
        if not path.exists():
            continue
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            print(f"cannot read {path}: {error}")
            continue
        for raw in text.splitlines():
            match = LINE.match(raw)
            if match is None:
                continue
            stamp = datetime.strptime(match.group(1), "%Y-%m-%dT%H:%M:%S.%fZ").replace(tzinfo=timezone.utc)
            out.append((stamp, match.group(2), match.group(3) or ""))
    out.sort(key=lambda row: row[0])
    return out


def json_detail(detail: str) -> dict | None:
    detail = detail.strip()
    if not detail.startswith("{"):
        return None
    try:
        value = json.loads(detail)
    except json.JSONDecodeError:
        return None
    return value if isinstance(value, dict) else None


def describe(dev: dict) -> str:
    ev = dev.get("ev", "?")
    if ev == "hb":
        return (
            f"hb up={dev.get('up')}s st={dev.get('st')} muted={dev.get('muted')} "
            f"touch={dev.get('tp')}"
        )
    if ev == "tap":
        return f"tap ({dev.get('x')},{dev.get('y')}) raw=({dev.get('rx')},{dev.get('ry')}) status={dev.get('st')}"
    if ev == "act":
        return f"ACT {dev.get('a')} aid={dev.get('aid')} session#{dev.get('i')}"
    if ev == "mute":
        return f"mute -> muted={dev.get('muted')}"
    if ev == "nav":
        return f"nav {dev.get('v2')}" + (f" #{dev.get('i')}" if dev.get("i") is not None else "")
    if ev == "boot":
        return f"boot touch={dev.get('touch')}"
    if ev == "ack":
        return "ACK (OK button)"
    return ev


def report(rows: list[tuple[datetime, str, str]], verbose: bool) -> int:
    if not rows:
        print("trace is empty (or no file yet): the plugin has not run with a device attached.")
        return 1

    first, last = rows[0][0], rows[-1][0]
    span = (last - first).total_seconds()
    print(f"trace: {len(rows)} lines, {first:%Y-%m-%d %H:%M:%S}Z -> {last:%H:%M:%S}Z ({span:.0f} s)")

    warnings: list[str] = []
    notes: list[str] = []

    opens: list[str] = []
    open_failures: list[tuple[datetime, str]] = []
    closes: list[str] = []
    device: dict[str, int] = {}
    last_beat: datetime | None = None
    gaps: list[tuple[datetime, float]] = []
    muted_values: set[bool] = set()

    claims: list[int] = []
    winners: dict[str, int] = {}
    dropped_taps = 0
    overflow = 0
    claimed_unfinished: list[int] = []

    for stamp, tag, detail in rows:
        if tag == "dev":
            dev = json_detail(detail)
            if dev is None:
                warnings.append(f"{stamp:%H:%M:%S} unparsable device frame: {detail[:60]}")
                continue
            ev = str(dev.get("ev", "?"))
            device[ev] = device.get(ev, 0) + 1
            if ev == "hb":
                if last_beat is not None:
                    gap = (stamp - last_beat).total_seconds()
                    if gap > HEARTBEAT_GAP_S:
                        gaps.append((stamp, gap))
                last_beat = stamp
                if isinstance(dev.get("muted"), bool):
                    muted_values.add(dev["muted"])
            if verbose:
                print(f"  {stamp:%H:%M:%S} {describe(dev)}")
        elif tag == "approval/claim":
            match = re.search(r"aid=(\d+)", detail)
            if match:
                claims.append(int(match.group(1)))
                claimed_unfinished.append(int(match.group(1)))
        elif tag == "approval/winner":
            word = detail.strip().split(" ")[0] or "?"
            winners[word] = winners.get(word, 0) + 1
            # Any winner (panel, gui, abort, timeout, link down) settles the claim.
            if claimed_unfinished:
                claimed_unfinished.pop()
        elif tag == "approval/overflow":
            overflow += 1
        elif tag == "act/dropped":
            dropped_taps += 1
        elif tag == "serial/open":
            opens.append(detail.strip())
        elif tag == "serial/open-failed":
            open_failures.append((stamp, detail.strip()))
        elif tag == "serial/closed":
            closes.append(detail.strip())
        elif verbose:
            print(f"  {stamp:%H:%M:%S} {tag} {detail}")

    print()
    if opens:
        print(f"port opens: {len(opens)}  (last: {opens[-1]})")
    else:
        notes.append("no serial/open line in this trace (rotated away, or the port never opened)")
    if closes:
        print(f"port closes: {len(closes)}  (last: {closes[-1]})")
    if open_failures:
        print(f"open failures: {len(open_failures)}  (last: {open_failures[-1][1]})")
        denied = [text for _stamp, text in open_failures if "denied" in text.lower() or "busy" in text.lower()]
        if denied:
            warnings.append(
                "the port was busy (Access denied / EBUSY): another program holds COM6 "
                "-- that is also what a running bridge or esptool looks like"
            )

    if device:
        summary = ", ".join(f"{name}={count}" for name, count in sorted(device.items(), key=lambda kv: (-kv[1], kv[0])))
        print(f"device events: {summary}")
    else:
        warnings.append("the device never sent anything: check the USB cable, the COM port, and that the panel firmware is flashed")

    beats = device.get("hb", 0)
    if beats > 0:
        print(f"heartbeats: {beats}" + (f", {len(gaps)} gap(s) > {HEARTBEAT_GAP_S:.0f} s" if gaps else ""))
        for stamp, gap in gaps[:5]:
            notes.append(f"heartbeat gap of {gap:.0f} s before {stamp:%H:%M:%S} (reset or USB drop)")
        if beats and len(muted_values) == 1 and True in muted_values:
            notes.append("the panel was muted for the whole trace: taps and cues are silent by design")

    if claims:
        shown = ", ".join(str(aid) for aid in claims[:12])
        more = "" if len(claims) <= 12 else f", ... (+{len(claims) - 12})"
        print(f"approvals shown on the panel: {len(claims)} (aid order: {shown}{more})")
    if winners:
        print("approval outcomes: " + ", ".join(f"{name}={count}" for name, count in sorted(winners.items())))
    timeouts = winners.get("timeout", 0)
    if timeouts:
        notes.append(f"{timeouts} approval(s) timed out on the panel and fell back to the desktop GUI")
    if claimed_unfinished:
        warnings.append(
            f"approval(s) {claimed_unfinished} were claimed by the panel but never won: "
            "the request is still waiting (PANEL_WAIT_MS) or the handler threw"
        )
    if dropped_taps:
        warnings.append(
            f"{dropped_taps} stale tap(s) (act/dropped): buttons were pressed after the request was gone"
        )
    if overflow:
        notes.append(f"{overflow} approval(s) overflowed the panel queue and went straight to the GUI")

    print()
    if notes:
        for note in notes:
            print(f"note: {note}")
    if warnings:
        for warning in warnings:
            print(f"WARNING: {warning}")
        return 1
    print("OK: no anomalies found")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("path", nargs="?", default=None, help="trace file (default: the project trace plus its rotated segment)")
    parser.add_argument("--verbose", "-v", action="store_true", help="print every device frame and transition")
    args = parser.parse_args(argv)

    if args.path:
        paths = [Path(args.path)]
    else:
        paths = [ROTATED, DEFAULT_TRACE]
    return report(read_lines(paths), args.verbose)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
