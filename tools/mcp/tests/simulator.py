"""A PortaPack for the tests: its serial shell on a pseudo terminal.

It copies what the firmware does with too long lines, missing files, binary transfers and
so on (firmware/application/shell.cpp and usb_serial_shell*.cpp), for the firmware before
and after the changes that came with txlock."""

from __future__ import annotations

import os
import pty
import threading
import time
import tty

from mayhem_mcp.device import crc32_device

OLD = (
    "help exit info systime reboot dfu hackrf sd_over_usb flash screenshot screenframe screenframeshort write_memory "
    "read_memory button touch keyboard ls unlink mkdir filesize fopen fseek fclose ftruncate fsync ftell fread frb fwrite "
    "fwb crc32 rtcget rtcset cpld_info cpld_read cpld_write accessibility_readall accessibility_readcurr applist appstart "
    "gotgps gotorientation gotenv gotlight sysinfo radioinfo pmemreset settingsreset sendpocsag sendflex asyncmsg setfreq "
    "getres getflash getdevtype notif"
).split()

APPS = [
    ("recon", "Recon", "HOME"),
    ("remote", "Remote", "HOME"),
    ("audio", "Audio", "RX"),
    ("pocsag", "POCSAG", "RX"),
    ("blerx", "BLE Rx", "RX"),
    ("rtty_rx", "RTTY", "RX"),
    ("dab_rx", "DAB+ RX", "RX"),
    ("rtty_tx", "RTTY", "TX"),
    ("pocsag_tx", "POCSAG TX", "TX"),
    ("flex_tx", "FLEX TX", "TX"),
    ("jammer", "Jammer", "TX"),
    ("sd_wipe", "Wipe SDCard", "UTIL"),
    ("snake", "Snake", "GAMES"),
    ("notepad", "Notepad", "UTIL"),
]
TITLES = {"jammer": "Jammer TX", "sd_wipe": "Wipe SD Card", "audio": "Audio RX", "pocsag": "POCSAG RX", "rtty_rx": "RTTY", "rtty_tx": "RTTY", "pocsag_tx": "POCSAG TX"}
MENUS = {"Receive": "RX", "Transmit": "TX", "Utilities": "UTIL"}


