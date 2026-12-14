"""Read DeepSeek Harness session logs.

DSH stores every session as an append-only JSONL stream that has been cut
into independent zstd frames and concatenated:

    ~/.dsh/sessions/<encoded-cwd>/session-<uuid>/session.v4.jsonl.zstd

`zstd -d` decompresses only the first frame, so we split the file on the zstd
magic number and decompress frame by frame.  We keep a byte offset and only
decode what was appended since the last poll.

The log format is DSH-internal (not a public API).  We therefore:
  * only rely on the event types we have actually observed,
  * tolerate unknown types (caller decides to ignore them),
  * tolerate a partially written trailing frame.
"""

from __future__ import annotations

import json
import os
import time
from typing import Iterator

import zstandard

ZSTD_MAGIC = b"\x28\xb5\x2f\xfd"
SESSION_ROOT = os.path.join(os.path.expanduser("~"), ".dsh", "sessions")


def _magics(buf: bytes) -> list[int]:
    out: list[int] = []
    i = buf.find(ZSTD_MAGIC)
    while i != -1:
        out.append(i)
        i = buf.find(ZSTD_MAGIC, i + 4)
    return out


class TailReader:
    """Incremental decoder for one multi-frame zstd JSONL file."""

    def __init__(self, path: str) -> None:
        self.path = path
        self.offset = 0
        self.pending = b""
        self._dctx = zstandard.ZstdDecompressor()

    def _decode(self, segment: bytes) -> str | None:
        try:
            return self._dctx.decompress(segment, max_output_size=64 << 20).decode(
                "utf-8", "replace"
            )
        except zstandard.ZstdError:
            return None

    def read(self) -> list[str]:
        """Return newly completed frames as decoded text (may be empty)."""
        try:
            size = os.path.getsize(self.path)
        except OSError:
            return []

        if size < self.offset:  # file was replaced / truncated
            self.offset = 0
            self.pending = b""
        if size == self.offset:
            return []

        try:
            with open(self.path, "rb") as fh:
                fh.seek(self.offset)
                chunk = fh.read(size - self.offset)
        except OSError:
            return []
        self.offset = size

        buf = self.pending + chunk
        self.pending = b""
        marks = _magics(buf)

        out: list[str] = []
        k = 0
        while k < len(marks):
            start = marks[k]
            end_k = k + 1
            text = None
            # A magic number can legally appear inside a compressed payload;
            # extend the segment until it decodes or we run out of boundaries.
            while end_k < len(marks):
                text = self._decode(buf[start:marks[end_k]])
                if text is not None:
                    break
                end_k += 1

            if text is None:
                # No boundary worked: either the trailing frame is still being
                # written, or a payload false-positive swallowed the rest.
                text = self._decode(buf[start:])
                if text is None:
                    self.pending = buf[start:]
                    return out
                k = len(marks)
            else:
                k = end_k

            out.append(text)

        return out


def iter_session_files(root: str = SESSION_ROOT) -> Iterator[str]:
    for dirpath, _dirnames, filenames in os.walk(root):
        for name in filenames:
            if name.endswith(".zstd"):
                yield os.path.join(dirpath, name)


def read_header(path: str) -> dict | None:
    """Decode the first frame of a session file (holds the session metadata).

    The metadata line carries the project `cwd`, which we want even when we
    attach to a session that is already in the middle of a turn.
    """
    try:
        with open(path, "rb") as fh:
            head = fh.read(1 << 18)
    except OSError:
        return None
    if not head:
        return None

    marks = _magics(head)
    candidates: list[bytes] = []
    if len(marks) >= 2:
        candidates.append(head[marks[0]:marks[1]])
    if marks:
        candidates.append(head[marks[0]:])

    dctx = zstandard.ZstdDecompressor()
    for segment in candidates:
        try:
            text = dctx.decompress(segment, max_output_size=8 << 20).decode("utf-8", "replace")
        except zstandard.ZstdError:
            continue
        for line in text.splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                return json.loads(line)
            except json.JSONDecodeError:
                continue
    return None


class SessionWatcher:
    """Follow whichever session file is currently the most active one."""

    RESCAN_SECONDS = 2.0

    def __init__(self, root: str = SESSION_ROOT) -> None:
        self.root = root
        self.path: str | None = None
        self._reader: TailReader | None = None
        self._last_scan = 0.0
        self._candidates: list[tuple[float, str]] = []

    def _scan(self) -> None:
        found: list[tuple[float, str]] = []
        for path in iter_session_files(self.root):
            try:
                found.append((os.path.getmtime(path), path))
            except OSError:
                pass
        found.sort(reverse=True)
        self._candidates = found
        self._last_scan = time.time()

    def _pick(self) -> str | None:
        if not self._candidates:
            return None
        newest_mtime, newest = self._candidates[0]
        # Follow the newest file, but only switch away from the current one if
        # it has been idle for a while (avoids flapping between sessions).
        if self.path and self.path != newest:
            try:
                cur_mtime = os.path.getmtime(self.path)
            except OSError:
                cur_mtime = 0.0
            if time.time() - cur_mtime < 60.0 and newest_mtime - cur_mtime < 5.0:
                return self.path
        return newest

    def poll(self) -> tuple[str | None, list[dict]]:
        """Return (session_path, [event, ...]) for anything new."""
        if time.time() - self._last_scan > self.RESCAN_SECONDS:
            self._scan()

        # First scan of this process: remember where the files already are so
        # we do not replay hours of history on startup.
        if self.path is None:
            picked = self._pick()
            if picked is None:
                return None, []
            self.path = picked
            self._reader = TailReader(picked)
            self._reader.offset = os.path.getsize(picked)
            header = read_header(picked)
            return self.path, ([header] if header else [])

        picked = self._pick()
        events: list[dict] = []
        if picked and picked != self.path:
            self.path = picked
            self._reader = TailReader(picked)
            self._reader.offset = 0  # replay this file from the beginning
            header = read_header(picked)
            if header:
                events.append(header)

        if self._reader is None:
            return self.path, events

        for text in self._reader.read():
            for line in text.splitlines():
                line = line.strip()
                if not line:
                    continue
                try:
                    events.append(json.loads(line))
                except json.JSONDecodeError:
                    continue
        return self.path, events
