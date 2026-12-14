"""USB-Serial/JTAG link to the panel (ESP32-S3 native USB CDC)."""

from __future__ import annotations

import json
import time

import serial
from serial.tools import list_ports

ESPRESSIF_VID = 0x303A
BOX3_PID = 0x1001


def find_panel_port() -> str | None:
    for port in list_ports.comports():
        if port.vid == ESPRESSIF_VID and port.pid == BOX3_PID:
            return port.device
    return None


class SerialLink:
    def __init__(self, port: str | None = None, baud: int = 115200) -> None:
        self.preferred = port
        self.baud = baud
        self.ser: serial.Serial | None = None
        self.port_name: str | None = None
        self.last_error = ""
        self._next_try = 0.0
        self._rx = ""
        self.last_device_log = ""

    # -- lifecycle -----------------------------------------------------
    def _open(self) -> bool:
        port = self.preferred or find_panel_port()
        if not port:
            self.last_error = "no ESP32-S3 USB serial device found"
            return False
        try:
            ser = serial.Serial()
            ser.port = port
            ser.baudrate = self.baud
            ser.bytesize = serial.EIGHTBITS
            ser.parity = serial.PARITY_NONE
            ser.stopbits = serial.STOPBITS_ONE
            ser.timeout = 0
            ser.write_timeout = 0.2
            # Never let the USB-JTAG reset dance fire: DTR/RTS must be idle
            # both before and after open, otherwise the chip reboots (or worse,
            # parks in download mode).
            ser.dtr = False
            ser.rts = False
            ser.open()
            ser.dtr = False
            ser.rts = False
            ser.reset_input_buffer()
        except (serial.SerialException, OSError) as exc:
            self.last_error = f"{port}: {exc}"
            return False

        self.ser = ser
        self.port_name = port
        self.last_error = ""
        self._rx = ""
        return True

    def ensure(self) -> bool:
        if self.ser and self.ser.is_open:
            return True
        now = time.time()
        if now < self._next_try:
            return False
        if self._open():
            return True
        self._next_try = now + 2.0
        return False

    def close(self) -> None:
        if self.ser:
            try:
                self.ser.close()
            except Exception:
                pass
        self.ser = None
        self.port_name = None

    # -- io ------------------------------------------------------------
    def send(self, payload: dict) -> bool:
        if not self.ensure() or not self.ser:
            return False
        line = "@D1|" + json.dumps(payload, separators=(",", ":"), ensure_ascii=True) + "\n"
        try:
            self.ser.write(line.encode("ascii"))
            return True
        except serial.SerialTimeoutException:
            # The device is not draining its CDC receive buffer (wrong firmware,
            # booting, or wedged). Drop this line instead of killing the link:
            # a reconnect would not help and the next tick will retry.
            try:
                self.ser.reset_output_buffer()
            except Exception:
                pass
            return False
        except (serial.SerialException, OSError):
            self.close()
            return False

    def poll(self) -> list[dict]:
        """Read device events (@H1|) and remember the last log line (@L1|)."""
        if not self.ensure() or not self.ser:
            return []
        try:
            data = self.ser.read(4096)
        except (serial.SerialException, OSError):
            self.close()
            return []
        if not data:
            return []

        self._rx += data.decode("utf-8", "replace")
        *lines, self._rx = self._rx.split("\n")
        if len(self._rx) > 8192:      # runaway garbage guard
            self._rx = ""

        events: list[dict] = []
        for raw in lines:
            line = raw.strip("\r\n \t")
            if line.startswith("@H1|"):
                try:
                    events.append(json.loads(line[4:]))
                except json.JSONDecodeError:
                    pass
            elif line.startswith("@L1|"):
                self.last_device_log = line[4:]
        return events
