# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the shipped Thumb image, emulating the v4 standalone API, 240x320 LCD and FatFs."""

import argparse
import hashlib
import io
import itertools
import re
import struct
import wave
from pathlib import Path

from PIL import Image, ImageDraw
from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_SP,
)

BASE, ABI, STUBS, FONT, END = 0x10000000, 0x20000000, 0x20001000, 0x20002000, 0x20001800
REGS = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)


def rgb(value):
    return (
        (value >> 11 & 31) * 255 // 31,
        (value >> 5 & 63) * 255 // 63,
        (value & 31) * 255 // 31,
    )


class Device:
    def __init__(self, image, sdk, screen=(240, 320), fps=60):
        self.cpu = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        assert 96 < len(image) <= 65536 and len(image) % 4 == 0
        data = bytearray(image)
        for i in range(0, len(data), 4):
            (ptr,) = struct.unpack_from("<I", data, i)
            if 0xADB10000 <= ptr < 0xADB20000:
                struct.pack_into("<I", data, i, BASE + ptr - 0xADB10000)
        assert (
            data[4:20].rstrip(b"\0") == b"CW Studio"
            and struct.unpack_from("<I", data)[0] == 4
        )
        self.calls = struct.unpack_from("<9I", data, 60)
        assert all(BASE <= (a & ~1) < BASE + len(data) and a & 1 for a in self.calls)
        uc.mem_map(BASE, 65536)
        uc.mem_write(BASE, bytes(data))
        uc.mem_map(ABI, 65536)
        uc.mem_map(0x40046000, 4096)  # LPC43xx RTC, SEC at +0x20.
        self.frame_count, self.fps = 0, fps
        slots = [STUBS + i * 4 + 1 for i in range(48)]
        slots[9] = FONT
        slots[46], slots[47] = ABI + 0x210, ABI + 0x212
        self.width, self.height = screen
        uc.mem_write(slots[46], struct.pack("<HH", self.height, self.width))
        uc.mem_write(ABI, struct.pack("<48I", *slots))
        uc.mem_write(STUBS, b"\x70\x47\x00\xbf" * 48)
        src = (sdk / "firmware/application/ui/ui_font_fixed_8x16.cpp").read_text(
            encoding="latin1"
        )
        self.font = bytes(
            int(n, 16) for n in re.findall(r"^\s*(0x[\da-fA-F]{2}),", src, re.MULTILINE)
        )
        assert len(self.font) >= 95 * 16
        uc.mem_write(FONT, self.font[: 95 * 16])
        uc.hook_add(UC_HOOK_CODE, self.service, begin=STUBS, end=STUBS + 4 * 48 - 1)
        self.display = Image.new("RGB", screen)
        self.tiles_written = 0
        self.glyphs = {self.font[i * 16 : i * 16 + 16]: chr(i + 32) for i in range(95)}
        self.pen = ImageDraw.Draw(self.display)
        self.text = {}
        self.dirty = self.exited = False
        self.switches = 0
        self.reported_switches = None
        self.files = {}
        self.open_file = None
        self.short_write = False
        self.write_faults = {}
        self.busy_closes = 0
        self.close_error = self.rename_error = self.unlink_error = 0
        self.call(0, ABI)
        self.frames(1)

    def call(self, ix, *args):
        uc = self.cpu
        for reg, val in zip(REGS, args):
            uc.reg_write(reg, val & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_SP, ABI + 0xF000)
        uc.reg_write(UC_ARM_REG_LR, END | 1)
        uc.emu_start(self.calls[ix], END, count=12000000)
        assert uc.reg_read(UC_ARM_REG_PC) == END, ("callback did not return", ix)

    def pathname(self, ptr):
        chars = bytearray()
        while True:
            (char,) = struct.unpack("<H", self.cpu.mem_read(ptr, 2))
            if not char:
                return chars.decode("ascii")
            chars.append(char)
            ptr += 2

    def service(self, uc, addr, size, _):
        ix = (addr - STUBS) // 4
        args = [uc.reg_read(r) for r in REGS]
        stack = uc.reg_read(UC_ARM_REG_SP)
        a, b, c, d = args
        result = 0
        if ix == 5:
            (color,) = struct.unpack("<I", uc.mem_read(stack, 4))
            assert a + c <= self.width and b >= 16 and b + d <= self.height and c and d
            assert not (a == 0 and c == 240 and d >= 304), (
                "A frame was blanked before repaint"
            )
            self.pen.rectangle((a, b, a + c - 1, b + d - 1), fill=rgb(color))
            for pos in list(self.text):
                if a <= pos[0] < a + c and b <= pos[1] < b + d:
                    del self.text[pos]
        elif ix == 11:
            ptr, fg, bg = struct.unpack("<3I", uc.mem_read(stack, 12))
            assert c == 8 and d == 16 and a + 8 <= self.width and b + 16 <= self.height
            index = (ptr - FONT) // 16
            assert 0 <= index < 95
            self.text[a, b] = chr(index + 32)
            for yy, bits in enumerate(self.font[index * 16 : index * 16 + 16]):
                for xx in range(8):
                    self.pen.point(
                        (a + xx, b + yy), fill=rgb(fg if bits >> xx & 1 else bg)
                    )
        elif ix == 6:
            result = self.switches
        elif ix == 7:
            result = (
                self.switches
                if self.reported_switches is None
                else self.reported_switches
            )
            uc.reg_write(UC_ARM_REG_R1, 0)
        elif ix == 19:
            self.dirty = True
        elif ix == 20:
            name = self.pathname(b)
            assert self.open_file is None and c & 4  # create new
            if name in self.files:
                result = 8  # FR_EXIST
            else:
                self.open_file = name
                self.files[name] = bytearray()
        elif ix == 21:
            if self.busy_closes:
                self.busy_closes -= 1
                result = 9
            else:
                self.open_file = None
                result = self.close_error
        elif ix == 23:
            assert self.open_file is not None
            count = c - 1 if self.short_write else c
            faults = self.write_faults.get(len(self.files[self.open_file]))
            if faults:
                result, count = faults.pop(0)
                assert count <= c
            self.files[self.open_file].extend(uc.mem_read(b, count))
            uc.mem_write(d, struct.pack("<I", count))
        elif ix == 26:
            assert self.open_file
        elif ix == 33:
            result = self.unlink_error
            if not result:
                del self.files[self.pathname(a)]
        elif ix == 34:
            src, dst = self.pathname(a), self.pathname(b)
            if self.rename_error:
                result = self.rename_error
            elif dst in self.files:
                result = 8
            else:
                self.files[dst] = self.files.pop(src)
        elif ix == 35:
            result = 0 if self.pathname(a) in self.files else 4
        elif ix == 43:
            x, y, w, h = struct.unpack("<4h", struct.pack("<2I", a, b))
            assert (w, h, d) == (16, 16, 256)
            assert 0 <= x <= self.width - w and 16 <= y <= self.height - h
            tile = Image.frombytes(
                "RGB", (w, h), bytes(uc.mem_read(c, d * 2)), "raw", "BGR;16"
            )
            self.display.paste(tile, (x, y))
            self.tiles_written += 1
        elif ix == 45:
            self.exited = True
        else:
            raise AssertionError(("unexpected API", ix))
        uc.reg_write(UC_ARM_REG_R0, result)

    def flush(self):
        if self.dirty:
            self.dirty = False
            self.call(3)

    def frames(self, count):
        for _ in range(count):
            self.frame_count += 1
            self.cpu.mem_write(
                0x40046020, struct.pack("<I", (self.frame_count // self.fps) % 60)
            )
            self.cpu.mem_write(ABI + 0x200, b"\x01\0\0\0")
            self.call(1, ABI + 0x200)
            self.flush()

    def touch(self, x, y, kind):
        self.call(4, x, y, kind)
        self.flush()

    def tap(self, x, y):
        self.touch(x, y, 0)
        self.touch(x, y, 2)

    def key(self, k):
        self.call(6, k)
        consumed = self.cpu.reg_read(UC_ARM_REG_R0)
        self.flush()
        return bool(consumed)

    def row(self, y):
        ox, oy = (self.width - 240) // 2, (self.height - 320) // 2
        anchors = {
            24: [10],
            26: [16],
            62: [12, 164],
            85: [12, 164],
            94: [12, 84, 124, 185],
            107: [12, 155],
            117: [12, 149, 189],
            128: [12, 112],
            136: [12, 173],
            140: [12],
            143: [12, 164],
            145: [12, 132],
            164: [12, 102, 144],
            167: [12, 164],
            171: [12, 145, 178],
        }
        foreground = {rgb(v) for v in (0xEFFF, 0x9D78, 0x6718, 0xFCC9)}
        pixels = self.display.load()
        fields = []
        last_end = 0
        for start in anchors[y - oy]:
            if start < last_end:
                continue
            field = ""
            for x in range(start, 233, 8):
                glyph = bytes(
                    sum(
                        (pixels[ox + x + i, y + j] in foreground) << i for i in range(8)
                    )
                    for j in range(16)
                )
                ch = self.glyphs.get(glyph)
                if ch is None or (ch == " " and (not field or field.endswith(" "))):
                    break
                field += ch
                if ch != " ":
                    last_end = x + 8
            fields.append(field.rstrip())
        return "".join(fields)

    def home(self):
        self.tap(23, 31)

    def enter(self, i):
        self.tap(70, 65 + i * 40)

    def snapshot(self):
        return self.display.copy()


def check_codebook_and_speed_limits(image, sdk):
    dev = Device(image, sdk)
    dev.enter(0)
    letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?/=+@"
    marks = [
        ".-",
        "-...",
        "-.-.",
        "-..",
        ".",
        "..-.",
        "--.",
        "....",
        "..",
        ".---",
        "-.-",
        ".-..",
        "--",
        "-.",
        "---",
        ".--.",
        "--.-",
        ".-.",
        "...",
        "-",
        "..-",
        "...-",
        ".--",
        "-..-",
        "-.--",
        "--..",
        "-----",
        ".----",
        "..---",
        "...--",
        "....-",
        ".....",
        "-....",
        "--...",
        "---..",
        "----.",
        ".-.-.-",
        "--..--",
        "..--..",
        "-..-.",
        "-...-",
        ".-.-.",
        ".--.-.",
    ]
    assert len(letters) == len(marks)
    for letter, expected in zip(letters, marks):
        assert (dev.row(85), dev.row(140)) == (letter, expected)
        dev.tap(160, 235)
    assert dev.row(85) == "A"
    dev.tap(40, 235)
    assert dev.row(85) == "@"
    dev.home()
    dev.enter(1)
    for _ in range(32):
        dev.tap(40, 235)
        dev.tap(40, 278)
    assert dev.row(62) == "Character WPM8" and dev.row(85) == "Effective WPM5"
    assert dev.row(117) == "Dot / dash ms150450"
    for _ in range(32):
        dev.tap(160, 235)
        dev.tap(160, 278)
    assert dev.row(62) == "Character WPM30" and dev.row(85) == "Effective WPM30"
    assert dev.row(143) == "Letter gap ms120" and dev.row(167) == "Word gap ms280"
    dev.tap(40, 235)
    assert dev.row(85) == "Effective WPM29"
    dev.home()
    dev.key(6)
    dev.call(2)


def check_input_and_media_errors(image, sdk):
    dev = Device(image, sdk)
    dev.enter(3)
    dev.switches = 1
    dev.key(0)
    assert dev.row(26) == "Fist coach"
    dev.key(1)
    assert dev.row(26) == "Fist coach"
    dev.frames(12)
    dev.switches = 0
    dev.frames(36)
    assert dev.row(136) == "", "Right generated a phantom dit"
    dev.touch(90, 240, 0)
    dev.touch(90, 240, 0)  # The Mayhem event dispatcher delivers Start twice.
    dev.frames(4)
    dev.touch(90, 240, 2)
    dev.frames(36)
    assert dev.row(164) == "Decoded:EOn time"
    dev.switches = 16
    dev.key(4)
    for _ in range(8):
        dev.reported_switches = 0
        dev.frames(2)
        dev.reported_switches = 16
        dev.frames(4)
        dev.key(4)  # Repeated Select events during the same physical hold.
    dev.reported_switches = None
    dev.switches = 0
    dev.frames(38)
    assert dev.row(136) == "-" and "Decoded:T" in dev.row(164)
    assert dev.key(3)  # Hold key -> tool title
    assert not dev.key(3)  # title -> firmware status bar
    assert not dev.key(1) and not dev.key(4) and not dev.key(2)
    dev.call(5)  # Host returns focus to the standalone view.
    assert dev.key(2)
    dev.home()
    dev.enter(5)
    dev.tap(30, 277)
    dev.frames(5)
    assert dev.open_file == "/CW00.TMP"
    dev.files = {"/CW00.TMP": b"belongs to the replacement card"}
    dev.close_error = 9  # FatFs FR_INVALID_OBJECT on remount.
    dev.tap(30, 277)
    assert dev.files.get("/CW00.TMP") == b"belongs to the replacement card"
    assert dev.row(145) == "SD error9"
    dev.close_error = 0
    dev.tap(30, 277)
    dev.frames(5)
    dev.unlink_error = 7
    dev.tap(30, 277)
    assert dev.row(145) == "SD error7" and "/CW01.TMP" in dev.files
    dev.unlink_error = 0
    dev.tap(30, 277)
    dev.frames(5)
    dev.files["/CW02.WAV"] = b"created while exporting"
    dev.frames(800)
    assert (
        dev.row(145) == "SD error8"
        and dev.files["/CW02.WAV"] == b"created while exporting"
    )


def check_concurrent_sd_export(image, sdk):
    dev = Device(image, sdk)
    dev.enter(5)
    # Fail before the header, in the middle of the audio and on the last chunk.
    # Each rejected write accepted zero bytes. FatFs also revalidates on close.
    dev.write_faults = {pos: [(9, 0)] * 3 for pos in (0, 5164, 116268)}
    dev.busy_closes = 3
    dev.tap(30, 277)
    dev.frames(320)
    assert not any(dev.write_faults.values()) and dev.busy_closes == 0
    assert dev.row(145) == "Saved" and set(dev.files) == {"/CW00.WAV"}
    assert hashlib.sha256(dev.files["/CW00.WAV"]).hexdigest() == (
        "11b9956c77be71bb1e3b9f346eab74a8d94946d4aa39c85990be09dc9709a395"
    )

    # A partial write must never be replayed. A persistently invalid handle
    # must stop, including when the card changed and closing the handle fails.
    dev.write_faults = {44: [(9, 17)]}
    dev.tap(30, 277)
    dev.frames(8)
    assert dev.row(145) == "SD error9" and set(dev.files) == {"/CW00.WAV"}
    dev.write_faults = {44: [(9, 0)] * 100}
    dev.close_error = 9
    dev.tap(30, 277)
    dev.frames(80)
    assert dev.row(145) == "SD error9" and "/CW01.WAV" not in dev.files
    assert "/CW01.TMP" in dev.files and dev.write_faults[44]

    dev.write_faults.clear()
    dev.tap(30, 277)
    dev.frames(320)
    assert dev.row(145) == "SD error9" and "/CW02.WAV" not in dev.files
    assert "/CW02.TMP" in dev.files


def check_large_screen(image, sdk):
    dev = Device(image, sdk, (320, 480))
    assert dev.display.getpixel((319, 479)) == rgb(0x0863)
    assert dev.row(104) == "CW Studio"
    dev.tap(260, 145)
    assert "Codebook" in dev.row(106)
    dev.tap(60, 111)
    assert dev.row(104) == "CW Studio"


def check_lamp_timing(image, sdk):
    for fps in (50, 76):
        dev = Device(image, sdk, fps=fps)
        dev.enter(0)
        dev.frames(fps * 3)
        # Measure the rendered lamp at every frame, including the dark gaps.
        # Offsets are independent hand counts in dit units at 18 WPM.
        for letter, units in (("A", (0, 1, 2, 5)), ("B", (0, 3, 4, 5, 6, 7, 8, 9))):
            if letter == "B":
                dev.tap(150, 235)  # Next
            assert dev.row(85) == letter
            dev.tap(32, 278)  # Flash
            edges = []
            state = False
            for i in range(fps * 2):
                dev.frames(1)
                on = dev.display.getpixel((20, 184)) == rgb(0xFCC9)
                if on != state:
                    edges.append((i + 1) / fps)
                    state = on
            assert len(edges) == len(units), (letter, fps, edges)
            for actual, offset in zip(edges, units):
                expected = 0.5 + offset * 1.2 / 18
                assert abs(actual - expected) <= 1.1 / fps, (letter, fps, edges)
        dev.home()
        dev.enter(3)
        dev.touch(80, 230, 0)
        dev.frames(fps // 4)
        assert dev.display.getpixel((65, 194)) == rgb(0x6718)
        assert "Holding ms" in dev.row(107)
        dev.touch(80, 230, 2)


def run(image, sdk, out):
    check_lamp_timing(image.read_bytes(), sdk)
    check_input_and_media_errors(image.read_bytes(), sdk)
    check_concurrent_sd_export(image.read_bytes(), sdk)
    check_large_screen(image.read_bytes(), sdk)
    check_codebook_and_speed_limits(image.read_bytes(), sdk)
    dev = Device(image.read_bytes(), sdk)
    shots = [("Main menu", dev.snapshot())]
    assert dev.row(24) == "CW Studio"
    before = dev.tiles_written
    dev.touch(70, 65, 0)
    assert dev.tiles_written == before, "An unchanged focus repainted the screen"
    dev.call(7, 1)
    dev.flush()
    assert 0 < dev.tiles_written - before < 20, (
        "Focus change repainted unrelated controls"
    )
    dev.call(7, -1)
    dev.key(4)
    assert "Codebook" in dev.row(26) and dev.row(140) == ".-"
    dev.tap(160, 278)
    assert dev.row(85) == "0" and dev.row(140) == "-----"
    dev.tap(160, 278)
    assert dev.row(85) == "."
    dev.tap(160, 278)
    dev.tap(40, 278)
    dev.frames(4)
    shots.append(("Codebook / A", dev.snapshot()))
    dev.home()
    dev.enter(1)
    assert dev.row(62).endswith("18") and dev.row(85).endswith("12")
    assert (
        dev.row(117).endswith("67200")
        and dev.row(143).endswith("463")
        and dev.row(167).endswith("1081")
    )
    for _ in range(30):
        dev.tap(160, 278)
    assert dev.row(85).endswith("18") and dev.row(143).endswith("200")
    for _ in range(6):
        dev.tap(30, 278)
    shots.append(("PARIS / Farnsworth", dev.snapshot()))
    dev.home()
    dev.enter(2)
    dev.tap(30, 235)
    assert dev.row(94) == "Correct0Tried0"
    dev.tap(48, 280)
    dev.frames(1600)
    assert "Select your answer" in dev.row(128)
    dev.tap(30, 235)
    assert dev.row(94).endswith("Tried1")
    dev.tap(105, 235)
    assert dev.row(94).endswith("Tried1")
    shots.append(("Copy drill / graded", dev.snapshot()))
    dev.tap(170, 280)
    assert "Press Play" in dev.row(128)
    dev.home()
    dev.enter(3)
    dev.touch(100, 240, 0)
    dev.frames(4)
    dev.touch(100, 240, 2)
    dev.frames(4)
    dev.touch(100, 240, 0)
    dev.frames(12)
    dev.touch(100, 240, 2)
    dev.frames(32)
    assert (
        dev.row(136) == ".-"
        and dev.row(164) == "Decoded:AOn time"
        and dev.row(107).endswith("200")
    )
    shots.append(("Straight key / A", dev.snapshot()))
    dev.switches = 16
    dev.key(4)
    dev.frames(4)
    dev.switches = 0
    dev.frames(35)
    assert dev.row(164) == "Decoded:EOn time"
    dev.home()
    dev.enter(4)
    dev.tap(160, 235)
    assert "UR RST 579" in dev.row(62)
    dev.tap(45, 278)
    dev.frames(2)
    shots.append(("QSO phrases", dev.snapshot()))
    dev.home()
    dev.enter(5)
    assert dev.row(62) == "UR RST 579"
    dev.files["/CW00.WAV"] = b"keep"
    dev.files["/CW01.TMP"] = b"keep temp"
    dev.tap(30, 277)
    dev.frames(5)
    dev.tap(30, 277)
    assert set(dev.files) == {"/CW00.WAV", "/CW01.TMP"} and "Cancelled" in dev.row(145)
    dev.tap(30, 277)
    dev.frames(500)
    assert dev.row(145) == "Saved" and dev.row(171).startswith("/CW02.WAV")
    assert dev.files["/CW00.WAV"] == b"keep" and dev.files["/CW01.TMP"] == b"keep temp"
    data = bytes(dev.files["/CW02.WAV"])
    assert len(data) == 8 + struct.unpack_from("<I", data, 4)[0]
    with wave.open(io.BytesIO(data)) as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (
            1,
            1,
            8000,
        )
        audio = wav.readframes(wav.getnframes())
        # UR RST 579. Validate every mark and gap against independent symbol strings.
        pat = {
            "U": "..-",
            "R": ".-.",
            "S": "...",
            "T": "-",
            "5": ".....",
            "7": "--...",
            "9": "----.",
        }
        spans = []
        dot = 66667
        gap = (5000000 - 31 * dot + 9) // 19
        for wi, word in enumerate(["UR", "RST", "579"]):
            if wi:
                spans.append((False, 7 * gap))
            for ci, ch in enumerate(word):
                if ci:
                    spans.append((False, 3 * gap))
                for mi, mark in enumerate(pat[ch]):
                    if mi:
                        spans.append((False, dot))
                    spans.append((True, dot * (3 if mark == "-" else 1)))
        time = 0
        for mark, duration in spans:
            end = time + duration
            part = audio[time // 125 : end // 125]
            if mark:
                assert min(part) == 38 and max(part) == 218
                edges = sum(a <= 128 < b for a, b in itertools.pairwise(part))
                assert abs(edges - 600 * len(part) / 8000) < 2
            else:
                assert set(part) == {128}
            time = end
        assert len(audio) == time // 125
    shots.append(("WAV on SD", dev.snapshot()))
    dev.short_write = True
    dev.tap(30, 278)
    dev.frames(10)
    assert dev.row(145).startswith("SD short write") and "/CW03.TMP" not in dev.files
    dev.short_write = False
    dev.tap(30, 278)
    dev.frames(8)
    dev.home()
    assert dev.open_file is None and "/CW03.TMP" not in dev.files
    dev.enter(5)
    for i in range(100):
        dev.files.setdefault(f"/CW{i:02}.WAV", b"old")
    dev.tap(30, 277)
    dev.frames(105)
    assert "occupied" in dev.row(145)
    dev.home()
    assert not dev.key(6)  # The firmware handles its back gesture.
    dev.call(2)
    if out:
        out.mkdir(parents=True, exist_ok=True)
        sheet = Image.new("RGB", (4 * 260, 2 * 365), (224, 234, 230))
        pen = ImageDraw.Draw(sheet)
        for i, (title, im) in enumerate(shots):
            x = i % 4 * 260 + 10
            y = i // 4 * 365 + 8
            pen.text((x, y), title, fill=(20, 60, 58))
            sheet.paste(im, (x, y + 18))
        sheet.save(out / "cw-studio-screens.png")
        (out / "cw-practice.wav").write_bytes(data)
    print(
        "PASS: 6 tools, LCD tiles, 50/76 Hz timing, live keying, focus handoff, scoring, WAV spans and SD faults."
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("--examples", type=Path)
    args = parser.parse_args()
    run(args.image, args.sdk, args.examples)
