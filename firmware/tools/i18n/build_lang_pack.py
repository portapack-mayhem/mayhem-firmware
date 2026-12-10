#!/usr/bin/env python3

# Copyright (C) 2026 zxkmm
#
# This file is part of PortaPack.
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2, or (at your option)
# any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; see the file COPYING.  If not, write to
# the Free Software Foundation, Inc., 51 Franklin Street,
# Boston, MA 02110-1301, USA.

"""
Build a PortaPack language pack (.ppl) from a gettext .po file.

The firmware never sees Unicode. Printable ASCII passes through as is;
everything else becomes a 2-byte code (lead 0x80-0x9F, trail 0x20-0xFF) that
the firmware draws as one 2-cell glyph: 16x16 for the 8x16 font, 10x8 for
the 5x8 font. Byte count == cell count, so widget layout math still works.
  - Wide characters (CJK, kana, Hangul) are one glyph each.
  - Narrow non-ASCII characters (accented Latin) are drawn as a tile holding
    two narrow characters, paired with a neighbour. They are composed from
    the firmware's own 8x16/5x8 fonts so they match the rest of the UI.

File layout (little endian, see application/i18n.cpp):
  header        64 bytes, padded to 512
  filter        1024 bytes: 8192-bit membership filter, bits fnv & 8191 and
                (fnv >> 13) & 8191 set for every string, so the firmware can
                reject text that has no translation without reading the card
  index         string_count * {u32 fnv1a(english), u32 offset into strings}
                sorted by hash; each 64-entry block is one SD sector
  strings       {u8 length, bytes...}
  big glyphs    glyph_count * 32 bytes (16x16), starts on a sector
  small glyphs  glyph_count * 10 bytes (10x8)
Glyph bits are row-major, LSB first, like ui::Glyph.

Usage:
  build_lang_pack.py --po po/ja.po --name Japanese --out ja.ppl \
      --big fusion-12px-ja.bdf --small fusion-8px-ja.bdf
  build_lang_pack.py --check po/fr.po     # width/format checks only, no fonts
"""

import argparse
import os
import re
import struct
import sys
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
FW_UI = os.path.normpath(os.path.join(HERE, "..", "..", "application", "ui"))

MAGIC = b"PPI18N"
VERSION = 2
FILTER_BYTES = 1024
FILTER_MASK = FILTER_BYTES * 8 - 1
SECTOR = 512

LEAD_FIRST = 0x80
LEAD_COUNT = 32
TRAIL_FIRST = 0x20
TRAIL_COUNT = 256 - TRAIL_FIRST
MAX_GLYPHS = LEAD_COUNT * TRAIL_COUNT

BIG_W, BIG_H = 16, 16
SMALL_W, SMALL_H = 10, 8


def fnv1a(data):
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


# ---------------------------------------------------------------- .po files

def unquote_po(s):
    s = s.strip()
    assert s.startswith('"') and s.endswith('"'), s
    out = []
    i = 1
    while i < len(s) - 1:
        c = s[i]
        if c == "\\":
            i += 1
            c = s[i]
            out.append({"n": "\n", "t": "\t", '"': '"', "\\": "\\"}.get(c, "\\" + c))
        else:
            out.append(c)
        i += 1
    return "".join(out)


def parse_po(path):
    """Minimal .po reader. Returns [(msgid, msgstr, comments)], fuzzy and empty skipped."""
    entries = []
    cur = {}
    comments = []
    key = None
    fuzzy = False

    def flush():
        nonlocal cur, fuzzy, comments
        if cur.get("msgid") and cur.get("msgstr") and not fuzzy:
            entries.append((cur["msgid"], cur["msgstr"], comments))
        cur = {}
        comments = []
        fuzzy = False

    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line.strip():
                flush()
                key = None
            elif line.startswith("#,") and "fuzzy" in line:
                fuzzy = True
            elif line.startswith("#"):
                comments.append(line)
            elif line.startswith("msgid "):
                if "msgid" in cur:
                    flush()
                key = "msgid"
                cur[key] = unquote_po(line[6:])
            elif line.startswith("msgstr "):
                key = "msgstr"
                cur[key] = unquote_po(line[7:])
            elif line.startswith('"') and key:
                cur[key] += unquote_po(line)
    flush()
    return entries


