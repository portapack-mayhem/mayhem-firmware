"""The PortaPack: one method for each thing the serial shell can do."""

from __future__ import annotations

import re
import struct
import tarfile
import threading
import time
import zlib
from collections.abc import Callable, Iterator
from contextlib import contextmanager
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

from . import policy
from .link import MAX_LINE, UPLOAD_BLOCK, Damaged, DeviceError, Link, NotResponding

BUTTONS = {"right": 1, "left": 2, "down": 3, "up": 4, "select": 5, "dfu": 6, "dial_left": 7, "dial_right": 8}
OLD_MAX_HZ = 2**31 - 1  # setfreq read a 32 bit number before the firmware that has txlock.
MENU_TITLES = {"Receive": "RX", "Transmit": "TX", "Transceiver": "TRX", "Utilities": "UTIL", "Debug": "DEBUG", "Games": "GAMES", "Settings": "SETTINGS"}

# Free memory, in bytes, below which opening an app is likely to stop the device with
# "Out of Memory". The largest apps need most of the memory of a device that just started.
LOW_MEMORY = 12_000

TX_RETRY = 5  # Seconds until the next try to close a transmitting app, if the device did not answer.

# Memory that can be read without a bus fault, which would stop the device.
READABLE = (
    (0x10000000, 0x10020000),  # local SRAM 0
    (0x10080000, 0x10092000),  # local SRAM 1
    (0x14000000, 0x14100000),  # SPI flash
    (0x18000000, 0x18004800),  # M0 subsystem SRAM
    (0x20000000, 0x20010000),  # AHB SRAM
    (0x40000000, 0x40014000),  # DMA, SDMMC, USB, LCD and others on AHB
    (0x40040000, 0x40047000),  # RTC domain, backup registers, CREG, event router
    (0x40050000, 0x40054000),  # clocks and resets
    (0x40080000, 0x4008A000),  # APB0
    (0x400A0000, 0x400A5000),  # APB1
    (0x400C0000, 0x400C8000),  # APB2
    (0x400E0000, 0x400E5000),  # APB3
    (0x400F4000, 0x400F8000),  # GPIO
)

INSTALLING = "The PortaPack is installing firmware. Keep its power on, do not press RESET, and call device_status in a minute."

SESSION_ENDS = {
    "hackrf": "The PortaPack is leaving Mayhem for HackRF mode. Press RESET on it to return.",
    "dfu": "The PortaPack is starting its DFU boot loader. Press RESET on it to return.",
    "sd_over_usb": "The SD card is now a USB drive, which replaces the serial port. Leave that screen on the device to return.",
}


@dataclass
class App:
    id: str
    name: str
    category: str


@dataclass
class Item:
    kind: str
    text: str
    focused: bool = False

    def __str__(self) -> str:
        return f"{'>' if self.focused else ' '} [{self.kind}] {self.text}"


def crc32_device(data: bytes, crc: int = 0) -> int:
    """The shell's crc32 takes the bits of a byte from the top, zlib from the bottom.

    Both ends are turned around, so that zlib can do the work. crc continues a sum."""
    turned = zlib.crc32(data.translate(_TURNED), _turn32(crc))
    return _turn32(turned)


_TURNED = bytes(int(f"{i:08b}"[::-1], 2) for i in range(256))


def _turn32(value: int) -> int:
    return int(f"{value:032b}"[::-1], 2)


def png(width: int, height: int, rgb: bytes, scale: int = 1) -> bytes:
    rows = []
    for y in range(height):
        row = rgb[y * width * 3 : (y + 1) * width * 3]
        if scale > 1:
            row = b"".join(row[x : x + 3] * scale for x in range(0, len(row), 3))
        rows.append((b"\0" + row) * scale)

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    head = struct.pack(">IIBBBBB", width * scale, height * scale, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(b"".join(rows), 6)) + chunk(b"IEND", b"")


def parse_apps(reply: str, known: set[str]) -> list[App]:
    """Read the reply to applist: "<id> <name> [RX]" on a line for each app.

    Older firmware forgets the tag and the line break of home, game and settings apps, so
    that several share a line. The ids that are known show where each one starts."""
    apps = []
    for line in reply.split("\n"):
        if line in ("", "ok"):
            continue
        m = re.fullmatch(r"(.*?) *\[([A-Z]+)\]", line)
        words, category = (m[1].split(), m[2]) if m else (line.split(), "OTHER")
        starts = [0]
        for i, word in enumerate(words):
            # At least one word of name follows an id, even if that word is also an id.
            if word in known and i - starts[-1] > 1:
                starts.append(i)
        for at, end in zip(starts, starts[1:] + [len(words)]):
            name = " ".join(words[at + 1 : end]) or words[at]
            apps.append(App(words[at], name, category if end == len(words) else "OTHER"))
    return apps


