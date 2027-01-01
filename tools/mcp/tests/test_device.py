import io
import tarfile
import threading
import time
import zlib

import pytest
from simulator import Simulator

from mayhem_mcp import device
from mayhem_mcp.device import App, DeviceError, crc32_device, parse_apps, png

def wait_until(happened, seconds=5):
    end = time.monotonic() + seconds
    while not happened():
        assert time.monotonic() < end
        time.sleep(0.02)


# Screen and status


def test_status(sim, connect):
    text = connect(sim).status()
    assert "Mayhem Version:   test" in text
    assert ("locked in the firmware" if sim.new else "refused by this server") in text


def test_screen(sim, connect):
    pp = connect(sim)
    sim.app = "audio"
    assert [str(i) for i in pp.screen()] == ["  [Text] Audio RX", "> [FrequencyField] 100", "  [Text] first\nsecond"]


def pixels(picture: bytes, width: int, height: int) -> list[bytes]:
    at = picture.index(b"IDAT")
    data = zlib.decompress(picture[at + 4 : at + 4 + int.from_bytes(picture[at - 4 : at])])
    assert len(data) == height * (width * 3 + 1)
    return [data[y * (width * 3 + 1) + 1 :][: width * 3] for y in range(height)]


@pytest.mark.parametrize("full", [False, True])
def test_screenshot(sim, connect, full):
    rows = pixels(connect(sim).screenshot(full, 1), sim.width, sim.height)
    assert rows[0] == (b"\x00\x00\xff" * 20 if full else b"\0" * 57 + b"\xff\0\0")


def test_png_scale():
    assert pixels(png(1, 1, b"abc", 2), 2, 2) == [b"abcabc"] * 2


def test_wait_for(sim, connect):
    pp = connect(sim)
    assert pp.wait_for("receive", 5)[0]
    assert not pp.wait_for("nothing like this", 0.1)[0]


# Apps


def test_apps(sim, connect):
    apps = connect(sim).apps()
    assert App("recon", "Recon", "HOME" if sim.new else "OTHER") in apps
    assert App("audio", "Audio", "RX") in apps
    assert len(apps) == 14


def test_apps_that_share_a_line():
    reply = "recon Recon capture Capture audio Audio [RX]\nsnake Snake wav_view WAV View [UTIL]\nok"
    apps = parse_apps(reply, {"recon", "capture", "audio", "snake", "wav_view"})
    assert [(a.id, a.name, a.category) for a in apps] == [
        ("recon", "Recon", "OTHER"),
        ("capture", "Capture", "OTHER"),
        ("audio", "Audio", "RX"),
        ("snake", "Snake", "OTHER"),
        ("wav_view", "WAV View", "UTIL"),
    ]


def test_open_app(sim, connect):
    pp = connect(sim)
    assert pp.open_app("Audio")[0].text == "Audio RX"
    assert sim.app == "audio"
    with pytest.raises(DeviceError, match="Similar: notepad"):
        pp.open_app("note")
    with pytest.raises(DeviceError, match="rtty_rx, rtty_tx"):
        pp.open_app("RTTY")


def test_low_memory(sim, connect):
    sim.free = 9000
    with pytest.raises(DeviceError, match="9000 bytes"):
        connect(sim).open_app("audio")
    assert sim.app is None


# Transmitting


def test_no_transmitter_without_the_right(sim, connect):
    pp = connect(sim)
    for app in ("rtty_tx", "recon", "remote", "jammer", "sd_wipe"):
        with pytest.raises(DeviceError):
            pp.open_app(app)
    for send in (lambda: pp.send_pocsag(1, "x", 1200, 2, "A", False), lambda: pp.send_flex(1, "x", 0)):
        with pytest.raises(DeviceError, match="--allow-transmit"):
            send()
    assert sim.app is None and not sim.sent


def test_no_transmitter_through_the_menu(sim, connect):
    pp = connect(sim)
    pp.press(["down", "select"])
    assert sim.menu == "Transmit"
    with pytest.raises(DeviceError, match="can transmit"):
        pp.press(["select"])
    assert sim.app is None


