import subprocess
import sys

import pytest

from mayhem_mcp import link
from mayhem_mcp.link import DeviceError, Link, NotResponding


def test_prompt_inside_a_reply(sim, connect):
    assert connect(sim).read("/LOGS/POCSAG.TXT") == b"one\r\nch> two\r\nthree\r\n"


@pytest.mark.parametrize("line", ["ls /" + "x" * 60, "ls a b c d e f g", "ls /caf\u00e9", "ls a  b", "ls a\rreboot", ""])
def test_lines_that_the_firmware_would_change(line):
    with pytest.raises(DeviceError):
        Link.check(line)


def test_longest_line():
    assert len(Link.check("ls /" + "x" * 59)) == 63


def test_recovers_from_a_cut_off_upload(sim, connect):
    first = connect(sim)
    first.connect()
    first.link.command("fopen /A.BIN")
    first.link.send("fwb 4096")
    first.link.read_until(b"\n", 2)
    first.link.write(b"x" * 1000)
    first.link.close()  # The program ends here.
    second = connect(sim)
    assert second.size("/LOGS/POCSAG.TXT") == 21
    second.write("/B.TXT", b"abc")  # The file that was left open is in the way.
    assert sim.files["/B.TXT"] == b"abc"


def test_frozen_device(sim, connect, monkeypatch):
    pp = connect(sim)
    pp.connect()
    sim.frozen = True
    with pytest.raises(NotResponding, match="RESET"):
        pp.link.command("systime", timeout=0.3)
    assert not pp.link.is_open
    sim.frozen = False
    assert pp._run("systime") == "1234"  # It connects again.


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="reads /proc")
def test_names_the_program_that_has_the_port(sim, connect):
    other = subprocess.Popen([sys.executable, "-c", "import sys; f = open(sys.argv[1]); print('ready', flush=True); input()", sim.port], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    try:
        other.stdout.readline()
        with pytest.raises(DeviceError, match=str(other.pid)):
            connect(sim).connect()
    finally:
        other.communicate(b"\n")


def test_old_firmware_gets_small_writes():
    class Port:
        out_waiting = 0
        sent = []

        def write(self, data):
            self.sent.append(len(data))

    one = Link()
    one._port = Port()
    one.write(b"x" * 150)
    one.packet = 512
    one.write(b"x" * 150)
    assert Port.sent == [64, 64, 22, 150]


@pytest.mark.parametrize("usb, text", [(link.USB_HACKRF, "HackRF mode"), (link.USB_DFU, "DFU"), (None, "No PortaPack")])
def test_explains_a_missing_device(monkeypatch, usb, text):
    class Port:
        vid, pid = usb or (1, 2)
        device = "/dev/x"

    monkeypatch.setattr(link.list_ports, "comports", lambda: [Port])
    with pytest.raises(DeviceError, match=text):
        link.find_port()
