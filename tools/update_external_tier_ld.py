#!/usr/bin/env python3
"""Generate the external app linker script from the per-app "tier.txt" markers.

Each folder in firmware/application/external/ is an external app. An optional
"tier.txt" in the folder holds a single integer (default 0 when missing): the
first build tier in which the app is compiled INTO the firmware (internal).
   0  never internal: external in all builds
   1  internal in tier 1 (2 MB, PortaRF) and tier 2 (HackRF Pro)
   2  internal in tier 2 only
  -1  disabled: left out of every .ld file and not checked against
      ui_navigation.cpp or external.cmake
An optional "slim" flag after the tier number (e.g. "0 slim") keeps the app's
linker rule narrow (namespace-only) so its TU-local .rodata/static sections
stay in main flash instead of counting against the app's m4_code budget.
The tier 0 build (<= 1 MB) is always all-external, so tier 0 contains every
enabled app; tier T contains the apps with value 0 or > T.

The app's section name (app_<name>) is read from the
".external_app.app_<name>.application_information" attribute in its sources
(it can differ from the folder name, e.g. foxhunt -> foxhunt_rx).

Region layout: 32k regions, contiguous, 0x10000 step starting at 0xADB10000,
sorted alphabetically by section name.

It also verifies firmware/application/ui_navigation.cpp: an app with value N >= 1
must be #included from "external/<dir>/" inside a "#if FLASH_TIER >= N" block,
and an app with value 0 must not be included at all. Finally every enabled app
must be in external.cmake: its main.cpp in EXTCPPSRC and its section name in
EXTAPPLIST (commented-out entries don't count). Any mismatch is reported and
the script exits with status 1.

Usage:
  tools/update_external_tier_ld.py [--check]
  tools/update_external_tier_ld.py --tier {0,1,2} --output <path/to/external.ld> [--check]
"""
import argparse
import re
import sys
from pathlib import Path

EXT_DIR = Path(__file__).resolve().parent.parent / "firmware" / "application" / "external"
TIERS = (0, 1, 2)
TIER_FLAGS = {"slim"}
LOCAL_SECTIONS = (
    ".rodata .rodata.str* .rodata.C.* .rodata.CSWTCH.* "
    ".rodata._ZL* .text._ZL* .text._ZN12_GLOBAL__N_1*"
)
BASE = 0xADB10000
STEP = 0x10000
LEN_K = 32

SECTION_RE = re.compile(r'section\(\s*"\.external_app\.app_(\w+)\.application_information"')

LD_HEADER = """/*
    Copyright (C) 2023 Bernd Herzog
    Copyright (C) 2024 Mark Thompson

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

MEMORY
{
    /*
     * External apps: regions can't overlap so addresses are corrected after build.
     * Picking uncommon address values for search & replace in binaries (no false positives) - 0xADB00000-0xADEF0000 seems to be good.
     * Also need to consider processor memory map - reading 0xADxxxxxx generates a fault which may be better than unexpected behavior.
     * External app address ranges below must match those in python file "external_app_info.py".
     */
"""


def read_tier(app_dir):
    f = app_dir / "tier.txt"
    if not f.exists():
        return 0, False
    text = re.sub(r'(#|//).*', '', f.read_text()).strip()
    tokens = text.split()
    if not tokens or not re.fullmatch(r'-?\d+', tokens[0]) or int(tokens[0]) not in (-1, *TIERS):
        sys.exit(f"{f}: expected a single number in {TIERS} or -1 (optional flags: {sorted(TIER_FLAGS)}), got {text!r}")
    flags = set(tokens[1:])
    unknown = flags - TIER_FLAGS
    if unknown:
        sys.exit(f"{f}: unknown flag(s) {sorted(unknown)}; allowed: {sorted(TIER_FLAGS)}")
    return int(tokens[0]), "slim" in flags


def find_section_name(app_dir):
    names = set()
    for f in sorted(app_dir.rglob("*")):
        if f.suffix in (".cpp", ".hpp", ".h", ".c"):
            names.update(SECTION_RE.findall(f.read_text(errors="ignore")))
    if len(names) != 1:
        sys.exit(f"{app_dir.name}: expected exactly one application_information section, found {sorted(names)}")
    return names.pop()


def scan_apps():
    apps = {}
    for d in sorted(p for p in EXT_DIR.iterdir() if p.is_dir()):
        if not (d / "main.cpp").exists():
            continue
        name = find_section_name(d)
        if name in apps:
            sys.exit(f"duplicate section name {name}: {apps[name]['dir']} and {d.name}")
        tier, slim = read_tier(d)
        apps[name] = {"dir": d.name, "tier": tier, "slim": slim}
    return apps