def test_no_input_to_a_transmitter_someone_opened(sim, connect):
    pp = connect(sim)
    sim.app = "pocsag_tx"
    if sim.new:
        pp.press(["down"])  # The firmware has the lock, so this is harmless.
        assert sim.txlock
        return
    for act in (lambda: pp.press(["select"]), lambda: pp.tap(5, 5), lambda: pp.type_text("x"), lambda: pp.tune(1000)):
        with pytest.raises(DeviceError, match="can transmit"):
            act()
    pp.back()
    assert sim.app is None


def test_receiver_with_the_title_of_a_transmitter(sim, connect):
    pp = connect(sim)
    pp.open_app("rtty_rx")
    pp.press(["down"])
    pp.home()
    sim.app = "rtty_tx"
    if not sim.new:
        with pytest.raises(DeviceError, match="can transmit"):
            pp.press(["down"])


def test_never_opens_a_jammer(sim, connect):
    with pytest.raises(DeviceError, match="only disturbs"):
        connect(sim, transmit=True, admin=True).open_app("jammer")


@pytest.mark.parametrize("options, locks", [({}, True), ({"transmit": True}, False), ({"lock_tx": False}, False)])
def test_lock_is_held_while_connected(connect, options, locks):
    sim = Simulator()
    pp = connect(sim, **options)
    pp.connect()
    assert sim.txlock == locks
    pp.close()
    assert not sim.txlock


def test_pages(sim, connect):
    pp = connect(sim, transmit=True)
    pp.send_pocsag(1234, "hello", 512, 2, "B", True)
    pp.send_flex(77, "world", 1)
    assert sim.sent == [("1234 512 2 B I", b"hello"), ("77 1", b"world")]
    if not sim.new:
        with pytest.raises(DeviceError, match="at most 30"):
            pp.send_pocsag(1, "x" * 31, 1200, 2, "A", False)
        assert "appstart flex_tx" in sim.lines  # Or the firmware drops the page.


def test_transmitter_closes_by_itself(sim, connect):
    pp = connect(sim, transmit=True, tx_seconds=0.5)
    pp.open_app("pocsag_tx")
    assert sim.app == "pocsag_tx"
    time.sleep(1.2)
    with pp.lock:
        assert sim.app is None


def test_transmitter_closes_with_the_server(sim, connect):
    pp = connect(sim, transmit=True)
    pp.open_app("pocsag_tx")
    pp.close()
    assert sim.app is None


def test_transmitter_closes_with_the_server_without_a_limit(sim, connect):
    pp = connect(sim, transmit=True, tx_seconds=0, idle_seconds=0.2)
    pp.open_app("rtty_tx")
    time.sleep(0.6)
    assert sim.app == "rtty_tx" and pp.link.is_open  # Nobody else could close it.
    pp.close()
    assert sim.app is None


def test_transmitter_closes_once_the_device_answers_again(sim, connect, monkeypatch):
    pp = connect(sim, transmit=True, tx_seconds=0.2)
    pp.open_app("rtty_tx")
    home, tries = pp.home, []

    def fails_at_first():
        tries.append(1)
        if len(tries) < 5:
            raise DeviceError("not now")
        return home()

    monkeypatch.setattr(pp, "home", fails_at_first)
    monkeypatch.setattr(device, "TX_RETRY", 0.05)
    wait_until(lambda: sim.app is None)
    assert len(tries) == 5


@pytest.mark.parametrize("wait", ["messages", "download"])
def test_stopping_goes_before_a_long_wait(sim, connect, tmp_path, wait):
    pp = connect(sim, transmit=True)
    sim.files["/BIG"] = bytes(6_000_000)
    pp.open_app("rtty_tx")
    work = {"messages": lambda: pp.messages(20), "download": lambda: pp.download("/BIG", tmp_path / "big")}[wait]
    thread = threading.Thread(target=work, daemon=True)
    thread.start()
    time.sleep(0.2)
    start = time.monotonic()
    pp.home()
    assert sim.app is None and time.monotonic() - start < 2
    if wait == "download":
        thread.join(5)
        assert (tmp_path / "big.part").stat().st_size < 6_000_000


