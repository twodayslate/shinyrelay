# EverDrive GB X7 through the Chromatic USB connection

Experimental Shiny Relay backend for a **Game Boy EverDrive X7** with an SDHC or
SDXC card formatted as one MBR FAT32 partition. It is a file transfer command-line
tool, not a Finder disk or a USB mass-storage device. Other flash carts, original
EverDrive GB revisions, SD v1 cards, exFAT and multiple FAT32 partitions are not
supported by this implementation.

**A physical file-creation test passed on the attached X7/card.** The installed
firmware serializes console replies on its network task. Three dedicated test
sectors and a newly created text file were written and read back successfully;
the active SD save and all 128 KiB of SRAM remained unchanged. The bridge exited
normally. Earlier failed attempts and independent card-reader checks are retained
in the [validation report](everdrive-usb-validation.md). Large ROM uploads and
physical interrupted writes have not been qualified.

The existing FPGA network window loads a small SM83 program into Game Boy work
RAM. The real Game Boy CPU accesses the EverDrive registers and SPI controller;
the MCU forwards bounded requests over its existing USB serial console. This
avoids the cartridge engine's speculative reads and requires no additional FPGA
logic. Shiny Relay's compatible FPGA firmware is still required.
Console replies are handed to the network task rather than completing a response
from the console task, so multi-packet responses cannot race that task's state or
shared FPGA transmit buffer. Long console input is paced, with its complete echo
checked before the command's line terminator is sent.

