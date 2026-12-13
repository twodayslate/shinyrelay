# Shiny Relay

This fork adds wireless ROM transfer and a local USB firmware installer for
the ModRetro Chromatic. Open **System → AirDrop** to receive `.gb` and `.gbc`
files via Finder AirDrop or the Local Wi-Fi command. The console can save to
its game library, SD card, or a compatible OpenAI DevDay cartridge.

- [Local installation, build, and restore guide](docs/AIRDROP.md)
- [Experimental EverDrive X7 file transfers through Chromatic USB](docs/everdrive-usb.md)
- [EverDrive X7 destinations for AirDrop and wireless Download](docs/everdrive-destinations.md)
- [Earlier Finder AirDrop preview](https://github.com/twodayslate/shinyrelay/releases/tag/v1.1.15-airdrop.5)

The upstream Shiny Relay overview follows.

Shiny Relay is a Wi-Fi link cable for the ModRetro Chromatic. It carries the Game Boy link
port over Wi-Fi, so link games (trades, battles, 2-player modes) work with no cable between
the two players. Games run unmodified: the game sees a normal link cable.

Shiny Relay is custom firmware for the Chromatic's FPGA and its ESP32 Wi-Fi chip. It is an
install, not an accessory, and the stock firmware can be put back.

Made by Shiny Gen (https://shinygen.ai). Page: https://shinyrelay.com.
Not made by, affiliated with or endorsed by ModRetro or Nintendo. "ModRetro Chromatic" and
"Game Boy" are named only to describe compatibility.

## What works

Tested on a real Chromatic over home Wi-Fi. In every test the other player was a computer
running the other side of the link (a Game Boy emulator speaking the Shiny Relay protocol).
Two Chromatics have not been tested against each other yet.

| Game | What was tested | Result |
|---|---|---|
| Link test ROM (linktest) | bytes both ways, Chromatic as either side | 0 errors |
| Tetris DX | 2-player VS matches, start to finish | works |
| Pokemon Gold / Silver | trades, both directions | works |
| Pokemon Yellow | trade with another Yellow | works |

Not yet verified on the Chromatic: Pokemon battles at the Cable Club, Pokemon Crystal,
real-time link games. Fast action link games run slower than over a cable, because every
byte crosses the network and back.

## What is in this release

| Path | What |
|---|---|
| `fpga/` | the Chromatic FPGA design (ModRetro's open-source release, Gameboy_MiSTer based) with the Shiny Relay changes: the link port to ESP32 bridge, the network window, power hints |
| `mcu/` | the Chromatic ESP32 firmware (ModRetro's open-source release) with the Shiny Relay Wi-Fi link, the online relay client and the OSD pages |
| `docs/USER_GUIDE.md` | menus, pairing, LAN and online play, power, troubleshooting |
| `docs/BUILDING.md` | how to build both parts from this tree |
| `docs/PROTOCOL.md` | the link protocol (CWL2) between the FPGA, the ESP32 and the other player |
| `docs/NETWORK_WINDOW.md` | the network window: how a Game Boy program reaches the ESP32 |
| `CHANGES.md` | every change against the ModRetro upstream commit |
| `NOTICE.md`, `LICENSES/` | licenses and third-party notices |

The installer (a separate download) flashes the prebuilt images made from this tree. It
backs up both stock flash chips first, checks every chip ID, and can restore the backup.

## Install (users)

**In the browser (recommended):** open shinyrelay.com/install in desktop Chrome or Edge, connect
the Chromatic over USB, click Check, then Install. The page backs up both firmware chips
first and makes you save the backup files (it reads them back to check them) before it
writes anything. Nothing is uploaded.

**Desktop app (alternative, macOS):** unzip the installer and double-click
`Shiny Relay Installer.command`. Choose `1` (check only), then `2` (install). Backups go to
`~/ShinyRelay/backups`.

Both ways can restore the stock firmware from your backup. The ModRetro Update Tool installs
official firmware too. Full steps, Wi-Fi setup, menus and troubleshooting:
`docs/USER_GUIDE.md`.

## Build (builders)

See `docs/BUILDING.md`. In short:

* FPGA: Gowin EDA V1.9.12.04 (Standard edition with a license; the Education edition does
  not include the GW5A-25 part), project `fpga/esp32t/evt1_x2.gprj`, script
  `fpga/esp32t/build_evt1_x2.sh`. Output `fpga/esp32t/impl/pnr/evt1_x2.fs`.
* ESP32: ESP-IDF v5.3, `cd mcu && idf.py set-target esp32 && idf.py build`. Output in
  `mcu/build/`.

## License

The FPGA design and the ESP32 firmware are GPL-3.0 (see `LICENSES/GPL-3.0.txt`), as in
ModRetro's releases. Third-party parts keep their own licenses; `NOTICE.md` lists them,
including the parts that are not open source (Gowin's encrypted USB IP and Espressif's
Wi-Fi libraries).
