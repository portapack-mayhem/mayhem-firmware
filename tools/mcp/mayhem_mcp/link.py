"""The serial link to the Mayhem shell: opens the port, sends a line, returns the reply.

The shell (firmware/application/shell.cpp) echoes a command, prints its output and then
the prompt "ch> ". Not every command prints "ok", so the prompt is what ends a reply.
"""

from __future__ import annotations

import os
import re
import sys
import time

import serial
from serial.tools import list_ports

USB_MAYHEM = (0x1D50, 0x6018)
USB_HACKRF = (0x1D50, 0x6089)
USB_DFU = (0x1FC9, 0x000C)

PROMPT = b"ch> "
MAX_LINE = 63  # SHELL_MAX_LINE_LENGTH, less the end of the string. The rest is dropped.
MAX_ARGS = 6  # SHELL_MAX_ARGUMENTS
UPLOAD_BLOCK = 4096  # The largest block announced to the shell at once.

STUCK = (
    "Look at its screen: if it shows Guru Meditation or does not react, press RESET. "
    "The connection is made again on the next command."
)


class DeviceError(Exception):
    """Something the person or the model has to know about. The text says what to do."""


class NotResponding(DeviceError):
    """The device is connected but its shell does not answer."""


class Damaged(DeviceError):
    """A reply was incomplete. Asking again can work."""


def find_port() -> str:
    seen = {}
    for p in list_ports.comports():
        seen.setdefault((p.vid, p.pid), p.device)
    if USB_MAYHEM in seen:
        return seen[USB_MAYHEM]
    if USB_HACKRF in seen:
        raise DeviceError("The PortaPack is in HackRF mode. Press RESET to return to Mayhem.")
    if USB_DFU in seen:
        raise DeviceError("The PortaPack is in DFU mode. Press RESET to return to Mayhem.")
    raise DeviceError("No PortaPack found on USB. Check that it is on, runs Mayhem, and that the cable carries data.")


def port_users(port: str) -> list[str]:
    """Other programs that have the port open, as "name (pid)". Linux only, best effort."""
    users = []
    if not sys.platform.startswith("linux"):
        return users
    real = os.path.realpath(port)
    for pid in filter(str.isdigit, os.listdir("/proc")):
        if int(pid) == os.getpid():
            continue
        try:
            if any(os.path.realpath(f"/proc/{pid}/fd/{fd}") == real for fd in os.listdir(f"/proc/{pid}/fd")):
                with open(f"/proc/{pid}/comm") as f:
                    users.append(f"{f.read().strip()} ({pid})")
        except OSError:
            continue  # Another user's process, or one that ended.
    return users