The register/SPI reference is
[TXTReaderGB at b473b93](https://github.com/RodrigoCard/TXTReaderGB/tree/b473b93aa8e83988a23dc35e83aa2093d51cf00b/src/gb/everdrivex).
Startup also follows the
[v1.06 OS disassembly at 312066f](https://github.com/Q-Bert-Reynolds/everdrive-gb/tree/312066ffe2c9fbaca0c6e7c190791acd75f77b20):
enter the normal OS register configuration, send its startup clocks and use a
bounded CMD0 initialization loop. A completed non-idle CMD0 response is distinct
from an unknown data-write outcome; sector writes are never replayed automatically.

## Build and install the firmware

Use ESP-IDF **5.3.4**, its ESP32 tools, Python 3.9 or newer, and RGBDS. From the
repository root:

```sh
python3 mcu/components/nw/cartflash/sm83/make_everdrive.py
./tools/chromatic-airdrop build
./tools/chromatic-airdrop setup --fpga
./tools/chromatic-airdrop install --bootstrap --image mcu/build/airdrop/mcu_fw.bin
```

The last command displays a plan. Add `--apply` to install that exact build, or
omit `--bootstrap` if a compatible Shiny Relay FPGA/layout is already installed.
The existing installer backs up and verifies console firmware before writing it;
retain the reported backup directory for rollback with `chromatic-airdrop restore`.
Firmware installation restarts the console. Save the adventure in-game first.
Installing console firmware does not intentionally write the EverDrive's SD card
or game save RAM. It does not by itself back up the latest game save.

## Read first

```sh
python3 -m venv .venv-everdrive
.venv-everdrive/bin/pip install -r tools/requirements-everdrive.txt
.venv-everdrive/bin/python tools/chromatic-everdrive probe
.venv-everdrive/bin/python tools/chromatic-everdrive ls Games
.venv-everdrive/bin/python tools/chromatic-everdrive get \
  'GBCSYS/SAVE/Pokemon Yellow Legacy.srm' ./downloaded-save.srm
```

Connect only the intended Chromatic, or specify its `--port`. Each session uses
a new private directory under `~/Downloads/cartridge-backups/`; `--output` selects
another **new** directory. Do not run a second console/serial tool concurrently.
Entering the bridge restarts the cartridge; finish and save gameplay first.

Before any SD commands, both bridge variants demand two complete, in-order
128 KiB save-memory captures. The host writes both to durable private files,
compares them and checks the first 32 KiB for a valid Pokémon Yellow adventure.
If validation fails, SD initialization is refused. These checks establish a
recoverable capture, not battery retention across power-off. Foreign cartridge
headers and nonfunctional register readback are also rejected before SD access.
At the end, SRAM is read again and compared with the captured bytes.

## Create files

```sh
# Plan only; existing files are never replaced.
.venv-everdrive/bin/python tools/chromatic-everdrive put ./example.gbc 'Games/USB Test.gbc'
# Repeat with a fresh session directory and --apply to execute the plan.
.venv-everdrive/bin/python tools/chromatic-everdrive put ./example.gbc 'Games/USB Test.gbc' --apply
```

For this Pokémon setup, `install ROM SAVE --name 'Pokemon Yellow Legacy USB Test'
--apply` creates `Games/Pokemon Yellow Legacy USB Test.gbc` and
`GBCSYS/SAVE/Pokemon Yellow Legacy USB Test.srm`. Use a previously unused name.
The original active ROM/save pair remains in place, avoiding a pending EverDrive
save flush overwriting the newly imported save. The active SD save is also copied
to the private session directory before planning. Review hashes in `report.json`.

Transfers are limited to 8 MiB per file. Parent directories must already exist.
The Pokémon-specific CLI requires the known active save path shown above and a
32 KiB save for `install`. It is not yet a general-purpose file manager.

The default cartridge program has CMD24 compiled out. The separate write-capable
program only accepts single-sector CMD24 after the two SRAM captures and an
explicit host arming request. There are no arbitrary register writes, save-RAM
payload writes, SD erase/format commands or automatic write retries. Reads use
CRC16 verification; every written sector and completed file is read back.

## Interrupted transfers

All filesystem edits are planned in host memory. Before the first physical write,
the host durably records the SD CID, block count, intended file hashes and every
affected sector's original and replacement bytes. It checks all source sectors
again, then records an in-flight index before each write. File data is written
before FAT links and directory entries. Existing filenames, I/O-error flags,
different relevant FAT copies and inconsistent boot sectors are refused.
The primary and backup boot sectors may have different display labels after a
volume rename; all other bytes must match. Neither boot sector is edited.

The EverDrive can hand over a volume whose clean-shutdown bit is clear. Before
planning a write, the host walks every reachable directory and file chain,
checks ownership, truncation, loops and filenames, and compares the FAT copies
covering those chains. Allocation also compares both FAT copies before changing
an entry. The host leaves the clean-shutdown bit unchanged and never reclaims
orphan clusters. This is an audit for safe file creation, not a full filesystem
repair or a substitute for checking a damaged card with a card reader.

**This is not a power-loss-atomic FAT32 filesystem.** Removing power or USB during
a write can leave the volume inconsistent until recovery. A flash controller may
damage more than the one submitted sector; the journal cannot guarantee recovery
from unrelated card failures. Keep the SD card exclusive to this bridge and
retain the journal until independently checking the result.

An unknown write outcome stops further commands and does not restart the console.
After any SD write, a lost host connection also halts the cartridge program
instead of automatically booting the EverDrive OS. Normal verified completion
uses an explicit exit handshake.
After deliberately reconnecting to the same card, use:

```sh
.venv-everdrive/bin/python tools/chromatic-everdrive recover /path/to/interrupted-session --apply
```

Recovery verifies the card identity and journal hashes. Only sectors matching the
recorded before/after images, or persisted potentially torn indices, are eligible.
It removes published directory entries before restoring FAT and data sectors.
Recovery itself is journaled and can be resumed explicitly after interruption.
It rolls the transfer back; it does not replay an upload. Unrelated differences
are refused. Do not discard or edit the journal after an uncertain result.
Recovery needs a fresh bridge session; it cannot revive a cartridge program
that deliberately halted after losing its host. The tool does not reset that
session for you. Retain both save backups before deliberately restarting, and
do not launch another game. An EverDrive OS startup can flush its pending save;
if the card has unrelated changes, use a card reader for inspection rather than
forcing the recorded sector images onto it.

## Tests

```sh
.venv-everdrive/bin/pip install -r tools/requirements-everdrive-test.txt
.venv-everdrive/bin/python -m unittest discover -s tools -p test_everdrive.py -v
SAMEBOY_LIB=/path/to/libsameboy.so .venv-everdrive/bin/python \
  -m unittest discover -s tools -p test_everdrive_sm83.py -v
make -C mcu/components/nw/cartflash/host cf_everdrive_test cf_devday_test
mcu/components/nw/cartflash/host/cf_everdrive_test
mcu/components/nw/cartflash/host/cf_devday_test
```

The SM83 tests run the assembled read-only/write-capable programs in SameBoy,
with modeled EverDrive and network-window registers. They cover foreign headers,
undriven register reads, backup gating, SD reads, verified writes, duplicate
sequences and a card that remains busy after a write. The host tests cover
independent FAT32 parsing with PyFatFS, long filenames, directory growth, corrupt
metadata, card/journal mismatch, torn writes at every transaction step and an
interrupted rollback. These are emulator/simulation tests, not hardware evidence.

An opt-in physical check is available separately:

```sh
.venv-everdrive/bin/python tools/everdrive_hardware_check.py \
  --port /dev/cu.usbmodemEXAMPLE --output /path/to/new-private-session \
  --os-reference /path/to/independently-obtained/GBCOS.BIN --apply
```

This verifies the installed OS against the provided reference, backs up the
active SD save, creates one newly named text file, reads it back, and checks both
the original SD save and full SRAM afterward. It leaves the scratch file in place.
Omit `--apply` to plan only. It is not run by unittest discovery. Physical power
interruption tests are deliberately separate; the automated interruption tests
use simulation.

After preparing the dedicated fixture with a card reader, the optional
`--transport-fixture /path/to/transport-fixture-reference.bin` check first submits
three identical-data sector writes to `Games/Chromatic USB transport fixture.bin`.
It verifies the fixed marker, size, complete reference and sector readbacks, and
journals this diagnostic separately under `transport/`. No FAT, directory or
FSInfo sector is written by this preliminary check. The reference must match the
installed fixture exactly; the tool never creates or substitutes one over USB.

When a newer SRAM backup exists than the SD save, also pass
`--latest-save-reference /path/to/latest-32KiB-save.sav`. After capturing SRAM
twice, the check requires an exact match to this reference before any SD access.
The reference is only compared locally; it is never restored automatically.
Both SRAM captures are retained if it differs, so inspect them before proceeding.