# ------------------------------------------------------------------ layout

def units(text):
    """Split into (unit, class): base character plus its combining marks."""
    out = []
    for ch in unicodedata.normalize("NFC", text):
        cp = ord(ch)
        if unicodedata.category(ch) in ("Mn", "Me") and out and out[-1][1] != "ctrl":
            out[-1] = (out[-1][0] + ch, "wide" if out[-1][1] == "wide" else "narrow")
        elif cp < 0x20 or cp == 0x7F:
            out.append((ch, "ctrl"))
        elif cp < 0x7F:
            out.append((ch, "ascii"))
        elif unicodedata.east_asian_width(ch) in ("W", "F"):
            out.append((ch, "wide"))
        else:
            out.append((ch, "narrow"))
    return out


def layout(text):
    """Tokens: ('raw', ch) 1 cell, ('wide', u) 2 cells, ('tile', u1, u2|None) 2 cells.

    Every narrow non-ASCII unit must sit in a tile, ideally next to a
    neighbour (ASCII or narrow). The pairing is a shortest path over the
    units: fewest cells first, then fewest tiles."""
    us = units(text)
    n = len(us)
    inf = (1 << 30, 0)
    best = [inf] * (n + 1)
    step = [None] * (n + 1)
    best[0] = (0, 0)
    for i in range(1, n + 1):
        u, cls = us[i - 1]
        single = (1, 0) if cls in ("ascii", "ctrl") else (2, 1)
        cand = (best[i - 1][0] + single[0], best[i - 1][1] + single[1])
        if cand < best[i]:
            best[i], step[i] = cand, 1
        if i >= 2:
            (pu, pc), (cu, cc) = us[i - 2], us[i - 1]
            if pc in ("ascii", "narrow") and cc in ("ascii", "narrow") and "narrow" in (pc, cc):
                cand = (best[i - 2][0] + 2, best[i - 2][1] + 1)
                if cand < best[i]:
                    best[i], step[i] = cand, 2
    toks = []
    i = n
    while i > 0:
        if step[i] == 2:
            toks.append(("tile", us[i - 2][0], us[i - 1][0]))
        else:
            u, cls = us[i - 1]
            toks.append(("raw", u) if cls in ("ascii", "ctrl") else ("wide", u) if cls == "wide" else ("tile", u, None))
        i -= step[i]
    return toks[::-1]


def cells(text):
    return sum(1 if t[0] == "raw" else 2 for t in layout(text))


# ------------------------------------------------------------------- check

def check(po_path, pot_path):
    menu = {}  # msgid -> cells its menu button can show
    if os.path.exists(pot_path):
        for msgid, _, comments in parse_po_all(pot_path):
            for c in comments:
                m = re.match(r"#\. \[menu:(\d+)\]", c)
                if m:
                    menu[msgid] = int(m.group(1))
    else:
        print(f"note: {pot_path} not found, menu entries get no extra room", file=sys.stderr)

    problems = 0
    seen = set()
    for msgid, msgstr, _ in parse_po(po_path):
        if msgid in seen:
            print(f"duplicate msgid: {msgid!r}")
            problems += 1
        seen.add(msgid)
        english = len(msgid.encode("latin-1"))
        limit = menu[msgid] if msgid in menu else english
        width = cells(msgstr)
        if width > limit:
            print(f"too wide ({width} > {limit} cells): {msgid!r} -> {msgstr!r}")
            problems += 1
        for what, a, b in (
                ("leading space", msgid[:1] == " ", msgstr[:1] == " "),
                ("trailing space", msgid[-1:] == " ", msgstr[-1:] == " "),
                ("trailing colon", msgid.rstrip().endswith(":"), msgstr.rstrip().endswith((":", "："))),
                ("line breaks", msgid.count("\n"), msgstr.count("\n"))):
            if a != b:
                print(f"{what} differs: {msgid!r} -> {msgstr!r}")
                problems += 1
        if width > 255:
            print(f"too long: {msgid!r}")
            problems += 1
    print(f"{po_path}: {len(seen)} translations, {problems} problems")
    return problems