def test_locks_again_after_a_damaged_start(connect):
    sim = Simulator()
    pp = connect(sim)
    sim.garble = "txlock enable"
    with pytest.raises(DeviceError):
        pp.screen()
    assert not pp.link.is_open
    sim.txlock = False
    pp.screen()
    assert sim.txlock


def test_a_tapped_tile_is_checked(connect):
    sim = Simulator()
    sim.height = 320
    pp = connect(sim, transmit=True)

    def tap(menu, tile):
        pp.home()
        sim.menu = menu
        return pp.tap(5, 20 + 32 * sim._tiles().index(tile))

    for menu, tile, why in (("Transmit", "Jammer", "only disturbs"), ("Utilities", "Wipe SDCard", "can erase")):
        with pytest.raises(DeviceError, match=f"{why}.*closed again"):
            tap(menu, tile)
        assert sim.app is None
    tap("Transmit", "RTTY")
    assert sim.app == "rtty_tx" and pp._tx_open
    tap("Receive", "RTTY")
    assert sim.app == "rtty_rx" and not pp._tx_open


def test_releases_the_port_when_idle(sim, connect):
    pp = connect(sim, idle_seconds=0.4)
    pp.connect()
    time.sleep(1.2)
    with pp.lock:
        assert not pp.link.is_open


# Input, radio, messages


def test_type_text(sim, connect):
    text = "The quick brown fox jumps over the lazy dog, 1234567890."
    sim.text_field = True
    pp = connect(sim)
    assert pp.type_text(text)[-1].text == text
    assert sim.typed == text
    with pytest.raises(DeviceError, match="ASCII"):
        pp.type_text("caf\u00e9")


def test_type_without_a_text_field(sim, connect):
    pp = connect(sim)
    pp.open_app("audio")
    with pytest.raises(DeviceError, match="did not take"):
        pp.type_text("x")
    for text in ("a b", "\n"):
        with pytest.raises(DeviceError, match="would press '100'"):
            pp.type_text(text)
    assert not sim.typed and not sim.pressed


def test_the_focus_shows_without_text(connect):
    sim = Simulator()
    sim.text_field = True
    focused = [i for i in connect(sim).screen() if i.focused]
    assert [(i.kind, i.text) for i in focused] == [("TextEdit", "")]


def test_tap_outside(sim, connect):
    with pytest.raises(DeviceError, match="outside"):
        connect(sim).tap(20, 3)


def test_tune(sim, connect):
    pp = connect(sim)
    pp.open_app("audio")
    assert "100600000" in pp.tune(100_600_000)
    if sim.new:
        assert "2450000000" in pp.tune(2_450_000_000)
    else:
        with pytest.raises(DeviceError, match="2147483647"):
            pp.tune(2_450_000_000)
    pp.open_app("notepad")
    with pytest.raises(DeviceError, match="takes no frequency" if sim.new else "did not follow"):
        pp.tune(5000)


def test_messages(sim, connect):
    pp = connect(sim)
    pp.connect()
    sim.messages = ["RIC 1: hello", "RIC 2: ok"]
    assert pp.messages(0.3) == "RIC 1: hello\nRIC 2: ok"
    assert pp._run("systime") == "1234"
    if sim.new:
        assert sim.lines.count("asyncmsg buffer") == 1
        pp.messages(0)
        assert sim.lines.count("asyncmsg buffer") == 2  # BLE RX may have turned it off.


def test_messages_of_ble_rx(sim, connect):
    pp = connect(sim)
    pp.open_app("blerx")
    assert pp.messages(0) == ""
    assert ("USB Log" in pp.why_no_messages()) != sim.new


def test_notify(sim, connect):
    connect(sim).notify("Hi", "two\nlines", 3, "")
    assert sim.sent == [("3", b"Hi|two lines")]


# Files


