"""Compare the lists in this package with the firmware sources, if they are around."""

import re
from pathlib import Path

import pytest

from mayhem_mcp import device, link, policy

APPLICATION = Path(__file__).parents[3] / "firmware/application"
pytestmark = pytest.mark.skipif(not APPLICATION.is_dir(), reason="not in the Mayhem repository")

# What starts the transmitter, directly or through the parts that apps share.
TRANSMITS = re.compile(r"transmitter_model\.enable\(|Direction::Transmit|OOKFile|start_ook_file_tx|ReplayThread")
TITLE = re.compile(r'title\(\) const override\s*\{\s*return "([^"]*)"')
INTERNAL_TX = {
    "ble_tx_app": "bletx",
    "ui_encoders": "ooktx",
    "ui_mictx": "microphone",
    "ui_playlist": "replay",
    "ui_rds": "rdstx",
    "ui_recon": "recon",
    "ui_touchtunes": "touchtune",
}


def text(path: Path) -> str:
    return path.read_text("utf-8", "replace")


def external_transmitters():
    for main in APPLICATION.glob("external/*/main.cpp"):
        sources = "".join(text(p) for p in main.parent.glob("*.[ch]pp"))
        if TRANSMITS.search(sources):
            yield re.search(r"\.external_app\.app_([a-z0-9_]+)\.application_information", text(main))[1], set(TITLE.findall(sources))


def test_internal_apps():
    source = text(APPLICATION / "ui_navigation.cpp")
    table = source[source.index("NavigationView::AppList NavigationView::appList") :]
    ids = set(re.findall(r'^\s*\{"([a-z0-9_]+)", "', table[: table.index("};")], re.M))
    assert len(ids) > 30
    assert ids == policy.INTERNAL_APPS


def test_every_transmitter_is_listed():
    found = dict(external_transmitters())
    assert len(found) > 40
    assert not set(found) - policy.TX_APPS
    assert not set().union(*found.values()) - policy.TX_TITLES - {""}


def test_internal_transmitters():
    for name, app in INTERNAL_TX.items():
        assert app in policy.TX_APPS
        assert set(TITLE.findall(text(APPLICATION / f"apps/{name}.hpp"))) & policy.TX_TITLES, name
    others = {p.stem for p in APPLICATION.glob("apps/*.cpp") if TRANSMITS.search(text(p))}
    assert others - set(INTERNAL_TX) <= {"ble_comm_app", "ui_standalone_view", "tpms_app"}, "a new app transmits"


def test_receivers_with_the_start_of_a_transmitters_title():
    """Short of room, the status bar shows POCSAG RX and POCSAG TX as POCSAG."""
    starts = {t[:n].strip() for t in policy.TX_TITLES for n in range(5, len(t) + 1)}
    for main in APPLICATION.glob("external/*/main.cpp"):
        app = re.search(r"\.external_app\.app_([a-z0-9_]+)\.application_information", text(main))[1]
        for title in set().union(*(TITLE.findall(text(p)) for p in main.parent.glob("*.hpp"))) - {""}:
            if app not in policy.TX_APPS and any(title.startswith(s) for s in starts if len(s) >= 5):
                assert policy.RX_TWINS.get(title) == app, title
    assert policy.screen_refusal("POCSAG", "pocsag", False, False) is None
    assert policy.screen_refusal("POCSAG", None, False, False)
    assert policy.screen_refusal("POCSAG TX", "pocsag", False, False)
    assert policy.screen_refusal("BLE TX", "blerx", False, False)  # It has a button for that.


def test_menus_take_input():
    for title in [*device.MENU_TITLES, ""]:
        assert policy.screen_refusal(title, None, False, False) is None, title


def test_editors_of_memory_and_registers():
    for name, titles in {"ui_debug": {"Memory Dump"}, "ui_settings": {"P.Mem Mgmt"}}.items():
        assert titles <= set(TITLE.findall(text(APPLICATION / f"apps/{name}.hpp"))) & policy.ADMIN_TITLES
    debug = text(APPLICATION / "apps/ui_debug.hpp")
    assert all('"Write"}' in debug.split(f"class {view} ")[1].split("\nclass ")[0] for view in ("RegistersView", "DebugMemoryDumpView"))
    assert '{"Reboot", ' in text(APPLICATION / "apps/ui_debug.cpp")
    assert policy.screen_refusal("", None, True, False, frozenset({"Update", "Write"}))
    assert policy.screen_refusal("", None, True, True, frozenset({"Update", "Write"})) is None


def test_the_lock_covers_every_way_to_transmit():
    keys = [p for p in APPLICATION.rglob("*.cpp") if "set_direction(rf::Direction::Transmit" in text(p)]
    assert {p.name for p in keys} == {"transmitter_model.cpp", "ui_standalone_view.cpp"}
    for path in keys:
        before = text(path).split("set_direction(rf::Direction::Transmit")[0]
        assert re.search(r"config_tx_disabled\(\) \|\| (portapack::)?tx_locked", before), path


def test_every_shell_command_is_used():
    sources = [text(APPLICATION / name) for name in ("usb_serial_shell.cpp", "usb_serial_shell_filesystem.hpp", "shell.cpp")]
    commands = {c for s in sources for c in re.findall(r'\{"([a-z0-9_]+)", *(?:cmd_\w+|cpld_info)\}', s)} | {"help", "exit"}
    assert len(commands) == 58
    used = text(Path(device.__file__)) + text(Path(link.__file__))
    assert not {c for c in commands if not re.search(rf"\b{c}\b", used.split('"""The PortaPack', 1)[-1])}


def test_limits_of_the_shell():
    header = text(APPLICATION / "shell.hpp")
    assert int(re.search(r"define SHELL_MAX_LINE_LENGTH (\d+)", header)[1]) - 1 == link.MAX_LINE
    assert int(re.search(r"define SHELL_MAX_ARGUMENTS (\d+)", header)[1]) == link.MAX_ARGS
