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
Collect candidate UI strings from the firmware sources into a gettext
template (po/messages.pot). The firmware looks translations up by the exact
English text, so there are no markers in the code: anything handed to a
Text/Button/Labels/Checkbox/menu item/title is translatable. This scan is
generous; strings nobody translates cost nothing.

Each entry carries the first source line as a "#." comment so translators
can tell UI text from identifiers, and "#. [menu:N]" when the string is an
app or settings menu entry whose button has room for N cells.

Usage: extract_strings.py [--out po/messages.pot]
"""

import argparse
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
FIRMWARE = os.path.normpath(os.path.join(HERE, "..", ".."))
SOURCE_DIRS = ["application", "common"]
SKIP_DIRS = {"hw", "lcd", "debug_pmem", "audio_test", "sdusb"}
# Developer-only screens and non-UI code.
SKIP_FILE = re.compile(r"debug|shell|_test|usb_serial|^ui_font_|^bitmap|^ff|^png|^i2cdev|^lcd_|^portapack_|^chibios")

LITERAL = re.compile(r'(?<![\w\'])"((?:[^"\\\n]|\\.)*)"')
SKIP_LINE = re.compile(r'^\s*#\s*(include|define|pragma|if|error)|\bLOG|printf|write_line|log_|logger|\blog\(|'
                       r'BoundSetting|SettingsStore|static_assert|strcmp|starts_with|ends_with|find\(|== *"|"sv')
NOT_UI = re.compile(r'^[\s\W\d_]*$|^/|\.(txt|bin|ini|wav|c16|c8|cu8|png|bmp|ppma|ppmp|db|csv|TXT|C16|BIN|PNG|BMP|CSV)$|'
                    r'%[0-9.\-]*[sdxXlucf]|^\w+_\w+$|::|^[0-9A-Fa-f ]{6,}$|\\x')
MENU_LINE = re.compile(r'app_name =|ViewFactory<|nav_\.push<|\bpush<\w+View>|GridItem')
LOCATION = re.compile(r'\b(UTILITIES|RX|TX|DEBUG|HOME|SETTINGS|GAMES|TRX)\b')
# Home, Utilities, Games and Settings are 2-column menus (14 cells per
# button), the others 3-column (9 cells). See BtnGridView::set_max_rows.
WIDE_MENUS = {"UTILITIES", "HOME", "SETTINGS", "GAMES"}


def menu_cells(code, file_text, rel):
    loc = LOCATION.search(code)
    if not loc and "app_name =" in code:
        loc = re.search(r"menu_location = \*/\s*app_location_t::(\w+)", file_text)
    if loc:
        return 14 if loc.group(1) in WIDE_MENUS else 9
    if rel.endswith("ui_settings.cpp") and "nav_.push<" in code:
        return 14
    return 9


def unescape(s):
    return bytes(s, "latin-1").decode("unicode_escape")


def escape_po(s):
    return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t")


def scan():
    found = {}
    for top in SOURCE_DIRS:
        for root, dirs, files in os.walk(os.path.join(FIRMWARE, top)):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
            for name in sorted(files):
                if not name.endswith((".cpp", ".hpp")) or SKIP_FILE.search(name):
                    continue
                path = os.path.join(root, name)
                rel = os.path.relpath(path, FIRMWARE)
                with open(path, encoding="utf-8", errors="replace") as f:
                    file_text = f.read()
                for lineno, line in enumerate(file_text.splitlines(), 1):
                    code = line.split("//", 1)[0] if "app_name =" not in line else line
                    if SKIP_LINE.search(code):
                        continue
                    for m in LITERAL.finditer(code):
                        try:
                            text = unescape(m.group(1))
                            text.encode("latin-1")
                        except (UnicodeDecodeError, UnicodeEncodeError, ValueError):
                            continue
                        if len(text) < 2 or len(text) > 40 or "\x1b" in text or NOT_UI.search(text):
                            continue
                        if sum(c.isalpha() for c in text) < 2:
                            continue
                        entry = found.setdefault(text, {"refs": [], "context": code.strip()[:110], "menu": 0})
                        entry["refs"].append(f"{rel}:{lineno}")
                        if MENU_LINE.search(code):
                            cells = menu_cells(code, file_text, rel)
                            entry["menu"] = min(entry["menu"] or cells, cells)
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default=os.path.join(HERE, "po", "messages.pot"))
    args = ap.parse_args()

    found = scan()
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        f.write('msgid ""\nmsgstr ""\n"Content-Type: text/plain; charset=UTF-8\\n"\n\n')
        for text in sorted(found, key=lambda t: found[t]["refs"][0]):
            e = found[text]
            if e["menu"]:
                f.write(f"#. [menu:{e['menu']}]\n")
            f.write("#. " + e["context"] + "\n")
            f.write("#: " + " ".join(e["refs"][:4]) + (" ..." if len(e["refs"]) > 4 else "") + "\n")
            f.write(f'msgid "{escape_po(text)}"\nmsgstr ""\n\n')
    print(f"{args.out}: {len(found)} strings, {sum(bool(e['menu']) for e in found.values())} menu entries")


if __name__ == "__main__":
    main()