class Simulator:
    def __init__(self, new: bool = True):
        self.new = new
        self.files: dict[str, bytes] = {"/LOGS/POCSAG.TXT": b"one\r\nch> two\r\nthree\r\n"}
        for app in ("remote", "rtty_rx", "rtty_tx", "pocsag_tx", "jammer", "sd_wipe", "snake"):
            self.files[f"/APPS/{app}.ppma"] = b"x"
        self.width, self.height = 20, 10
        self.app: str | None = None
        self.menu: str | None = None
        self.focus = 0
        self.frequency = 0
        self.free = 30000
        self.txlock = False
        self.lines: list[str] = []  # Every command that arrived.
        self.sent: list[tuple[str, bytes]] = []
        self.messages: list[str] = []
        self.text_field = False  # The keyboard screen is open.
        self.typed = ""
        self.pressed = 0  # How often a key pressed the focused control instead.
        self.frozen = False
        self.alive = True
        self.garble = ""  # The command whose echo to damage once.
        self.damage = 0  # How many of the next downloads to damage.
        self.open_file: tuple[str, int] | None = None
        self.board = "PORTAPACK"
        self.flash_works = True
        self.restarted = lambda port: None
        self._input = bytearray()
        self._plug_in()
        threading.Thread(target=self._shell, daemon=True).start()

    def _plug_in(self) -> None:
        self.master, slave = pty.openpty()
        tty.setraw(slave)
        self.port = os.ttyname(slave)
        os.close(slave)  # Or this program would be the one that has the port.

    # Bytes

    def _get(self, size: int = 1) -> bytes:
        while len(self._input) < size:
            try:
                self._input += os.read(self.master, 4096)
            except OSError:
                time.sleep(0.01)  # No client has it open.
        data = bytes(self._input[:size])
        del self._input[:size]
        while self.frozen:
            time.sleep(0.05)
        return data

    def put(self, data: bytes | str) -> None:
        data = data.encode("latin-1") if isinstance(data, str) else data
        while data:
            data = data[os.write(self.master, data[:512]) :]

    def say(self, *lines: str) -> None:
        self.put("".join(line + "\r\n" for line in lines))

    # Shell

    def _shell(self) -> None:
        while self.alive:
            self.put("ch> ")
            self._run(self._line())

    def _line(self) -> str:
        line, too_long = b"", False
        while (c := self._get()) != b"\r":
            if c < b" ":
                continue
            if len(line) < 63:
                line += c
                self.put(c)
            else:
                too_long = True
        if self.garble and line.decode("latin-1") == self.garble:
            self.garble = ""
            self.put("?")
        self.put("\r\n")
        if too_long and self.new:
            self.say("error, line too long")
            return ""
        return line.decode("latin-1")

    def _run(self, line: str) -> None:
        name, *args = line.split() or [""]
        if not name:
            return
        self.lines.append(line)
        if len(args) > 6:
            self.say("too many arguments")
            return
        known = name in OLD or (self.new and name == "txlock")
        run = getattr(self, "do_" + name, None)
        if not known:
            self.say(f"{name} ?")
        elif run:
            run(*args)
        else:
            self.say("ok")

    def do_help(self) -> None:
        self.say("Commands: " + " ".join(OLD + ["txlock"] * self.new) + " ")

    def do_info(self) -> None:
        self.say("Mayhem Version:   test", "USB RX Packet:    512")

    def do_exit(self) -> None:
        if self.new:
            self.say("ok")
        else:
            self.put("\r\nlogout")
            self.alive = False

    def do_systime(self) -> None:
        self.say("1234")

    def do_sysinfo(self) -> None:
        self.say(f"M0 heap: {self.free}", *([f"M0 largest: {self.free}"] * self.new), "M0 stack: 9", "uptime: 1")

    def do_radioinfo(self) -> None:
        self.say(f"receiver_model.target_frequency: {self.frequency}", "transmitter_model.target_frequency: 1")

    def do_getres(self) -> None:
        self.say(f"{self.width}x{self.height}", "ok")

    def do_getdevtype(self) -> None:
        self.say(self.board, "ok")

    def do_getflash(self) -> None:
        self.say(*{"HPRO": ("ALLOWEDFW:4", "ALLOWEDRUNTIME:4", "CURRENT:3"), "PORTARF": ("ALLOWEDFW:2", "ALLOWEDRUNTIME:2", "CURRENT:1")}.get(
            self.board, ("ALLOWEDFW:2", "ALLOWEDRUNTIME:1", "CURRENT:1")), "ok")  # fmt: skip

    def do_flash(self, *path: str) -> None:
        self.say("Flashing started")
        time.sleep(0.8)
        if not self.flash_works:
            self.say("error")
            return
        old = self.master
        self._plug_in()
        self.restarted(self.port)
        os.close(old)

    def do_rtcget(self) -> None:
        self.say("Current time: 2027-01-01 00:00:00")

    # Screen

    def _tiles(self) -> list[str]:
        if self.menu is None:
            return list(MENUS)
        return [n for _, n, c in APPS if c == MENUS[self.menu]]

    def do_accessibility_readall(self) -> None:
        if self.text_field:
            self.say("[Text] Text entry", "[Button] OK")
            if self.typed or self.new:
                self.say(f"[TextEdit*] {self.typed}")
        elif self.app:
            title = TITLES.get(self.app) or next(n for i, n, _ in APPS if i == self.app)
            self.say(f"[Text] {title}", "[ImageButton] ", "[FrequencyField*] 100", "[Text] first", "second")
            if self.app == "blerx":
                self.say("[Checkbox] USB Log unchecked")
        else:
            if self.menu:
                self.say(f"[Text] {self.menu}")
            for i, tile in enumerate(self._tiles()):
                self.say(f"[NewButton{'*' if i == self.focus else ''}] {tile}")
        self.say("ok")

    def do_screenframeshort(self) -> None:
        row = " " * (self.width - 1) + chr(32 + 0b110000)
        self.say(*[row] * self.height, "", "ok")

    def do_screenframe(self) -> None:
        self.say(*["0000FF" * self.width] * self.height, "ok")

    def do_button(self, number: str) -> None:
        if number == "3":
            self.focus += 1
        elif number == "5" and not self.app:
            tile = self._tiles()[self.focus]
            if self.menu is None:
                self.menu, self.focus = tile, 0
            else:
                self.app = next(i for i, n, c in APPS if n == tile and c == MENUS[self.menu])
        self.say("ok")

    def do_touch(self, x: str, y: str) -> None:
        if (x, y) == ("10", "8"):
            if self.app:
                self.app = None
            else:
                self.menu = None
            self.focus = 0
        elif not self.app and self.menu and int(y) >= 16:  # A tile for each 32 pixels.
            tile = self._tiles()[(int(y) - 16) // 32]
            self.app = next(i for i, n, c in APPS if n == tile and c == MENUS[self.menu])
        self.say("ok")

    def do_keyboard(self, keys: str) -> None:
        ignored = 0
        for key in bytes.fromhex(keys):
            if self.text_field and 0x20 <= key <= 0x7E:
                self.typed += chr(key)
            elif not self.text_field and key in b" \n":
                self.pressed += 1
            else:
                ignored += 1
        self.say(f"error, nothing took {ignored} of the keys" if ignored and self.new else "ok")

    # Apps

    def do_applist(self) -> None:
        for app, name, category in APPS:
            tag = f"[{category}]\r\n" if self.new or category in ("RX", "TX", "TRX", "UTIL", "DEBUG") else ""
            self.put(f"{app} {name} {tag}")
        self.say("ok")

    def do_appstart(self, app: str) -> None:
        self.app, self.menu, self.focus = None, None, 0
        if any(app == i for i, _, _ in APPS):
            self.app = app
        self.say("ok" if self.app else "error")

    def do_setfreq(self, hz: str) -> None:
        if self.app == "audio":
            self.frequency = int(hz)
        elif self.new:
            self.say("error, the open app takes no frequency")
            return
        self.say("ok")

    def do_txlock(self, state: str) -> None:
        self.txlock = state == "enable"
        self.say("ok")

    def _page(self, app: str, line: str, size: str) -> None:
        self.say(f"send {size} bytes")
        self.sent.append((line, self._get(int(size))))
        if self.new:
            self.app = app
        self.say("ok")

    def do_sendpocsag(self, address: str, size: str, *rest: str) -> None:
        self._page("pocsag_tx", " ".join([address, *rest]), size)

    def do_sendflex(self, capcode: str, kind: str, size: str) -> None:
        self._page("flex_tx", f"{capcode} {kind}", size)

    def do_asyncmsg(self, what: str) -> None:
        if what in ("buffer", "read") and not self.new:
            self.say("usage: asyncmsg x, x can be enable or disable")
            return
        if what == "read":
            self.say(*self.messages)
            self.messages = []
        self.say("ok")
        if what == "enable":
            self.say(*self.messages)

    def do_notif(self, *args: str) -> None:
        texts = []
        for what in ("title", "message"):
            self.say(f"Send {what}, and a <CR>")
            text = b""
            while (c := self._get()) != b"\r":
                text += c
            texts.append(text)
        self.sent.append((" ".join(args), b"|".join(texts)))
        self.say("ok")

    # Files

    def do_ls(self, *path: str) -> None:
        base = " ".join(path).rstrip("/") + "/"
        inside = [p[len(base) :] for p in self.files if p.startswith(base)]
        self.say(*dict.fromkeys(n.partition("/")[0] + ("/" if "/" in n else "") for n in inside))

    def do_filesize(self, *path: str) -> None:
        name = " ".join(path)
        if name in self.files:
            self.say(str(len(self.files[name])), "ok")
        elif any(p.startswith(name.rstrip("/") + "/") for p in self.files):
            self.say("0", "ok")
        else:
            self.say("Error calling delete_file: 4 no file")

    def do_unlink(self, *path: str) -> None:
        self.say("ok" if self.files.pop(" ".join(path), None) is not None else "Error calling delete_file: 4 no file")

    def do_fopen(self, *path: str) -> None:
        if self.open_file:
            self.say("file already open")
            return
        name = " ".join(path)
        self.files.setdefault(name, b"")
        self.open_file = (name, len(self.files[name]))
        self.say("ok")

    def do_fclose(self) -> None:
        self.say("ok" if self.open_file else "no open file")
        self.open_file = None

    def do_fseek(self, offset: str) -> None:
        self.open_file = (self.open_file[0], int(offset))
        self.say("ok")

    def do_ftell(self) -> None:
        self.say(str(self.open_file[1]), "ok")

    def do_ftruncate(self) -> None:
        name, at = self.open_file
        self.files[name] = self.files[name][:at]
        self.say("ok")

    def do_frb(self, size: str) -> None:
        assert int(size) > 0, "older firmware stops on this"
        name, at = self.open_file
        data = self.files[name][at : at + int(size)]
        self.open_file = (name, at + len(data))
        if self.damage:
            self.damage -= 1
            data = bytes([data[0] ^ 1]) + data[1:]
        self.put(data)
        if len(data) == int(size):
            self.say("", "ok")

    def do_fwb(self, size: str) -> None:
        assert int(size) > 0, "older firmware stops on this"
        self.say(f"send {size} bytes")
        data = self._get(int(size))
        name, at = self.open_file
        self.files[name] = self.files[name][:at] + data + self.files[name][at + len(data) :]
        self.open_file = (name, at + len(data))
        self.say("ok")

    def do_crc32(self, *path: str) -> None:
        self.say(f"CRC32: 0x{crc32_device(self.files[' '.join(path)]):08X}")
