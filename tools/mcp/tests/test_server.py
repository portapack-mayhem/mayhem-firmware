import asyncio
import json
import os
import signal
import subprocess
import sys
from pathlib import Path

import pytest
from mcp import ClientSession
from mcp.client.stdio import StdioServerParameters, stdio_client
from simulator import Simulator

from mayhem_mcp import server
from mayhem_mcp.device import PortaPack

LEVELS = {(): 28, ("--read-only",): 10, ("--allow-transmit",): 31, ("--allow-admin",): 36, ("--allow-transmit", "--allow-admin"): 39}


def tools(flags, pp=None):
    args = server.arguments(list(flags))
    return asyncio.run(server.build(pp or PortaPack(), args).list_tools())


@pytest.mark.parametrize("flags", LEVELS)
def test_tools_of_each_level(flags):
    names = {t.name for t in tools(flags)}
    assert len(names) == LEVELS[flags]
    assert ("send_pocsag" in names) == ("--allow-transmit" in flags)
    assert ("flash_firmware" in names) == ("--allow-admin" in flags)


def test_reading_level_only_has_tools_that_read():
    assert {t.name for t in tools(["--read-only"]) if not t.annotations.read_only_hint} == {"download_file"}


def test_schemas_suit_every_client():
    """Some clients reject references and unions, or names over 63 characters with their prefix."""
    for t in tools(["--allow-transmit", "--allow-admin"]):
        assert len(f"mcp_mayhem_{t.name}") < 64
        assert t.description and t.annotations.title and t.output_schema is None
        for word in ("anyOf", "oneOf", "allOf", "$ref", "$defs", "exclusiveM", '"null"'):
            assert word not in json.dumps(t.input_schema), t.name


def test_flags_that_contradict():
    with pytest.raises(SystemExit):
        server.arguments(["--read-only", "--allow-transmit"])


@pytest.mark.parametrize("name", ["", "../x", "/etc/passwd", ".ssh", "a/b"])
def test_local_files_stay_in_the_folder(name, tmp_path):
    with pytest.raises(server.ToolError):
        server.local_path(tmp_path, name)


def test_http_needs_the_token():
    async def request(headers):
        sent = []

        async def app(scope, receive, send):
            sent.append({"status": 200})

        async def send(message):
            sent.append(message)

        await server.with_token(app, "secret")({"type": "http", "headers": headers}, None, send)
        return sent[0]["status"]

    assert asyncio.run(request([(b"authorization", b"Bearer secret")])) == 200
    assert asyncio.run(request([(b"authorization", b"Bearer other")])) == 401
    assert asyncio.run(request([])) == 401


def test_a_whole_session(tmp_path):
    sim = Simulator()

    async def session():
        params = StdioServerParameters(
            command=sys.executable,
            args=["-m", "mayhem_mcp", "--port", sim.port, "--files", str(tmp_path / "files")],
            env={"PYTHONPATH": str(Path(server.__file__).parents[1])},
        )
        async with stdio_client(params) as (read, write), ClientSession(read, write) as client:
            hello = await client.initialize()
            assert hello.server_info.name == "mayhem"
            assert "Transmitting is locked" in hello.instructions

            async def call(tool, **arguments):
                result = await client.call_tool(tool, arguments)
                return result.is_error, result.content[0]

            assert "Audio RX" in (await call("open_app", app="audio"))[1].text
            assert "433920000" in (await call("tune", frequency_hz=433920000))[1].text
            assert sim.txlock
            failed, answer = await call("open_app", app="rtty_tx")
            assert failed and "--allow-transmit" in answer.text
            assert (await call("screenshot"))[1].mime_type == "image/png"
            assert "ch> two" in (await call("read_file", path="/LOGS/POCSAG.TXT"))[1].text
            assert "verified" in (await call("download_file", path="/LOGS/POCSAG.TXT", name="a.txt"))[1].text
            assert (await call("press", buttons=["fire"]))[0]

    asyncio.run(asyncio.wait_for(session(), 30))
    assert (tmp_path / "files/a.txt").read_bytes() == sim.files["/LOGS/POCSAG.TXT"]
    assert not sim.txlock  # Released when the client left.


@pytest.mark.parametrize("name", ["SIGTERM", "SIGINT"])
def test_a_signal_releases_the_device(name, tmp_path):
    """Also while the client keeps the pipe open and sends nothing."""
    sim = Simulator()
    command = [sys.executable, "-m", "mayhem_mcp", "--port", sim.port, "--files", str(tmp_path), "--allow-transmit"]
    env = {**os.environ, "PYTHONPATH": str(Path(server.__file__).parents[1])}
    hello = {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "test", "version": "1"}}
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env) as process:

        def send(**message):
            process.stdin.write(json.dumps({"jsonrpc": "2.0", **message}).encode() + b"\n")
            process.stdin.flush()

        send(id=1, method="initialize", params=hello)
        process.stdout.readline()
        send(method="notifications/initialized")
        send(id=2, method="tools/call", params={"name": "open_app", "arguments": {"app": "rtty_tx"}})
        process.stdout.readline()
        assert sim.app == "rtty_tx"
        process.send_signal(getattr(signal, name))
        process.wait(5)
    assert sim.app is None