def generate(tier, order, apps):
    sel = [n for n in order if apps[n]["tier"] == 0 or apps[n]["tier"] > tier]
    out = [LD_HEADER]
    width = max((len(n) for n in sel), default=0)
    for i, n in enumerate(sel):
        out.append(f"    ram_external_app_{n:<{width}} (rwx) : org = 0x{BASE + i * STEP:08X}, len = {LEN_K}k\n")
    out.append("}\n\nSECTIONS\n{\n")
    blocks = []
    for n in sel:
        app_dir = apps[n]["dir"]
        pat = f"*/external/{app_dir}/*(*ui*external_app*{n}*);"
        extra = "" if apps[n]["slim"] else f"\n        */external/{app_dir}/*({LOCAL_SECTIONS});"
        blocks.append(
            f"    .external_app_{n} : ALIGN(4) SUBALIGN(4)\n    {{\n"
            f"        KEEP(*(.external_app.app_{n}.application_information));\n"
            f"        {pat}{extra}\n    }} > ram_external_app_{n}\n")
    out.append("\n".join(blocks))
    out.append("}\n")
    return "".join(out), len(sel)


NAV_FILE = EXT_DIR.parent / "ui_navigation.cpp"
IF_TIER_RE = re.compile(r'#\s*if\s+FLASH_TIER\s*>=\s*(\d+)')
INCLUDE_RE = re.compile(r'#\s*include\s+"external/([^/"]+)/')


def check_navigation(apps):
    """Return a list of error strings for includes that don't match the tier markers."""
    by_dir = {a["dir"]: (n, a["tier"]) for n, a in apps.items() if a["tier"] >= 0}
    stack, guards = [], {}
    for lineno, line in enumerate(NAV_FILE.read_text().splitlines(), 1):
        stripped = line.strip()
        if re.match(r'#\s*if', stripped):
            m = IF_TIER_RE.match(stripped)
            stack.append(int(m.group(1)) if m else 0)
        elif re.match(r'#\s*(else|elif)', stripped) and stack:
            stack[-1] = 0  # the opposite branch is not tier-guarded
        elif re.match(r'#\s*endif', stripped) and stack:
            stack.pop()
        m = INCLUDE_RE.match(stripped)
        if m:
            guards.setdefault(m.group(1), []).append((max(stack, default=0), lineno))
    errors = []
    for d, (name, tier) in sorted(by_dir.items()):
        found = guards.get(d, [])
        if tier == 0:
            for g, ln in found:
                errors.append(f"{NAV_FILE.name}:{ln}: {d} is marked 0 (never internal) but is included")
            continue
        want = tier
        if not found:
            errors.append(f"{NAV_FILE.name}: {d} is marked {tier} but has no #include \"external/{d}/...\" under #if FLASH_TIER >= {want}")
        for g, ln in found:
            if g != want:
                errors.append(f"{NAV_FILE.name}:{ln}: {d} is marked {tier}, include must be under '#if FLASH_TIER >= {want}' (found {g or 'no guard'})")
    return errors


def check_external_cmake(apps):
    text = re.sub(r'#[^\n]*', '', (EXT_DIR / "external.cmake").read_text())

    def block(var):
        m = re.search(r'set\(\s*' + var + r'\b(.*?)\)', text, re.S)
        if not m:
            sys.exit(f"external.cmake: cannot find set({var} ...)")
        return m.group(1)

    srcs = set(re.findall(r'external/([^/\s]+)/main\.cpp', block("EXTCPPSRC")))
    listed = set(block("EXTAPPLIST").split())
    errors = []
    for name, a in sorted(apps.items()):
        if a["tier"] < 0:
            continue
        if a["dir"] not in srcs:
            errors.append(f"external.cmake: {a['dir']}/main.cpp is not in EXTCPPSRC (or is commented out)")
        if name not in listed:
            errors.append(f"external.cmake: {name} is not in EXTAPPLIST (or is commented out)")
    return errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", type=int, choices=TIERS, help="generate linker script for a single flash tier")
    ap.add_argument("--output", type=Path, help="output path for the generated linker script (requires --tier)")
    ap.add_argument("--check", action="store_true", help="don't write, exit 1 if checks fail or output is out of date")
    args = ap.parse_args()

    if args.output is not None and args.tier is None:
        ap.error("--output requires --tier")

    apps = scan_apps()
    order = sorted(n for n in apps if apps[n]["tier"] >= 0)
    stale = False

    tiers_to_report = (args.tier,) if args.tier is not None else TIERS
    for tier in tiers_to_report:
        text, count = generate(tier, order, apps)
        if args.output is not None:
            current = args.output.read_text() if args.output.exists() else None
            if current != text:
                stale = True
                if not args.check:
                    args.output.parent.mkdir(parents=True, exist_ok=True)
                    args.output.write_text(text)
        last_end = BASE + count * STEP - STEP + LEN_K * 1024 if count > 0 else BASE
        print(f"tier {tier}: {count} apps, last region ends at 0x{last_end:08X}")
    print(f"total apps: {len(order)} enabled, {len(apps) - len(order)} disabled")

    errors = check_navigation(apps) + check_external_cmake(apps)
    for e in errors:
        print("ERROR:", e, file=sys.stderr)
    if args.check and stale:
        print("out of date")
    if errors or (args.check and stale):
        sys.exit(1)


if __name__ == "__main__":
    main()