class Link:
    def __init__(self, port: str | None = None):
        self.wanted = port
        self.name = ""
        self.packet = 64
        self._port: serial.Serial | None = None

    @property
    def is_open(self) -> bool:
        return self._port is not None

    @property
    def legacy(self) -> bool:
        """Firmware up to 3.0.0. A USB write of more than 64 bytes hangs it."""
        return self.packet <= 64

    # Opening and closing

    def open(self) -> str:
        """Open the port and return the reply to "info"."""
        self.name = self.wanted or find_port()
        busy = port_users(self.name)
        if busy:
            raise DeviceError(f"{self.name} is in use by {', '.join(busy)}. Close it there first (Mayhem Hub counts).")
        try:
            self._port = serial.Serial(self.name, 115200, timeout=0.05, write_timeout=3, exclusive=True)
        except (serial.SerialException, OSError) as e:
            raise DeviceError(f"Cannot open {self.name}: {e}") from e
        self.packet = 64
        try:
            self._sync()
            info = self.command("info")
        except DeviceError:
            self.close()
            raise
        m = re.search(r"USB RX Packet:\s*(\d+)", info)
        self.packet = int(m[1]) if m else 64
        return info

    def close(self) -> None:
        port, self._port = self._port, None
        if port is None:
            return
        try:
            port.reset_output_buffer()  # Or closing waits for a frozen device to take it.
        except Exception:  # Also termios.error once the device is gone, which is no OSError.
            pass
        try:
            port.close()
        except (serial.SerialException, OSError):
            pass

    def _sync(self) -> None:
        """Reach a fresh prompt, whatever the last program left behind."""
        self._write(b"\r")
        if self._prompt_within(2):
            return
        # An upload that was cut off leaves the shell waiting for the rest of its block.
        # Empty lines fill it up, and do nothing once the prompt is back.
        for _ in range(0, UPLOAD_BLOCK * 4, 64):
            self._write(b"\r" * 64)
            if self._waiting() and self._prompt_within(0.3):
                break
        else:
            if not self._prompt_within(2):
                raise NotResponding(f"The PortaPack does not answer. {STUCK}")
        self._drain()

    def _prompt_within(self, seconds: float) -> bool:
        tail = b""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            tail = (tail + self._read(max(1, self._waiting())))[-len(PROMPT) :]
            if tail == PROMPT and not self._more(0.05):
                return True
        return False

    def _drain(self) -> None:
        while self._read(4096):
            pass

    # Bytes

    def _lost(self, e: Exception) -> DeviceError:
        self.close()
        return DeviceError(f"The USB connection to the PortaPack was lost: {e}")

    def _waiting(self) -> int:
        try:
            return self._port.in_waiting
        except (serial.SerialException, OSError) as e:
            raise self._lost(e) from e

    def _more(self, seconds: float) -> bool:
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if self._waiting():
                return True
            time.sleep(0.001)
        return False

    def _read(self, size: int) -> bytes:
        try:
            return self._port.read(size)
        except (serial.SerialException, OSError) as e:
            raise self._lost(e) from e

    def _write(self, data: bytes) -> None:
        step = 64 if self.legacy else len(data)
        try:
            for i in range(0, len(data), max(1, step)):
                self._port.write(data[i : i + step])
                if self.legacy:
                    self._wait_sent()  # Or the system joins the pieces into one write.
        except serial.SerialTimeoutException as e:
            self.close()
            raise NotResponding(f"The PortaPack does not accept data. {STUCK}") from e
        except (serial.SerialException, OSError) as e:
            raise self._lost(e) from e

    def _wait_sent(self) -> None:
        end = time.monotonic() + 3
        while self._port.out_waiting:
            if time.monotonic() > end:
                raise serial.SerialTimeoutException("not sent")
            time.sleep(0.0002)

    def read_exact(self, size: int, timeout: float = 5) -> bytes:
        buf = bytearray()
        end = time.monotonic() + timeout
        while len(buf) < size:
            chunk = self._read(min(size - len(buf), max(1, self._waiting())))
            if chunk:
                buf += chunk
                end = time.monotonic() + timeout
            elif time.monotonic() > end:
                self.close()
                raise Damaged(f"The transfer stopped after {len(buf)} of {size} bytes.")
        return bytes(buf)

    def read_until(self, mark: bytes, timeout: float) -> bytes:
        """Everything up to and including mark."""
        buf = bytearray()
        end = time.monotonic() + timeout
        while not buf.endswith(mark):
            chunk = self._read(1)
            if chunk:
                buf += chunk
            elif time.monotonic() > end:
                self.close()
                raise NotResponding(f"The PortaPack stopped in the middle of a reply. {STUCK}")
        return bytes(buf)

    def read_reply(self, timeout: float) -> bytes:
        """Everything up to the prompt, without it."""
        buf = bytearray()
        now = time.monotonic()
        end, limit = now + timeout, now + max(60, 3 * timeout)
        while True:
            chunk = self._read(max(1, self._waiting()))
            now = time.monotonic()
            if chunk:
                buf += chunk
                end = now + timeout
                if buf.endswith(PROMPT):
                    # The same four bytes can be part of the output, so nothing may follow
                    # them. A few replies do not end their last line; wait longer there.
                    clean = len(buf) == len(PROMPT) or buf[-len(PROMPT) - 1] in b"\r\n"
                    if not self._more(0.004 if clean else 0.15):
                        return bytes(buf[: -len(PROMPT)])
            elif now > end:
                self.close()
                raise NotResponding(f"The PortaPack did not answer within {timeout:g} s. {STUCK}")
            if now > limit:
                self.close()
                raise Damaged("The PortaPack keeps sending without ending its reply.")

    def listen(self, seconds: float) -> str:
        """Collect what the device sends by itself. No command may be running."""
        buf = bytearray()
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            buf += self._read(max(1, self._waiting()))
        return buf.decode("latin-1").replace("\r\n", "\n")

    # Lines

    @staticmethod
    def check(line: str) -> bytes:
        """The firmware drops what does not fit, so a long path would name another file."""
        if not line or not line.isascii() or not line.isprintable():
            raise DeviceError("The shell takes printable ASCII only.")
        if len(line) > MAX_LINE:
            raise DeviceError(f"The command has {len(line)} characters and the firmware takes {MAX_LINE}. Use a shorter path.")
        if "  " in line:
            raise DeviceError("The shell joins double spaces, so a name with two in a row cannot be used.")
        if len(line.split()) - 1 > MAX_ARGS:
            raise DeviceError(f"The firmware takes at most {MAX_ARGS} words after a command.")
        return line.encode()

    def send(self, line: str) -> None:
        """Send a line and read its echo, so that what follows is the reply alone."""
        data = self.check(line)
        self._write(data + b"\r")
        got = self.read_until(b"\r\n", 5)
        if not got.endswith(data + b"\r\n"):
            self._drain()
            raise Damaged("The command was damaged on the way.")

    def command(self, line: str, timeout: float = 10) -> str:
        self.send(line)
        return self.read_reply(timeout).decode("latin-1").replace("\r\n", "\n").strip("\n")

    def send_blind(self, line: str) -> None:
        """Send a line without reading its echo, which may be mixed with other output."""
        self._write(self.check(line) + b"\r")

    def send_only(self, line: str) -> None:
        """For commands after which the shell does not come back."""
        self.send_blind(line)
        time.sleep(0.3)
        self.close()

    def write(self, data: bytes) -> None:
        self._write(data)