def test_crc32_of_the_firmware():
    assert crc32_device(b"123456789") == 0xFC891918  # The check value of CRC-32/BZIP2.
    assert crc32_device(b"6789", crc32_device(b"12345")) == 0xFC891918


def test_read_parts(sim, connect):
    pp = connect(sim)
    assert pp.read("LOGS/POCSAG.TXT", -7) == b"three\r\n"
    assert pp.read("/LOGS/POCSAG.TXT", 5, 7) == b"ch> two"
    assert pp.read("/LOGS/POCSAG.TXT", 500) == b""  # A read of nothing stops older firmware.


def test_a_missing_file_is_not_made(sim, connect):
    pp = connect(sim)
    for ask in (pp.read, pp.crc, pp.list_dir, pp.delete):
        with pytest.raises(DeviceError, match="no file"):
            ask("/NOPE.TXT")
    assert "/NOPE.TXT" not in sim.files


def test_sizes_next_to_a_long_name(sim, connect):
    sim.files |= {"/F/A.BIN": b"12345", f"/F/{'x' * 60}.BIN": b"1"}
    lines = connect(sim).list_sizes("/F")
    assert "A.BIN  5 bytes" in lines
    assert any("too long" in line for line in lines)


def test_write_and_append(sim, connect):
    pp = connect(sim)
    pp.write("/A.TXT", b"a long first text")
    pp.write("/A.TXT", b"short")
    pp.write("/A.TXT", b"er", append=True)
    assert sim.files["/A.TXT"] == b"shorter"
    assert sim.open_file is None


def test_upload(sim, connect):
    data = bytes(range(256)) * 40
    connect(sim).upload("/A.BIN", data)
    assert sim.files["/A.BIN"] == data


def test_upload_goes_on(sim, connect):
    data = bytes(range(256)) * 2500
    pp = connect(sim)
    assert not pp.upload("/A.BIN", data, seconds=0)
    assert sim.files["/A.BIN"] == data[:262144]
    assert not pp.upload("/A.BIN", data, seconds=0)
    assert len(sim.files["/A.BIN"]) == 524288
    assert pp.upload("/A.BIN", data)
    assert sim.files["/A.BIN"] == data
    # Another content, or a file that changed meanwhile, starts from the beginning.
    assert not pp.upload("/A.BIN", data, seconds=0)
    assert pp.upload("/A.BIN", data[::-1])
    assert sim.files["/A.BIN"] == data[::-1]
    assert not pp.upload("/A.BIN", data, seconds=0)
    sim.files["/A.BIN"] = b"other"
    assert pp.upload("/A.BIN", data)
    assert sim.files["/A.BIN"] == data
    assert pp.upload("/EMPTY", b"") and sim.files["/EMPTY"] == b""


def test_download_goes_on_and_is_checked(sim, connect, tmp_path):
    data = bytes(range(256)) * 2000
    sim.files["/A.BIN"] = data
    pp, target = connect(sim), tmp_path / "a.bin"
    assert pp.download("/A.BIN", target, seconds=0) == (262144, 512000)
    assert not target.exists()
    assert pp.download("/A.BIN", target) == (512000, 512000)
    assert target.read_bytes() == data
    with pytest.raises(DeviceError, match="exists"):
        pp.download("/A.BIN", target)
    sim.damage = 1
    with pytest.raises(DeviceError, match="damaged"):
        pp.download("/A.BIN", tmp_path / "b.bin")
    assert [p.name for p in tmp_path.iterdir()] == ["a.bin"]


# Administration


def test_administration_needs_the_right(sim, connect):
    pp = connect(sim)
    for act in (
        pp.reboot,
        lambda: pp.switch("dfu"),
        lambda: pp.flash("/a.bin"),
        lambda: pp.reset_settings(True),
        lambda: pp.read_memory(0x10000000, 1),
        lambda: pp.write_memory(0x10000000, 1, 4),
        lambda: pp.cpld("info", "hackrf", "eeprom", ""),
        lambda: pp.command("help"),
    ):
        with pytest.raises(DeviceError, match="--allow-admin"):
            act()
    assert not sim.lines


