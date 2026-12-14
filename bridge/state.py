"""Turn DSH session events into the tiny state the panel shows.

Event shapes observed in real sessions (top level):
    {"type": "...", "seq": n, "time": ms, "data": {...}}
"""

from __future__ import annotations

import os
import time

ASCII_KEEP = set(range(32, 127))


def _orient_from_env() -> int:
    """Screen orientation, 0..3 (bit0 = flip x, bit1 = flip y).

    The BOX-3 panel does not honour the MADCTL y-mirror bit, so the firmware
    flips the framebuffer in software and asks us which way is up. Set
    DSH_PANEL_ORIENT once `tools/orient-scan.py` finds the right value.
    """
    raw = os.environ.get("DSH_PANEL_ORIENT", "2")  # this BOX-3 unit needs 2
    try:
        return int(raw) & 3
    except (TypeError, ValueError):
        return 0


def _ascii(text: object, limit: int) -> str:
    if not isinstance(text, str):
        text = "" if text is None else str(text)
    cleaned = "".join(ch for ch in text if ord(ch) in ASCII_KEEP)
    cleaned = " ".join(cleaned.split())
    return cleaned[:limit]


class PanelState:
    """The state machine behind the display.

    States: idle | working | approval | done | error
    """

    def __init__(self) -> None:
        self.st = "idle"
        self.turn = 0
        self.t0 = 0.0          # wall clock when the current turn started
        self.elapsed = 0       # frozen elapsed seconds (done / error)
        self.tc = 0            # tool calls in this turn
        self.tool = ""         # tool currently running
        self.acts = 0          # files touched (workspace/changes events)
        self.proj = ""
        self.approval_for = ""  # tool name waiting for approval
        self.orient = _orient_from_env()  # screen rotation, see _orient_from_env
        self.dirty = True
        self.seq = 0
        self.seen_types: set[str] = set()

    # -- helpers -------------------------------------------------------
    def now_elapsed(self) -> int:
        if self.st in ("working", "approval") and self.t0 > 0:
            return max(0, int(time.time() - self.t0))
        return self.elapsed

    def _touch_t0(self) -> None:
        """Join an in-flight turn: if we attached mid-turn we never saw
        turn/start, so anchor the timer to the first event we did see."""
        if self.t0 <= 0:
            self.t0 = time.time()

    def project_from_cwd(self, cwd: str) -> None:
        base = os.path.basename(cwd.rstrip("\\/"))
        if base:
            self.proj = _ascii(base, 24)
            self.dirty = True

    def payload(self) -> dict:
        self.seq += 1
        tool = self.approval_for if self.st == "approval" else self.tool
        return {
            "v": 1,
            "seq": self.seq,
            "st": self.st,
            "el": self.now_elapsed(),
            "tc": self.tc,
            "tool": _ascii(tool, 24),
            "proj": self.proj,
            "note": "",
            "acts": self.acts,
            "o": self.orient,
        }

    # -- event folding -------------------------------------------------
    def on_event(self, event: dict) -> None:
        etype = event.get("type")
        if not isinstance(etype, str):
            return
        self.seen_types.add(etype)
        data = event.get("data") or {}
        if not isinstance(data, dict):
            data = {}

        if etype == "session":
            # The session header keeps `cwd` at the top level of the event,
            # unlike every other event which nests its payload under `data`.
            cwd = event.get("cwd") or data.get("cwd")
            if isinstance(cwd, str):
                self.project_from_cwd(cwd)

        elif etype == "turn/start":
            self.turn = data.get("turn", self.turn + 1)
            self.t0 = time.time()
            self.tc = 0
            self.acts = 0
            self.tool = ""
            self.approval_for = ""
            self.st = "working"
            self.dirty = True

        elif etype == "turn/end":
            reason = data.get("reason") or {}
            kind = reason.get("kind") if isinstance(reason, dict) else None
            self.elapsed = self.now_elapsed()
            self.tool = ""
            self.approval_for = ""
            self.st = "done" if kind in (None, "completed") else "error"
            self.dirty = True

        elif etype == "approval/asked":
            self.approval_for = _ascii(data.get("toolName", ""), 24)
            self.st = "approval"
            self.dirty = True

        elif etype == "approval/decided":
            self.approval_for = ""
            if self.st == "approval":
                self.st = "working"
                self.dirty = True

        elif etype == "tool/call":
            if self.st != "approval":
                self.st = "working"
            self._touch_t0()
            name = data.get("name")
            if isinstance(name, str):
                self.tool = _ascii(name, 24)
            self.tc += 1
            self.dirty = True

        elif etype == "tool/result":
            if self.tool:
                self.tool = ""
                self.dirty = True

        elif etype == "workspace/changes":
            self.acts += 1
            self.dirty = True

    # -- device -> PC --------------------------------------------------
    def on_device_event(self, event: dict) -> None:
        if event.get("ev") == "ack":
            if self.st in ("done", "error"):
                self.st = "idle"
                self.dirty = True
