# Mayhem MCP server

Lets an AI assistant use a PortaPack that is connected over USB: open receivers, tune, read
the screen and the decoded messages, take screenshots, copy files and, if you allow it,
transmit and administer the device. It speaks the Model Context Protocol (MCP) and drives
the serial shell of the firmware.

## Start

It needs [uv](https://docs.astral.sh/uv/) and Mayhem on the device. Close Mayhem Hub first,
as only one program can have the serial port. On Linux your user has to be in the group that
owns the port, often `dialout`.

    uv run --directory /path/to/portapack-mayhem/tools/mcp mayhem-mcp --help

The clients start the server themselves. They all need the same command:

    uv run --directory /path/to/portapack-mayhem/tools/mcp mayhem-mcp

| Client | Setup |
| --- | --- |
| Claude Code | `claude mcp add mayhem -- ` and the command |
| Claude Desktop, Qwen Code, Gemini CLI | the JSON below, in their settings file |
| Antigravity | the JSON below, in `~/.gemini/config/mcp_config.json` |
| Codex CLI | `codex mcp add mayhem -- ` and the command |
| ChatGPT | through OpenAI's Secure MCP Tunnel, which runs the command on your computer |
| DeepSeek and local models | as the model of a client that supports MCP, such as OpenCode or Qwen Code |

    {
      "mcpServers": {
        "mayhem": {
          "command": "uv",
          "args": ["run", "--directory", "/path/to/portapack-mayhem/tools/mcp", "mayhem-mcp"]
        }
      }
    }

The Gemini web app only takes servers with a public address and a login of their own, which
this one does not have. Use Antigravity or Gemini CLI.

## What it may do

Options go at the end of the command. Without any, it can receive, press buttons and change
files on the SD card, but not transmit.

| Option | Effect |
| --- | --- |
| `--read-only` | Only looks: status, screen, screenshots and files |
| `--allow-transmit` | Adds the transmitting apps, `send_pocsag`, `send_flex` and `stop_transmit` |
| `--allow-admin` | Adds restart, modes, flashing, resets, memory, CPLD and raw shell commands |
| `--tx-seconds N` | Closes a transmitting app N seconds after the last input to it (120, 0 is never) |
| `--idle-seconds N` | Releases the serial port after N seconds without a command (120, 0 is never) |
| `--port`, `--files` | Serial port, and the folder for uploads and downloads (`~/PortaPack`) |
| `--http PORT` | Serves `http://127.0.0.1:PORT/mcp` with a token, for clients that cannot start it |

Without `--allow-admin`, input is also refused on the screens that do the same by hand: wiping the
card, resets, persistent memory, and the editors of memory and registers.

You are responsible for what the device transmits. Use a dummy load or a shielded box for
tests, and only frequencies you may use. Jammer and BLESpam are never opened, since they
only disturb the equipment of others.

## How transmitting is prevented

Firmware with the `txlock` command refuses to transmit in the transmitter itself, whatever is
opened or pressed. The server locks it when it connects, and unlocks it when it leaves. If the
server is killed, the lock stays until the device restarts or `txlock disable` is sent.

On older firmware the server goes by the names of the apps and the titles of the screens. That
stops a model from opening a transmitter by mistake, but it is not a guarantee: standalone
apps can have any title.

## Installing firmware

With `--allow-admin`, `upload_file` copies a `.ppfw.tar` package from the server's folder to
`/FIRMWARE` and `flash_firmware` installs it. The server first checks that the package is
complete and made for this board. Prefer the package to a `.bin`: it also replaces the apps on
the card, and apps of another build can crash.

## Firmware

It is made for 3.0.0 and later. Newer firmware removes these limits:

| Older firmware | With `txlock` |
| --- | --- |
| `sendpocsag` does not work | up to 80 characters |
| `sendflex` only works while FLEX TX is open | opens it |
| Tuning over serial up to 2147 MHz | the whole range |
| Tiles cannot be tapped without `--allow-transmit` | they can |
| Standalone apps (`.ppmp`) cannot be opened by name | they can |
| Messages only arrive while the server waits for them | kept between calls |
| BLE Rx only sends messages while `USB Log` is checked on its screen | always |
| Pop-ups and lists, such as those of files, only show in screenshots | text |
| Text typed where nothing takes it is lost | an error |
| A saved frequency above 4294 MHz comes back wrong when its app opens | it comes back |
| Reading the screen of DAB+ RX stops the device, so it is not opened | it can be read |

On 3.0.0 itself apps are only opened through the menus, as starting them over serial could
crash it.

## Limits

- **Tables and pictures have no text.** The tables of decoded signals, waterfalls, maps and the
  whole Spectrum app only show in a screenshot. A focused control without text is listed as
  `[Widget]`.
- **Only some apps take a frequency from `tune`**, such as Audio, Capture, POCSAG, Level and
  Looking Glass. The others answer with an error. There, press `select` on the frequency, type it
  in MHz with `type_text`, such as `868.95`, and press `select` again for Done MHz.
- **`type_text` needs a text field or keypad that is open.** Elsewhere a space or a line break is a
  press of the focused control, so the server refuses it.
- **The limit on transmitting only works while the server runs.** It closes the transmitting app after
  `--tx-seconds`, and when the client disconnects. If the server is killed or the USB cable is
  pulled while something transmits, the device goes on. Stop it on the device.
- **SubGhz Chat transmits without a press**: it says that you joined half a second after it opens,
  and that you left when it closes. The box for that is in its settings.
- **One program at a time has the port.** Each AI session runs its own server, which releases the
  port after `--idle-seconds` without a command, but not while an app that can transmit is open.
- **Large apps need free memory.** `open_app` refuses to start one when less than 12 kB is free in
  one piece, as it could stop the device. Restart the device then.

## If the device stops answering

Look at its screen. If it shows Guru Meditation or does not react, note the text, press RESET,
and go on: the server connects again by itself. Serial commands cannot revive a frozen device.
LEFT leaves the stack dump that DFU shows there. Do not hold DFU while the device starts, as that
starts its boot loader instead of Mayhem.

If it stops when an app opens, copy the apps of the same firmware build to `/APPS`. The firmware
only compares the version, which is the same for two builds of one commit with local changes.

## Tests

    uv run --directory tools/mcp pytest -n auto

They run against a simulated device. `test_policy.py` compares the lists of transmitting apps
and shell commands with the firmware sources, so it fails when an app or a command is added
and this server does not know it.