def package(size: int) -> bytes:
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, length in (("APPS/a.ppma", 700), ("FIRMWARE/portapack-mayhem.bin", size)):
            entry = tarfile.TarInfo(name)
            entry.size = length
            tar.addfile(entry, io.BytesIO(bytes(length)))
    return out.getvalue()


def test_an_app_with_an_empty_list(sim, connect):
    pp = connect(sim)
    if sim.new:
        assert pp.open_app("dab_rx")
    else:
        with pytest.raises(DeviceError, match="stops this firmware"):
            pp.open_app("dab_rx")
        assert "appstart dab_rx" not in sim.lines


def test_flash_checks_the_file(sim, connect):
    pp = connect(sim, admin=True)
    good = package(1 << 20)
    for name, data, why in (
        ("/A.txt", good, "has to be"),
        ("/A.bin", bytes(4 << 20), "not for this board"),
        ("/B.ppfw.tar", package(4 << 20), "not for this board"),
        ("/C.ppfw.tar", good[:600_000], "incomplete"),
        ("/D.ppfw.tar", b"x" * 4096, "not a firmware package"),
        ("/E.ppfw.tar", b"", "incomplete"),
    ):
        sim.files[name] = data
        with pytest.raises(DeviceError, match=why):
            pp.flash(name)
    assert not [line for line in sim.lines if line.startswith("flash")]


def test_firmware_of_each_board(sim, connect):
    pp = connect(sim, admin=True)
    for size in (1, 2, 4):
        sim.files[f"/{size}.ppfw.tar"] = package(size << 20)
    for board, takes in (("PORTAPACK", {1}), ("PORTARF", {1, 2}), ("HPRO", {4})):
        sim.board = board
        for size in (1, 2, 4):
            if size in takes:
                pp._check_firmware(f"/{size}.ppfw.tar")
            else:
                with pytest.raises(DeviceError, match="not for this board"):
                    pp._check_firmware(f"/{size}.ppfw.tar")


def test_flash_waits_for_the_restart(sim, connect):
    sim.files["/A.ppfw.tar"] = package(1 << 20)
    pp = connect(sim, admin=True)
    sim.restarted = lambda port: setattr(pp.link, "wanted", port)
    sim.flash_works = False
    with pytest.raises(DeviceError, match="not installed"):
        pp.flash("/A.ppfw.tar")
    assert pp._run("systime") == "1234"
    sim.flash_works = True
    assert "Mayhem Version" in pp.flash("/A.ppfw.tar")
    assert pp._run("systime") == "1234"


def test_nothing_disturbs_an_installation(sim, connect, monkeypatch):
    sim.files["/A.ppfw.tar"] = package(1 << 20)
    pp = connect(sim, admin=True)
    monkeypatch.setattr(sim, "do_flash", lambda *path: (sim.say("Flashing started"), time.sleep(3)), raising=False)
    installed = pp._installed
    monkeypatch.setattr(pp, "_installed", lambda seconds: installed(0.5))
    assert "installing firmware" in pp.flash("/A.ppfw.tar")
    before = len(sim.lines)
    with pytest.raises(DeviceError, match="do not press RESET"):
        pp.status()
    pp.close()
    assert len(sim.lines) == before and not sim._input


def test_memory_addresses(sim, connect):
    pp = connect(sim, admin=True)
    for address, words in ((0x30000000, 1), (0x10000001, 1), (0x1001FFFC, 2)):
        with pytest.raises(DeviceError):
            pp.read_memory(address, words)
    pp.write_memory(0x10000004, 0xAB, 1)
    assert sim.lines[-1] == "write_memory 0x10000004 0xAB"


def test_raw_commands(sim, connect):
    pp = connect(sim, admin=True)
    assert pp.command("systime") == "1234"
    for line in ("fread -1", "fwb 0", "sendpocsag 1 0", "appstart jammer"):
        with pytest.raises(DeviceError):
            pp.command(line)
    if sim.new:
        assert pp.command("exit") == "ok"
    else:
        with pytest.raises(DeviceError, match="until the device restarts"):
            pp.command("exit")
