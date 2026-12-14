"""Touch calibration wizard: measure, apply, verify.

    python tools\\touch-cal.py

Pass 1: the panel shows one target at a time (four corners, then the centre).
Tap the centre of each cross; every tap is paired with the pixel that was asked
for.

Then the fit is pushed back to the device as affine coefficients, and pass 2
repeats the five targets so you can see the residual error in pixels.

Make sure the bridge is NOT running (it owns COM6).
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bridge"))

from serial_link import SerialLink, find_panel_port  # noqa: E402

# Must match s_cal_points in firmware/src/ui.c, same order.
POINTS = [(24, 24), (296, 24), (24, 216), (296, 216), (160, 120)]

KEEPALIVE_S = 1.5
TAP_TIMEOUT_S = 60.0


class Panel:
    def __init__(self, link: SerialLink) -> None:
        self.link = link
        self.seq = 0

    def send(self, **extra) -> None:
        self.seq += 1
        body = {
            "v": 1,
            "seq": self.seq,
            "st": "idle",
            "el": 0,
            "tc": 0,
            "tool": "",
            "proj": "CAL",
            "note": "",
            "acts": 0,
        }
        body.update(extra)
        self.link.send(body)

    def wait_tap(self, target: int, keep_extra: dict | None = None) -> dict | None:
        keep_extra = keep_extra or {}
        self.send(cal=4, ct=target, **keep_extra)
        last_send = time.time()
        deadline = last_send + TAP_TIMEOUT_S
        while time.time() < deadline:
            if time.time() - last_send >= KEEPALIVE_S:
                self.send(cal=4, ct=target, **keep_extra)
                last_send = time.time()
            for event in self.link.poll():
                if event.get("ev") == "tap" and int(event.get("n", 0)) > 0:
                    return event
            time.sleep(0.05)
        return None


def fit(pairs: list[tuple[float, float]]) -> tuple[float, float, float]:
    """Least squares y = a*x + b. Returns (a, b, rms)."""
    n = len(pairs)
    sx = sum(p[0] for p in pairs)
    sy = sum(p[1] for p in pairs)
    sxx = sum(p[0] * p[0] for p in pairs)
    sxy = sum(p[0] * p[1] for p in pairs)
    denom = n * sxx - sx * sx
    if abs(denom) < 1e-9:
        return 0.0, sy / n, 999.0
    a = (n * sxy - sx * sy) / denom
    b = (sy - a * sx) / n
    rms = (sum((a * x + b - y) ** 2 for x, y in pairs) / n) ** 0.5
    return a, b, rms


def run_pass(panel: Panel, title: str) -> list[tuple[int, int, int, int, int, int]]:
    print(f"\n{title} - tap the centre of each cross")
    out = []
    for idx, (sx, sy) in enumerate(POINTS):
        print(f"  target {idx + 1}/{len(POINTS)} at ({sx},{sy})", end="", flush=True)
        tap = panel.wait_tap(idx)
        if not tap:
            print(f"\n  no tap within {TAP_TIMEOUT_S:.0f}s")
            return out
        out.append(
            (
                sx,
                sy,
                int(tap.get("rx", 0)),
                int(tap.get("ry", 0)),
                int(tap.get("x", 0)),
                int(tap.get("y", 0)),
            )
        )
        print(f"  raw=({out[-1][2]},{out[-1][3]})  shown=({out[-1][4]},{out[-1][5]})")
    return out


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

    panel = Panel(link)

    first = run_pass(panel, "pass 1: measure")
    if len(first) < 3:
        panel.send(cal=0)
        link.close()
        print("not enough taps - aborted")
        return 1

    raw_x = [s[2] for s in first]
    raw_y = [s[3] for s in first]
    print(f"\nraw range: x {min(raw_x)}..{max(raw_x)}  y {min(raw_y)}..{max(raw_y)}")

    normal = (fit([(s[2], s[0]) for s in first]), fit([(s[3], s[1]) for s in first]))
    swapped = (fit([(s[3], s[0]) for s in first]), fit([(s[2], s[1]) for s in first]))
    n_err = normal[0][2] + normal[1][2]
    s_err = swapped[0][2] + swapped[1][2]

    print("\nfits (screen = a*raw + b):")
    for name, f in (("normal", normal), ("swapped", swapped)):
        (ax, bx, ex), (ay, by, ey) = f
        print(f"  {name:8s} x = {ax:+.4f}*raw {bx:+.1f} (rms {ex:5.1f})   "
              f"y = {ay:+.4f}*raw {by:+.1f} (rms {ey:5.1f})")

    swap = 1 if s_err < n_err else 0
    chosen = swapped if swap else normal
    (ax, bx, _), (ay, by, _) = chosen
    print(f"\nusing {'swapped' if swap else 'normal'} axes (rms {min(n_err, s_err):.1f})")

    q = {"ax": round(ax * 256), "bx": round(bx), "ay": round(ay * 256), "by": round(by), "sw": swap}
    print(f"pushing affine: {q}")

    return _verify(panel, link, q)


def _verify(panel: Panel, link: SerialLink, q: dict) -> int:
    print("\npass 2: verify with the new mapping")
    errors = []
    for idx, (sx, sy) in enumerate(POINTS):
        print(f"  target {idx + 1}/{len(POINTS)} at ({sx},{sy})", end="", flush=True)
        tap = panel.wait_tap(idx, keep_extra=q)
        if not tap:
            print("  no tap")
            break
        mx = int(tap.get("x", 0))
        my = int(tap.get("y", 0))
        err = ((mx - sx) ** 2 + (my - sy) ** 2) ** 0.5
        errors.append(err)
        print(f"  mapped=({mx},{my})  off by {err:.1f}px")

    panel.send(cal=0)
    time.sleep(0.3)
    link.close()

    if errors:
        avg = sum(errors) / len(errors)
        print(f"\naverage error {avg:.1f}px over {len(errors)} taps")
        if avg <= 12:
            print("good enough - bake it into firmware/src/panel.h")
        else:
            print("still off: check the taps landed on the cross centres")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