def parse_po_all(path):
    """Like parse_po but keeps untranslated entries (for the template)."""
    out = []
    comments = []
    msgid = None
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("#"):
                comments.append(line)
            elif line.startswith("msgid "):
                msgid = unquote_po(line[6:])
            elif line.startswith("msgstr ") and msgid is not None:
                out.append((msgid, "", comments))
                comments = []
                msgid = None
    return out


# -------------------------------------------------------------- bitmaps

def blank(w, h):
    return [[0] * w for _ in range(h)]


def pack_bits(pix):
    h, w = len(pix), len(pix[0])
    out = bytearray((w * h + 7) // 8)
    for i in range(w * h):
        if pix[i // w][i % w]:
            out[i >> 3] |= 1 << (i & 7)
    return bytes(out)


def hcat(a, b):
    return [ra + rb for ra, rb in zip(a, b)]


def lit(pix):
    return [(x, y) for y, row in enumerate(pix) for x, v in enumerate(row) if v]


class FirmwareFont:
    """The firmware's own fixed fonts, read from their C++ sources."""

    def __init__(self, name, w, h, latin1):
        with open(os.path.join(FW_UI, name), encoding="latin-1") as f:
            src = f.read()
        body = src[src.index("glyph_data[] = {"):]
        body = re.sub(r"//[^\n]*", "", body[:body.index("};")])
        self.data = bytes(int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", body))
        self.w, self.h, self.latin1 = w, h, latin1
        self.stride = (w * h + 7) // 8

    def has(self, ch):
        cp = ord(ch) if len(ch) == 1 else -1
        return 0x20 <= cp < 0x7F or (self.latin1 and 0xA0 <= cp <= 0xFF)

    def glyph(self, ch):
        cp = ord(ch)
        index = cp - 0x20 if cp < 0x80 else cp - 0x20 - 32
        g = self.data[index * self.stride:(index + 1) * self.stride]
        return [[(g[(y * self.w + x) >> 3] >> ((y * self.w + x) & 7)) & 1 for x in range(self.w)] for y in range(self.h)]


def pattern(rows):
    return [(x, y) for y, r in enumerate(rows) for x, c in enumerate(r) if c == "#"]


ABOVE = {"̀", "́", "̂", "̃", "̆", "̇", "̈", "̉", "̊", "̋", "̌"}
BELOW = {"̣", "̧", "̨"}

# 5x8 marks: (two-row, one-row) variants, stacked bottom-up above the letter.
SMALL_MARKS = {
    "́": (["...#.", "..#.."], ["..#.."]),
    "̀": ([".#...", "..#.."], ["..#.."]),
    "̂": (["..#..", ".#.#."], [".###."]),
    "̃": ([".#..#", "#.##."], ["##.##"]),
    "̆": (["#..#.", ".##.."], [".##.."]),
    "̇": (["..#.."], ["..#.."]),
    "̈": ([".#.#."], [".#.#."]),
    "̉": ([".##..", "..#.."], [".##.."]),
    "̊": (["..#..", ".#.#."], ["..#.."]),
    "̋": (["..#.#", ".#.#."], [".#.#."]),
    "̌": ([".#.#.", "..#.."], ["..#.."]),
}


class Composer:
    """Accented Latin drawn in the firmware's style: precomposed Latin-1 glyph
    plus marks taken from the font itself (é minus e is the acute)."""

    def __init__(self):
        self.f8 = FirmwareFont("ui_font_fixed_8x16.cpp", 8, 16, True)
        self.f5 = FirmwareFont("ui_font_fixed_5x8.cpp", 5, 8, False)

        def diff(a, b):
            # Only pixels above (or below) the base letter belong to the mark;
            # some accented glyphs also nudge the letter itself.
            ga, gb = self.f8.glyph(a), self.f8.glyph(b)
            rows = [y for _, y in lit(gb)]
            top, bottom = min(rows), max(rows)
            return [(x, y) for x, y in lit(ga) if (y < top - 1 or y > bottom) and not gb[y][x]]

        acute = diff("é", "e")
        circ = diff("ê", "e")
        top = min(y for _, y in circ)
        bottom = max(y for _, y in circ)
        caron = [(x, top + bottom - y) for x, y in circ]
        self.lower = {
            "́": acute, "̀": diff("è", "e"), "̂": circ, "̃": diff("ñ", "n"),
            "̈": diff("ë", "e"), "̊": diff("å", "a"), "̌": caron,
            "̆": pattern([".##..##.", "..####.."]),
            "̇": pattern(["...##...", "...##..."]),
            "̉": pattern(["..####..", ".....##.", "...##..."]),
            "̋": pattern(["...##.##", "..##.##."]),
        }
        u_acute = diff("É", "E")
        u_circ = diff("Ê", "E")
        top = min(y for _, y in u_circ)
        bottom = max(y for _, y in u_circ)
        self.upper = dict(self.lower)
        self.upper.update({
            "́": u_acute, "̀": diff("È", "E"), "̂": u_circ, "̃": diff("Ñ", "N"),
            "̈": diff("Ë", "E"), "̊": diff("Å", "A"),
            "̌": [(x, top + bottom - y) for x, y in u_circ],
        })
        self.cedilla = diff("ç", "c")

    def big(self, u):
        if len(u) == 1 and self.f8.has(u):
            return self.f8.glyph(u)
        if u in ("đ", "Đ"):
            g = self.f8.glyph("d" if u == "đ" else "Ð")
            if u == "đ":
                for x in range(3, 8):
                    g[5][x] = 1
            return g
        nfd = unicodedata.normalize("NFD", u)
        base, marks = nfd[0], list(nfd[1:])
        for k in range(len(marks), -1, -1):
            pre = unicodedata.normalize("NFC", base + "".join(marks[:k]))
            if len(pre) == 1 and self.f8.has(pre):
                g = [row[:] for row in self.f8.glyph(pre)]
                rest = marks[k:]
                break
        else:
            return None
        upper = base.isupper()
        table = self.upper if upper else self.lower
        if k == 0 and base in "ij" and any(m in ABOVE for m in rest):
            for y in range(6):
                g[y] = [0] * 8  # drop the dot, the mark replaces it
        for m in rest:
            if m in ABOVE:
                pts = table[m]
                top = min(y for _, y in lit(g))
                dx = 0
                dy = (top - 2) - max(y for _, y in pts)  # 1 px gap
                if min(y for _, y in pts) + dy < 0:
                    dy += 1  # stacked Vietnamese marks: let them touch
                if min(y for _, y in pts) + dy < 0:
                    # still no room above: put it beside
                    dy = -min(y for _, y in pts)
                    dx = 3
                for x, y in pts:
                    if 0 <= x + dx < 8 and 0 <= y + dy < 16:
                        g[y + dy][x + dx] = 1
            elif m == "̣":
                for x, y in ((3, 14), (4, 14), (3, 15), (4, 15)):
                    g[y][x] = 1
            elif m == "̧":
                for x, y in self.cedilla:
                    g[y][x] = 1
            elif m == "̨":
                for x, y in ((5, 13), (4, 14), (5, 15), (6, 15)):
                    g[y][x] = 1
            elif m == "̛":
                y0 = 4 if upper else 6  # top of the bowl
                for x, y in ((6, y0 - 1), (7, y0 - 1), (7, y0 - 2), (7, y0)):
                    g[y][x] = 1
            else:
                return None
        return g

    def small(self, u):
        if u in ("đ", "Đ"):
            g = self.f5.glyph("d" if u == "đ" else "D")
            if u == "đ":
                for x in range(2, 5):
                    g[2][x] = 1
            else:
                g[4][0] = 1
            return g
        nfd = unicodedata.normalize("NFD", u)
        base, marks = nfd[0], nfd[1:]
        if not self.f5.has(base):
            return None
        g = [row[:] for row in self.f5.glyph(base)]
        if base in "ij" and any(m in ABOVE for m in marks):
            g[1] = [0] * 5
        y = min((y for _, y in lit(g)), default=7) - 1  # first free row above the letter
        for m in marks:
            if m in SMALL_MARKS:
                for rows in SMALL_MARKS[m]:
                    if y - len(rows) + 1 >= 0:
                        for x, yy in pattern(rows):
                            g[y - len(rows) + 1 + yy][x] = 1
                        y -= len(rows)
                        break
            elif m in ("̣", "̧", "̨"):
                g[7][2] = 1
            elif m == "̛":
                top = min(yy for _, yy in lit(g))
                g[max(top, 0)][4] = 1
        return g


class Bdf:
    def __init__(self, path):
        self.glyphs = {}
        self.ascent = None
        with open(path, encoding="latin-1") as f:
            enc = dwidth = bbx = rows = None
            for line in f:
                parts = line.split()
                if not parts:
                    continue
                tag = parts[0]
                if tag == "FONT_ASCENT":
                    self.ascent = int(parts[1])
                elif tag == "ENCODING":
                    enc = int(parts[1])
                elif tag == "DWIDTH":
                    dwidth = int(parts[1])
                elif tag == "BBX":
                    bbx = tuple(int(p) for p in parts[1:5])
                elif tag == "BITMAP":
                    rows = []
                elif tag == "ENDCHAR":
                    if enc is not None and enc >= 0:
                        self.glyphs[enc] = (dwidth,) + bbx + (rows,)
                    enc = dwidth = bbx = rows = None
                elif rows is not None:
                    rows.append((int(tag, 16), len(tag) * 4))
        if self.ascent is None:
            sys.exit(f"{path}: no FONT_ASCENT")

    def render(self, u, cell_w, cell_h):
        g = self.glyphs.get(ord(u[0])) if u else None
        if g is None or len(u) != 1:
            return None
        dwidth, bw, bh, bx, by, rows = g
        pix = blank(cell_w, cell_h)
        x0 = (cell_w - dwidth) // 2 + bx
        baseline = min((cell_h - (self.ascent + 2)) // 2 + self.ascent, cell_h - 1)
        y0 = baseline - by - bh
        for r, (bits, nbits) in enumerate(rows):
            for c in range(bw):
                if bits & (1 << (nbits - 1 - c)):
                    x, y = x0 + c, y0 + r
                    if 0 <= x < cell_w and 0 <= y < cell_h:
                        pix[y][x] = 1
        return pix


class Renderer:
    def __init__(self, big_bdf, small_bdf):
        self.composer = Composer()
        self.big_bdf = Bdf(big_bdf) if big_bdf else None
        self.small_bdf = Bdf(small_bdf) if small_bdf else None
        self.missing = set()

    def wide(self, u):
        b = self.big_bdf.render(u, BIG_W, BIG_H) if self.big_bdf else None
        s = self.small_bdf.render(u, SMALL_W, SMALL_H) if self.small_bdf else None
        if b is None or s is None:
            self.missing.add(u)
        return b or blank(BIG_W, BIG_H), s or blank(SMALL_W, SMALL_H)

    def narrow(self, u):
        if u is None or u == " ":
            return blank(8, 16), blank(5, 8)
        b, s = self.composer.big(u), self.composer.small(u)
        if b is None and self.big_bdf:
            b = self.big_bdf.render(u, 8, 16)
        if s is None and self.small_bdf:
            s = self.small_bdf.render(u, 5, 8)
        if b is None or s is None:
            self.missing.add(u)
        return b or blank(8, 16), s or blank(5, 8)

    def tile(self, u1, u2):
        b1, s1 = self.narrow(u1)
        b2, s2 = self.narrow(u2)
        return hcat(b1, b2), hcat(s1, s2)


# ----------------------------------------------------------------- build

def encode(text, glyph_ids, order):
    out = bytearray()
    for tok in layout(text):
        if tok[0] == "raw":
            if tok[1] == "\0":
                sys.exit("NUL in string")
            out.append(ord(tok[1]))
            continue
        if tok not in glyph_ids:
            if len(order) >= MAX_GLYPHS:
                sys.exit("too many glyphs")
            glyph_ids[tok] = len(order)
            order.append(tok)
        gid = glyph_ids[tok]
        out.append(LEAD_FIRST + gid // TRAIL_COUNT)
        out.append(TRAIL_FIRST + gid % TRAIL_COUNT)
    return bytes(out)


def build(args):
    entries = parse_po(args.po)
    renderer = Renderer(args.big, args.small)

    glyph_ids = {}
    order = []
    table = {}
    for msgid, msgstr, _ in entries:
        if sum(c.isascii() and c.isalpha() for c in msgid) < 2:
            print(f"warning: skipped {msgid!r}, the firmware only looks up text with 2+ ASCII letters", file=sys.stderr)
            continue
        key = msgid.encode("latin-1")
        h = fnv1a(key)
        if h in table and table[h][0] != msgid:
            sys.exit(f"hash collision: {table[h][0]!r} vs {msgid!r}")
        enc = encode(msgstr, glyph_ids, order)
        if len(enc) > 255:
            sys.exit(f"translation too long: {msgid!r}")
        table[h] = (msgid, enc)

    name = args.name.encode("latin-1")
    if len(name) > 23:
        sys.exit("--name too long")

    filter_off = SECTOR
    bloom = bytearray(FILTER_BYTES)
    for h in table:
        for bit in (h & FILTER_MASK, (h >> 13) & FILTER_MASK):
            bloom[bit >> 3] |= 1 << (bit & 7)
    index_off = filter_off + FILTER_BYTES
    hashes = sorted(table)
    index = bytearray()
    strings = bytearray()
    for h in hashes:
        enc = table[h][1]
        index += struct.pack("<II", h, len(strings))
        strings += bytes([len(enc)]) + enc
    strings_off = index_off + len(index)
    big_off = (strings_off + len(strings) + SECTOR - 1) // SECTOR * SECTOR
    big_data = bytearray()
    small_data = bytearray()
    for tok in order:
        b, s = renderer.wide(tok[1]) if tok[0] == "wide" else renderer.tile(tok[1], tok[2])
        big_data += pack_bits(b)
        small_data += pack_bits(s)
    small_off = big_off + len(big_data)

    header = struct.pack(
        "<6sHIIIIIIBBBBI24s",
        MAGIC, VERSION,
        len(hashes), index_off, strings_off,
        len(order), big_off, small_off,
        BIG_W, BIG_H, SMALL_W, SMALL_H,
        filter_off, name)
    assert len(header) == 64

    with open(args.out, "wb") as f:
        f.write(header.ljust(filter_off, b"\0"))
        f.write(bloom)
        f.write(index)
        f.write(strings)
        f.write(b"\0" * (big_off - strings_off - len(strings)))
        f.write(big_data)
        f.write(small_data)

    if renderer.missing:
        print("warning: no glyph for: " + " ".join(sorted(renderer.missing)), file=sys.stderr)
    print(f"{args.out}: {len(hashes)} strings, {len(order)} glyphs, {small_off + len(small_data)} bytes")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", metavar="PO", help="only check widths and formatting of a .po file")
    ap.add_argument("--pot", default=os.path.join(HERE, "po", "messages.pot"), help="template, for menu flags")
    ap.add_argument("--po")
    ap.add_argument("--big", help="BDF font for wide characters in the 16x16 cell (~12px)")
    ap.add_argument("--small", help="BDF font for wide characters in the 10x8 cell (~8px)")
    ap.add_argument("--name", help="Latin-1 display name, shown in the language picker")
    ap.add_argument("--out")
    args = ap.parse_args()

    if args.check:
        sys.exit(1 if check(args.check, args.pot) else 0)
    if not (args.po and args.name and args.out):
        ap.error("--po, --name and --out are required to build")
    build(args)


if __name__ == "__main__":
    main()