class PortaPack:
    def __init__(
        self,
        port: str | None = None,
        transmit: bool = False,
        admin: bool = False,
        tx_seconds: float = 120,
        idle_seconds: float = 120,
        lock_tx: bool = True,
    ):
        """tx_seconds: leave an app that can transmit this long after the last input to it.
        idle_seconds: let go of the port after this long without a command.
        lock_tx: lock the transmitter while connected. Without the right to transmit only."""
        self.link = Link(port)
        self.transmit = transmit
        self.admin = admin
        self.tx_seconds = tx_seconds
        self.idle_seconds = idle_seconds
        self.lock_tx = lock_tx and not transmit
        self.lock = threading.RLock()
        self.commands: set[str] = set()
        self.app: str | None = None  # The app this server opened last, if still open.
        self._info = ""
        self._apps: list[App] = []
        self._buffered = False
        self._uploads: dict[str, tuple[int, int]] = {}  # Path: checksum of the whole file, bytes copied.
        self._flashing: float | None = None  # When the installation of a firmware began.
        self._used = 0.0
        self._tx_open = False  # An app that can transmit may be open.
        self._tx_timer: threading.Timer | None = None
        self._idle_timer: threading.Timer | None = None
        self._urgent: list[None] = []  # One for each thread that waits to close the app.

    # Connection

    @contextmanager
    def _first(self) -> Iterator[None]:
        """Take the lock to stop something. Long waits and copies end early for it."""
        self._urgent.append(None)
        try:
            with self.lock:
                yield
        finally:
            self._urgent.pop()

    @property
    def locks_tx(self) -> bool:
        """The firmware can refuse to transmit. It came with the other fixes of the shell."""
        return "txlock" in self.commands

    def connect(self) -> None:
        with self.lock:
            if self._flashing and not self._installed(10):
                raise DeviceError(INSTALLING)
            if not self.link.is_open:
                self._info = self.link.open()
                try:
                    self._set_up()
                except DeviceError:
                    self.link.close()  # Or the next command would go on without the lock.
                    raise
            self._rest()

    def _set_up(self) -> None:
        self.commands = set(self.link.command("help").partition("Commands:")[2].split())
        self.app = None
        self._buffered = False
        # Messages the device sends by itself would end up inside replies.
        self.link.command("asyncmsg disable")
        if self.locks_tx and self.lock_tx:
            self._ok("txlock enable")

    def close(self) -> None:
        """Leave the device as a person expects to find it, and let go of the port."""
        with self._first():
            leave_app = self._tx_open
            self._end_tx_limit()
            if self._idle_timer:
                self._idle_timer.cancel()
                self._idle_timer = None
            if not self.link.is_open:
                return
            if self._flashing:
                self._flashing = None
                self.link.close()  # It takes no commands now.
                return
            try:
                if leave_app:
                    self.link.command("appstart -", 20)
                if self._buffered:
                    self.link.command("asyncmsg disable")
                if self.locks_tx and self.lock_tx:
                    self.link.command("txlock disable")
            except DeviceError:
                pass  # It is gone or frozen; the port is all that is left to release.
            self._buffered = False
            self.link.close()

    def _rest(self, seconds: float | None = None) -> None:
        """Note that the port is in use, and look again when it may be idle."""
        if seconds is None:
            self._used = time.monotonic()
        if self.idle_seconds and (seconds or self._idle_timer is None):
            self._idle_timer = threading.Timer(seconds or self.idle_seconds, self._idle)
            self._idle_timer.daemon = True
            self._idle_timer.start()

    def _idle(self) -> None:
        with self.lock:
            if threading.current_thread() is not self._idle_timer:
                return
            left = self._used + self.idle_seconds - time.monotonic()
            if self._tx_open or self._flashing:
                left = max(left, 1)  # The transmitting app has to be closed first, or the installation to end.
            if left > 0:
                self._rest(left)
            else:
                self.close()

    def _run(self, line: str, timeout: float = 10) -> str:
        with self.lock:
            self.connect()
            return self.link.command(line, timeout)

    def _ok(self, line: str, timeout: float = 10) -> str:
        """Run a command that ends with "ok" and return what came before that."""
        reply = self._run(line, timeout)
        if reply != "ok" and not reply.endswith("\nok"):
            raise DeviceError(f"'{line}' failed: {reply or 'no reply'}")
        return reply[:-2].strip("\n")

    def _need(self, name: str) -> None:
        self.connect()
        if name not in self.commands:
            raise DeviceError(f"This firmware has no '{name}' command. Update Mayhem.")

    # Status: info, systime, sysinfo, radioinfo, getres, getflash, getdevtype, rtcget, help

    def status(self) -> str:
        with self.lock:
            self.connect()
            title = self.title(self.screen())
            parts = [
                f"Screen: {title or 'home, or an app without a title'}",
                self._info,
                f"Type: {self._ok('getdevtype')}, screen {self._ok('getres')}" if "getdevtype" in self.commands else "",
                self._ok("getflash") if "getflash" in self.commands else "",
                self._run("rtcget"),
                f"System ticks: {self._run('systime')}",
                self._run("sysinfo").replace("M0 cpu%", "\0", 1).replace("M0 cpu%", "M4 cpu%").replace("\0", "M0 cpu%"),
                self._run("radioinfo"),
                "Transmitting: " + self._tx_state(),
            ]
            if self.link.legacy:
                parts.append("This firmware is 3.0.0 or older. Update it: starting apps over serial can crash it.")
            return "\n".join(p for p in parts if p)

    def _tx_state(self) -> str:
        if self.transmit:
            return "allowed"
        return "locked in the firmware" if self.locks_tx and self.lock_tx else "refused by this server"

    def memory(self) -> tuple[int, int]:
        """Free M0 memory in bytes: all of it, and the largest piece (0 if not reported)."""
        reply = self._run("sysinfo")
        free = re.search(r"M0 heap: *(\d+)", reply)
        largest = re.search(r"M0 largest: *(\d+)", reply)
        if not free:
            raise Damaged(f"Cannot read the free memory: {reply!r}")
        return int(free[1]), int(largest[1]) if largest else 0

    # Screen: accessibility_readall, accessibility_readcurr, screenframe, screenframeshort, screenshot

    def screen(self) -> list[Item]:
        items: list[Item] = []
        for line in self._ok("accessibility_readall").split("\n"):
            m = re.fullmatch(r"\[([^\]*]+)(\*?)\] ?(.*)", line)
            if m:
                items.append(Item(m[1], m[3].strip(), bool(m[2])))
            elif items and line.strip():
                items[-1].text += "\n" + line  # A text of several lines.
        if self.menu(items):
            self.app = None
            self._end_tx_limit()
        return [i for i in items if i.focused or (i.text and i.kind != "ImageButton")]

    def focused(self) -> str:
        reply = self._run("accessibility_readcurr")
        if reply.startswith("error"):
            raise DeviceError("The control that has the focus has no text. Use screenshot.")
        return reply.removesuffix("ok").strip()

    @staticmethod
    def title(items: list[Item]) -> str:
        """The status bar comes first, and starts with the title except on the home screen."""
        return items[0].text if items and items[0].kind == "Text" else ""

    @staticmethod
    def is_home(items: list[Item]) -> bool:
        return {"Receive", "Transmit"} <= {i.text for i in items if i.kind == "NewButton"}

    def menu(self, items: list[Item]) -> str | None:
        """The category of the tiles on a menu screen, None on other screens."""
        if self.is_home(items):
            return "HOME"
        title = self.title(items)
        return next((c for t, c in MENU_TITLES.items() if t == title or (len(title) >= 5 and t.startswith(title))), None)

    def resolution(self) -> tuple[int, int]:
        if "getres" not in self.commands:
            return 240, 320
        width, _, height = self._ok("getres").partition("x")
        return int(width), int(height)

    def screenshot(self, full_color: bool = False, scale: int = 1) -> bytes:
        with self.lock:
            self.connect()
            return self._again(lambda: self._screenshot(full_color, scale))

    def _screenshot(self, full_color: bool, scale: int) -> bytes:
        width, height = self.resolution()
        if full_color:
            try:
                rgb = bytes.fromhex(self._ok("screenframe", 20))
            except ValueError:
                raise Damaged("The picture was damaged on the way.") from None
        else:
            # A character for each pixel: 32 and two bits each of red, green and blue.
            # Spaces are black pixels, so this must not be stripped as text is.
            self.link.send("screenframeshort")
            reply = self.link.read_reply(20)
            pixels = reply[: height * (width + 2)].replace(b"\r\n", b"")
            rgb = b"".join(_COLORS[p & 127] for p in pixels)
        if len(rgb) != width * height * 3:
            raise Damaged("The picture was incomplete.")
        return png(width, height, rgb, scale)

    def screenshot_to_card(self) -> str:
        reply = self._run("screenshot", 20)
        if not reply.startswith("generated "):
            raise DeviceError(f"The device did not save a screenshot: {reply or 'is there an SD card?'}")
        return reply.removeprefix("generated ")

    @staticmethod
    def _again(ask: Callable, times: int = 3):
        while True:
            times -= 1
            try:
                return ask()
            except Damaged:
                if not times:
                    raise

    # Input: button, touch, keyboard

    def _guard(self) -> list[Item]:
        """Refuse input on a screen where it is not allowed, and return that screen."""
        items = self.screen()
        refusal = self._refusal(items)
        if refusal:
            raise DeviceError(f"{refusal} go_back and go_home still work.")
        return items

    def _refusal(self, items: list[Item]) -> str | None:
        """Why input on a screen is not allowed. If it is and can transmit, the limit starts."""
        title = self.title(items)
        buttons = frozenset(i.text for i in items if i.kind == "Button")
        locked = self.locks_tx and not self.transmit  # The firmware refuses, more reliably.
        refusal = policy.screen_refusal(title, self.app, self.transmit or locked, self.admin, buttons)
        if not refusal and self.transmit and policy.screen_refusal(title, self.app, False, True):
            self._start_tx_limit()
        return refusal

    def _landed(self, menu: str) -> list[Item]:
        """The screen after a tile of a menu was opened without knowing of which app it is."""
        items = self.screen()
        if self.menu(items):
            return items
        self.app = policy.RX_TWINS.get(self.title(items)) if menu == "RX" else None
        if self.transmit and menu in ("TX", "TRX"):
            self._start_tx_limit()
        refusal = self._refusal(items)
        if refusal:
            self.home()
            raise DeviceError(f"{refusal} It was closed again.")
        return items

    def _tile(self, items: list[Item]) -> App | None:
        """The app that "select" opens, if the focus is on its tile in a menu."""
        category = self.menu(items)
        name = next((i.text for i in items if i.focused and i.kind == "NewButton"), None)
        if not category or not name:
            return None
        same = [a for a in self.apps() if a.name == name]
        return next((a for a in same if a.category == category), None) or next((a for a in same if a.category == "OTHER"), None)

    def press(self, buttons: list[str]) -> list[Item]:
        with self.lock:
            for name in buttons:
                items = self._guard()  # The button before this one may have changed the screen.
                menu = self.menu(items) if name == "select" else None
                app = self._tile(items) if menu else None
                if app:
                    self._check_app(app)
                elif menu and not self.admin and any(i.focused and i.text in policy.ADMIN_TILES for i in items):
                    raise DeviceError("This restarts the device. The owner has to start the server with --allow-admin for it.")
                self._ok(f"button {BUTTONS[name]}", 20)
                if app and not self.menu(self.screen()):
                    self._opened(app)
                elif menu and not app:
                    self._landed(menu)
            return self.screen()

    def tap(self, x: int, y: int) -> list[Item]:
        with self.lock:
            self.connect()
            width, height = self.resolution()
            if not (0 <= x < width and 0 <= y < height):
                raise DeviceError(f"({x}, {y}) is outside the screen, which has {width} by {height} pixels.")
            items = self._guard()
            menu = self.menu(items) if y >= 16 else None  # Above is the status bar.
            if menu and not self.locks_tx and not self.transmit:
                raise DeviceError("Tiles cannot be tapped on this firmware, as they may open a transmitter. Use open_app or press.")
            if menu == "DEBUG" and not self.admin:
                raise DeviceError("Tiles of this menu cannot be tapped, as one restarts the device. Use press.")
            self._ok(f"touch {x} {y}")
            return self._landed(menu) if menu else self.screen()

    def type_text(self, text: str) -> list[Item]:
        try:
            keys = text.encode("ascii").hex().upper()
        except UnicodeEncodeError:
            raise DeviceError("The device only takes ASCII characters.") from None
        lost = "The open screen did not take all of the text. Open a text field or a keypad first; '>' marks the focus."
        step = (MAX_LINE - len("keyboard ")) // 2 * 2
        with self.lock:
            before = self._guard()
            focus = next((i for i in before if i.focused), None)
            # Buttons and lists take these two as "select", which may start anything.
            if focus and focus.kind not in ("TextEdit", "Widget") and set(text) & {" ", "\n"}:
                raise DeviceError(f"No text field has the focus: a space or line break would press '{focus.text}'. Use press for that.")
            for i in range(0, len(keys), step):
                if i:
                    self._guard()
                reply = self._run(f"keyboard {keys[i : i + step]}")
                if reply != "ok":
                    raise DeviceError(lost if "nothing took" in reply else f"Typing failed: {reply or 'no reply'}")
            items = self.screen()
            if items == before and not self.locks_tx:
                raise DeviceError(lost)  # Older firmware does not tell.
            return items

    def back(self) -> list[Item]:
        with self.lock:
            items = self.screen()
            if self.is_home(items):
                return items  # The same place opens the About screen here.
            self._ok("touch 10 8")
            return self.screen()

    def home(self) -> list[Item]:
        with self._first():
            self.connect()
            if self.link.legacy:
                for _ in range(8):
                    if self.is_home(items := self.back()):
                        return items
            # appstart closes what is open before it looks for the app, and "-" is none.
            self._run("appstart -", 20)
            items = self.screen()
            self.app = None
            self._end_tx_limit()
            return items

    def wait_for(self, text: str, seconds: float) -> tuple[bool, list[Item]]:
        end = time.monotonic() + seconds
        while True:
            items = self.screen()
            if text and any(text.lower() in i.text.lower() for i in items):
                return True, items
            left = end - time.monotonic()
            if left <= 0:
                return False, items
            time.sleep(min(0.3, left))

    # Apps: applist, appstart

    def apps(self, refresh: bool = False) -> list[App]:
        with self.lock:
            if refresh or not self._apps:
                reply = self._ok("applist", 30)
                known = set(policy.INTERNAL_APPS)
                if not self.locks_tx:
                    known |= {name.rpartition(".")[0] for name in self.list_dir("/APPS") if name.lower().endswith((".ppma", ".ppmp"))}
                self._apps = parse_apps(reply, known)
            return self._apps

    def find_app(self, name: str) -> App:
        wanted = name.strip().lower()
        apps = self.apps()
        for key in (lambda a: a.id, lambda a: a.name):
            found = [a for a in apps if key(a).lower() == wanted]
            if len(found) == 1:
                return found[0]
            if found:
                raise DeviceError(f"Several apps are called '{name}'. Use the id: {', '.join(a.id for a in found)}")
        near = [a.id for a in apps if wanted and (wanted in a.id.lower() or wanted in a.name.lower())]
        raise DeviceError(f"No app is called '{name}'." + (f" Similar: {', '.join(near)}" if near else " list_apps shows them."))

    def check_app(self, name: str) -> None:
        self._check_app(self.find_app(name))

    def _check_app(self, app: App) -> None:
        refusal = policy.app_refusal(app.id, app.category, self.transmit, self.admin)
        if refusal:
            raise DeviceError(refusal)
        if app.id in policy.UNREADABLE_APPS and not self.locks_tx:
            raise DeviceError(f"Reading the screen of '{app.id}' stops this firmware. Update Mayhem to use it from here.")

    def _opened(self, app: App) -> None:
        self.app = app.id
        if policy.can_transmit(app.id, app.category):
            self._start_tx_limit()
        else:
            self._end_tx_limit()

    def open_app(self, name: str) -> list[Item]:
        with self.lock:
            self.connect()
            app = self.find_app(name)
            self._check_app(app)
            if self.link.legacy:
                raise DeviceError(
                    "On firmware 3.0.0 and older, starting an app over serial can crash the device. "
                    "Update Mayhem, or open the app from the menus with press."
                )
            self.home()  # What the open app holds is free again after this.
            free, largest = self.memory()
            if (largest or free) < LOW_MEMORY:
                raise DeviceError(
                    f"Only {largest or free} bytes of memory are free, so '{app.id}' could stop the device. "
                    "Restart the PortaPack first."
                )
            reply = self._run(f"appstart {app.id}", 30)
            if not reply.endswith("ok"):
                raise DeviceError(
                    f"'{app.id}' did not start. Its file in /APPS may be from another firmware version. "
                    "Older firmware also cannot start standalone apps (.ppmp) this way; use press for those."
                )
            self._opened(app)
            try:
                return self.screen()
            except NotResponding as e:
                raise NotResponding(f"'{app.id}' stopped the device while it opened. {e}") from e

    # Limit on transmitting

    def _start_tx_limit(self) -> None:
        self._end_tx_limit()
        self._tx_open = True
        if self.tx_seconds:
            self._close_tx_in(self.tx_seconds)

    def _close_tx_in(self, seconds: float) -> None:
        self._tx_timer = threading.Timer(seconds, self._tx_over)
        self._tx_timer.daemon = True
        self._tx_timer.start()

    def _end_tx_limit(self) -> None:
        self._tx_open = False
        if self._tx_timer:
            self._tx_timer.cancel()
            self._tx_timer = None

    def _tx_over(self) -> None:
        with self._first():
            if threading.current_thread() is not self._tx_timer:
                return  # There was new input while this waited for its turn.
            try:
                self.home()
            except DeviceError:
                self._close_tx_in(TX_RETRY)  # It may still transmit, so this goes on until it works.

    # Radio: setfreq, sendpocsag, sendflex, txlock

    def tune(self, hz: int) -> str:
        with self.lock:
            self.connect()
            if hz <= 0 or (hz > OLD_MAX_HZ and not self.locks_tx):
                raise DeviceError(
                    f"This firmware takes 1 to {OLD_MAX_HZ} Hz over serial. Newer firmware has no such limit."
                    if hz > 0
                    else "The frequency has to be above 0 Hz."
                )
            if hz > 7_250_000_000:
                raise DeviceError("The HackRF reaches 7250 MHz at most.")
            self._guard()
            self._ok(f"setfreq {hz}")
            # The app gets this as a message, a moment after the reply.
            end = time.monotonic() + 1.5
            while True:
                m = re.search(r"receiver_model\.target_frequency: *(\d+)", self._run("radioinfo"))
                if m and int(m[1]) == hz:
                    return f"The receiver is at {hz} Hz."
                if time.monotonic() > end:
                    at = m[1] if m else "an unknown frequency"
                    raise DeviceError(f"The app that is open did not follow: the receiver is at {at} Hz. Set it on the screen.")
                time.sleep(0.05)

    def _may_transmit(self) -> None:
        if not self.transmit:
            raise DeviceError("Transmitting is not allowed. The owner has to start the server with --allow-transmit.")

    def _send_message(self, line: str, data: bytes) -> str:
        """For commands that answer "send <n> bytes" and then take that many."""
        self.link.send(line)
        if data:
            first = self.link.read_until(b"\n", 5).decode("latin-1").strip()
            m = re.fullmatch(r"send (\d+) bytes", first)
            if not m:
                raise DeviceError(f"'{line}' failed: {(first + ' ' + self.link.read_reply(5).decode('latin-1')).strip()}")
            if int(m[1]) > len(data):
                self.link.close()
                raise Damaged("The device asks for more than was announced.")
            self.link.write(data[: int(m[1])])  # Any more would be read as commands.
        return self.link.read_reply(20).decode("latin-1").strip()

    def send_pocsag(self, address: int, message: str, baud: int, kind: int, function: str, inverted: bool) -> str:
        self._may_transmit()
        data = message.encode("ascii", "replace")
        with self.lock:
            self.connect()
            limit = 80 if self.locks_tx else 30
            if len(data) > limit:
                raise DeviceError(f"This firmware sends at most {limit} characters in a POCSAG message.")
            line = f"sendpocsag {address} {len(data)} {baud} {kind} {function} {'I' if inverted else 'S'}"
            reply = self._send_message(line, data)
            if "error starting pocsagtx" in reply:
                raise DeviceError("sendpocsag does not work in this firmware: it looks for an app that was renamed. Update Mayhem.")
            return self._sent(reply, line, "pocsag_tx")

    def send_flex(self, capcode: int, message: str, kind: int) -> str:
        self._may_transmit()
        data = message.encode("ascii", "replace")
        with self.lock:
            self.connect()
            if not self.locks_tx:
                self.open_app("flex_tx")  # Older firmware drops the message if it is not open.
                time.sleep(1)
            line = f"sendflex {capcode} {kind} {len(data)}"
            return self._sent(self._send_message(line, data), line, "flex_tx")

    def _sent(self, reply: str, line: str, app: str) -> str:
        if not reply.endswith("ok"):
            raise DeviceError(f"'{line}' failed: {reply or 'no reply'}")
        self.app = app
        self._start_tx_limit()
        time.sleep(0.5)
        items = self.screen()
        return "The device took the message. The screen now:\n" + "\n".join(map(str, items))

    # Decoded messages: asyncmsg

    def messages(self, seconds: float) -> str:
        """What BLE Rx, POCSAG and FLEX RX decoded, waiting for the first of it if needed."""
        with self.lock:
            self.connect()
            if not self.locks_tx:
                # Older firmware can only send at any moment, so nothing else may run then.
                self.link.send_blind("asyncmsg enable")
                heard, end = "", time.monotonic() + seconds
                while (left := end - time.monotonic()) > 0 and not self._urgent:
                    heard += self.link.listen(min(0.3, left))
                self.link.send_blind("asyncmsg disable")
                heard += self.link.read_reply(10).decode("latin-1").replace("\r\n", "\n")
                lines = heard.replace("ch> ", "").split("\n")
                return "\n".join(n for n in lines if n not in ("", "ok", "asyncmsg enable", "asyncmsg disable"))
            self._ok("asyncmsg buffer")  # Each time, as BLE RX turns it off when it opens.
            self._buffered = True
        end = time.monotonic() + seconds
        while True:  # Without the lock, so that other tools work meanwhile.
            got = self._ok("asyncmsg read")
            if got or time.monotonic() > end:
                return got
            time.sleep(0.3)

    def why_no_messages(self) -> str:
        """BLE Rx of older firmware sends nothing before a box on its screen is checked."""
        if not self.locks_tx and any(i.text == "USB Log unchecked" for i in self.screen()):
            return "BLE Rx only sends messages while 'USB Log' is checked on its screen."
        return ""

    # Clock, position, sensors, notifications: rtcset, gotgps, gotorientation, gotenv, gotlight, notif

    def set_clock(self, when: datetime) -> str:
        self._ok(f"rtcset {when.year} {when.month} {when.day} {when.hour} {when.minute} {when.second}")
        return self._run("rtcget")

    def send_gps(self, lat: float, lon: float, altitude: int, speed: int, satellites: int) -> None:
        self._ok(f"gotgps {lat:.6f} {lon:.6f} {altitude} {speed} {satellites}")

    def send_orientation(self, angle: int, tilt: int) -> None:
        self._ok(f"gotorientation {angle} {tilt}")

    def send_environment(self, temperature: float, humidity: float, pressure: float) -> None:
        self._ok(f"gotenv {temperature:.1f} {humidity:.1f} {pressure:.1f}")

    def send_light(self, lux: int) -> None:
        self._ok(f"gotlight {lux}")

    def notify(self, title: str, message: str, icon: int, app: str) -> None:
        self._need("notif")

        def one_line(text: str, limit: int) -> bytes:
            data = " ".join(text.split()).encode("ascii", "replace")
            if not data or len(data) >= limit:
                raise DeviceError(f"The title takes 1 to 47 characters and the message 1 to 297; one has {len(data)}.")
            return data + b"\r"

        title_bytes, message_bytes = one_line(title, 48), one_line(message, 298)
        with self.lock:
            self.link.send(f"notif {icon} {app}".strip())
            self.link.read_until(b"<CR>\r\n", 5)
            self.link.write(title_bytes)
            self.link.read_until(b"<CR>\r\n", 5)
            self.link.write(message_bytes)
            if not self.link.read_reply(10).strip().endswith(b"ok"):
                raise DeviceError("The device did not take the notification.")

    # SD card: ls, filesize, fopen, fseek, ftell, fread, frb, fwrite, fwb, ftruncate, fsync, fclose, crc32, mkdir, unlink

    @staticmethod
    def path(path: str) -> str:
        return "/" + path.strip().strip("/")

    def list_dir(self, path: str) -> list[str]:
        path = self.path(path)
        names = [n for n in self._run(f"ls {path}", 30).split("\n") if n]
        if not names and path != "/":
            self.size(path)  # Fails if there is no such folder.
        return names

    def list_sizes(self, path: str) -> list[str]:
        base = self.path(path).rstrip("/")
        lines = []
        for name in self.list_dir(path)[:200]:
            if not name.endswith("/"):
                try:
                    self.link.check(f"filesize {base}/{name}")
                except DeviceError:
                    name += "  (no size: the path is too long, or not ASCII)"
                else:
                    name += f"  {self.size(f'{base}/{name}')} bytes"
            lines.append(name)
        return lines

    def size(self, path: str) -> int:
        reply = self._run(f"filesize {self.path(path)}")
        m = re.fullmatch(r"(\d+)\nok", reply)
        if not m:
            raise DeviceError(f"{self.path(path)}: {reply.partition(': ')[2] or reply}")
        return int(m[1])

    def _open(self, path: str) -> None:
        reply = self._run(f"fopen {path}")
        if reply == "file already open":  # Left by a program that stopped half way.
            self._run("fclose")
            reply = self._run(f"fopen {path}")
        if reply != "ok":
            raise DeviceError(f"Cannot open {path}: {reply}")

    def _close(self) -> None:
        if self.link.is_open:
            self.link.command("fclose")

    def read(self, path: str, offset: int = 0, size: int | None = None) -> bytes:
        """Part of a file. An offset below 0 counts from the end."""
        path = self.path(path)
        with self.lock:
            total = self.size(path)  # fopen makes a file that is missing, so ask first.
            start = max(0, total + offset) if offset < 0 else min(offset, total)
            left = total - start if size is None else min(size, total - start)
            if left <= 0:
                return b""  # A size of 0 or less must not reach the device.
            self._open(path)
            try:
                self._ok(f"fseek {start}")
                data = bytearray()
                while left:
                    block = min(left, 65536)
                    self.link.send(f"frb {block}")
                    data += self.link.read_exact(block)
                    self.link.read_reply(5)
                    left -= block
                return bytes(data)
            finally:
                self._close()

    def write(self, path: str, data: bytes, append: bool = False) -> None:
        path = self.path(path)
        with self.lock:
            before = self.size(path) if append and self._exists(path) else 0
            self._open(path)
            try:
                if append:
                    self._ok(f"fseek {before}")
                else:
                    self._ok("fseek 0")
                    self._ok("ftruncate")
                for i in range(0, len(data), UPLOAD_BLOCK):
                    self._send_block(path, data[i : i + UPLOAD_BLOCK])
                self._ok("fsync")
                at = int(self._ok("ftell"))
            finally:
                self._close()
            if at != before + len(data):
                raise DeviceError(f"{path} is incomplete: {at - before} of {len(data)} bytes. The SD card may be full.")

    def _send_block(self, path: str, block: bytes) -> None:
        reply = self._send_message(f"fwb {len(block)}", block)
        if reply != "ok":
            raise DeviceError(f"Writing {path} failed: {reply or 'no reply'}")

    def _exists(self, path: str) -> bool:
        try:
            self.size(path)
            return True
        except (NotResponding, Damaged):
            raise
        except DeviceError:
            return False

    def crc(self, path: str) -> int:
        path = self.path(path)
        reply = self._run(f"crc32 {path}", 20 + self.size(path) / 50_000)
        m = re.search(r"CRC32: 0x([0-9A-Fa-f]{1,8})", reply)
        if not m:
            raise DeviceError(f"No checksum of {path}: {reply}")
        return int(m[1], 16)

    def download(self, path: str, target: Path, seconds: float = 45) -> tuple[int, int]:
        """Copy a file to this computer. Returns the bytes copied so far and its size.

        A long copy stops after some seconds, as clients give up on slow tools. Its part stays
        next to the target, and the next call goes on from there."""
        if target.exists():
            raise DeviceError(f"{target} exists. Choose another name.")
        part = target.with_name(target.name + ".part")
        with self.lock:
            total = self.size(path)
            done = part.stat().st_size if part.exists() else 0
            if done > total:
                raise DeviceError(f"{part} belongs to another file. Remove it or choose another name.")
            end = time.monotonic() + seconds
            with part.open("ab") as f:
                while done < total:
                    data = self.read(path, done, 262144)
                    f.write(data)
                    done += len(data)
                    if (time.monotonic() > end or self._urgent) and done < total:
                        return done, total
        while self._urgent:
            time.sleep(0.01)  # The checksum of a large file takes long too.
        with self.lock:
            if total and self.crc(path) != crc32_device(part.read_bytes()):
                part.unlink()
                raise Damaged(f"{path} was damaged on the way, or it changed meanwhile. Try again.")
            part.rename(target)
            return total, total

    def upload(self, path: str, data: bytes, seconds: float = 30) -> bool:
        """Copy data to a file. Returns whether it is complete and checked.

        Like a download, a long copy stops after some seconds and the next call goes on."""
        path = self.path(path)
        crc = crc32_device(data)
        with self.lock:
            known, done = self._uploads.pop(path, (crc, 0))
            if known != crc or (done and (not self._exists(path) or self.size(path) != done)):
                done = 0
            if not data:
                self.write(path, data)
                return True
            end = time.monotonic() + seconds
            while done < len(data):
                block = data[done : done + 262144]
                self.write(path, block, append=done > 0)
                done += len(block)
                self._uploads[path] = (crc, done)
                if time.monotonic() > end or self._urgent:
                    return False
            self._uploads.pop(path, None)
            if self.crc(path) != crc:
                raise Damaged(f"{path} was damaged on the way. Upload it again.")
            if path.upper().startswith("/APPS/"):
                self._apps = []
            return True

    def make_dir(self, path: str) -> None:
        reply = self._run(f"mkdir {self.path(path)}")
        if reply not in ("ok", "directory already exists."):
            raise DeviceError(f"Cannot make {self.path(path)}: {reply}")

    def delete(self, path: str) -> None:
        self._ok(f"unlink {self.path(path)}")
        if self.path(path).upper().startswith("/APPS/"):
            self._apps = []

    # Administration: reboot, hackrf, dfu, sd_over_usb, exit, flash, pmemreset, settingsreset,
    # read_memory, write_memory, cpld_info, cpld_read, cpld_write

    def _may_administer(self) -> None:
        if not self.admin:
            raise DeviceError("The owner has to start the server with --allow-admin for this.")

    def _come_back(self, seconds: float) -> bool:
        """Wait for the device after it restarted."""
        self.link.close()
        time.sleep(1.5)  # The old port has to go away first.
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                self.connect()
                return True
            except DeviceError:
                time.sleep(0.5)
        return False

    def reboot(self) -> str:
        self._may_administer()
        with self.lock:
            self.home()
            self.link.send_only("reboot")
            if not self._come_back(20):
                raise NotResponding("The PortaPack did not come back in 20 s. Press RESET on it.")
            return "The PortaPack restarted."

    def switch(self, mode: str) -> str:
        self._may_administer()
        with self.lock:
            self.connect()
            self.link.send_only(mode)
            return SESSION_ENDS[mode]

    def flash(self, path: str) -> str:
        self._may_administer()
        path = self.path(path)
        if not path.lower().endswith((".bin", ".ppfw.tar")):
            raise DeviceError("The firmware has to be a .bin or .ppfw.tar file on the SD card.")
        with self.lock:
            self._check_firmware(path)
            self.home()
            self.link.send(f"flash {path}")
            self._flashing = time.monotonic()
            if not self._installed(45):
                return INSTALLING
            return f"The PortaPack restarted.\n{self._info}"

    def _check_firmware(self, path: str) -> None:
        """Refuse a file for another board or a part of one.

        The device replaces the apps on the card before it looks at the firmware in a package,
        and a HackRF Pro would accept the smaller firmware of a HackRF One."""
        self._need("getdevtype")
        m = re.search(r"ALLOWEDRUNTIME:(\d+)", self._run("getflash"))
        if not m:
            raise DeviceError("The device does not tell which firmware it takes.")
        # A PortaRF has a larger flash than a PortaPack and also runs the firmware of one.
        largest = int(m[1])
        sizes = [largest] if self._ok("getdevtype") == "HPRO" else list(range(1, largest + 1))
        total, images, at = self.size(path), [], 0
        if path.lower().endswith(".bin"):
            images.append(total)
        else:
            while (head := self.read(path, at, 512)).strip(b"\0"):
                try:
                    entry = tarfile.TarInfo.frombuf(head, "latin-1", "strict")
                except tarfile.HeaderError as e:
                    raise DeviceError(f"{path} is damaged or not a firmware package: {e}") from e
                if entry.name.endswith(".bin"):
                    images.append(entry.size)
                at += 512 + (entry.size + 511) // 512 * 512
            if len(head) < 512:
                raise DeviceError(f"{path} is incomplete. Upload it again.")
        if len(images) != 1 or images[0] not in [n << 20 for n in sizes]:
            wanted = " or ".join(map(str, sizes))
            raise DeviceError(f"{path} is not for this board: it needs one firmware of {wanted} MiB, and this has {images} bytes.")

    def _installed(self, seconds: float) -> bool:
        """Follow an installation. True once the device is back, False if it still runs.

        The shell only comes back if it failed. If not, the device restarts and the port goes away."""
        reply = ""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                reply += self.link.listen(0.5)
            except DeviceError:
                self._flashing = None
                if not self._come_back(30):
                    raise NotResponding("The PortaPack restarted, but its serial port did not come back. Look at its screen.") from None
                return True
            if "ch> " in reply:
                self._flashing = None
                reason = reply.replace("ch> ", "").strip()
                raise DeviceError(f"The firmware was not installed: {reason}. With a package, the apps on the card may be replaced already.")
        if time.monotonic() > self._flashing + 600:
            self._flashing = None
            self.link.close()
            raise NotResponding("The PortaPack did not restart within 10 minutes. Look at its screen.")
        return False

    def reset_settings(self, apps_only: bool) -> str:
        self._may_administer()
        with self.lock:
            return self._ok("settingsreset yes" if apps_only else "pmemreset yes", 30) or "Done."

    @staticmethod
    def _address(address: int, size: int) -> None:
        if not any(low <= address and address + size <= high for low, high in READABLE):
            raise DeviceError(f"0x{address:08X} is not mapped to memory or a peripheral. Using it would stop the device.")

    def read_memory(self, address: int, words: int) -> str:
        self._may_administer()
        if address % 4:
            raise DeviceError("The address has to be a multiple of 4.")
        self._address(address, words * 4)
        with self.lock:
            rows = []
            for i in range(words):
                value = int(self._run(f"read_memory 0x{address + i * 4:08X}"), 16)
                rows.append(f"0x{address + i * 4:08X}: 0x{value:08X}")
            return "\n".join(rows)

    def write_memory(self, address: int, value: int, size: int) -> None:
        self._may_administer()
        if size == 4 and address % 4:
            raise DeviceError("The address of a word has to be a multiple of 4.")
        if not 0 <= value < 1 << (8 * size):
            raise DeviceError(f"The value does not fit in {size} byte(s).")
        self._address(address, size)
        self._ok(f"write_memory 0x{address:08X} 0x{value:0{size * 2}X}")

    def cpld(self, action: str, target: str, memory: str, path: str) -> str:
        self._may_administer()
        line = {
            "info": f"cpld_info {target}",
            "read": f"cpld_read {target} {memory}",
            "write": f"cpld_write {target} {memory} {self.path(path)}",
        }[action]
        with self.lock:
            if action == "write":
                if (target, memory) != ("portapack", "eeprom"):
                    raise DeviceError("The firmware can only write the eeprom of the portapack CPLD.")
                self.size(path)
            self.connect()
            self.link.send(line)
            if target == "hackrf":
                return self.link.read_reply(60).decode("latin-1").replace("\r\n", "\n").strip()
            # These restart the device at the end, so there may be no prompt after the text.
            text = ""
            for _ in range(60):
                try:
                    text += self.link.listen(1)
                except DeviceError:
                    break
                if text.endswith("ch> "):
                    return text.removesuffix("ch> ").strip()
            back = self._come_back(20)
            return text.strip() + ("\nThe PortaPack restarted." if back else "\nThe PortaPack restarts now. If it does not, press RESET.")

    def command(self, line: str) -> str:
        """Any shell command as it is, for those that need no data after the line."""
        self._may_administer()
        name = line.split()[0] if line.split() else ""
        self.connect()
        if name in ("fwb", "frb", "sendpocsag", "sendflex", "notif", "txlock", "asyncmsg"):
            raise DeviceError(f"'{name}' has a tool of its own.")
        if name == "fread" and not re.fullmatch(r"fread [1-9]\d{0,4}", line.strip()):
            raise DeviceError("fread takes a size from 1 to 99999.")  # Others can crash older firmware.
        if name in ("flash", "cpld_info", "cpld_read", "cpld_write", "reboot", "appstart"):
            raise DeviceError(f"Use the tool for '{name}', which also handles what happens after it.")
        if name in SESSION_ENDS:
            return self.switch(name)
        if name == "exit" and not self.locks_tx:
            raise DeviceError("exit ends the shell of this firmware until the device restarts.")
        with self.lock:
            if name in ("button", "touch", "keyboard"):
                self._guard()
            return self._run(line, 60)


_COLORS = [bytes((((v - 32) >> shift) & 3) * 85 for shift in (4, 2, 0)) for v in range(128)]
