# EverDrive X7 destinations

This adds **EVERDRIVE X7 SD CARD** to the on-device AirDrop and wireless Download
flows. USB is no longer required to drive the transfer after this firmware is
installed. This remains experimental: the existing USB bridge passed physical
small-file creation/readback tests, while these new integrated flows have been
built and tested in simulation only. They are **not installed or physically
qualified yet** as of December 13, 2026.

## Use

- **SYSTEM > AIRDROP:** press B to select **EVERDRIVE X7 SD CARD**. Left/Right
  selects Finder AirDrop or Local Wi-Fi, as before. Press A to listen, then send
  a raw `.gb` or `.gbc` file through that flow.
- **SYSTEM > DOWNLOAD:** before requesting a code, press Left/Right to select
  **EVERDRIVE X7 SD CARD**, then A. Use the displayed code at shinyrelay.com.
  The destination selected on the device overrides the sender's ordinary
  ROM/play/save destination. The device requests raw objects, without SGZ1.
  The website itself has not been changed; an explicit X7 option in its UI
  would need a separate server/frontend change.
- A ROM becomes `Games/<name>.gbc` (or `.gb`). A paired raw save becomes
  `GBCSYS/SAVE/<name>.srm`. If either name exists, both receive a matching
  numbered name. Existing ROMs and saves are never replaced.
- A save-only wireless transfer creates a new `.srm` file in `GBCSYS/SAVE`,
  also versioning collisions. It is an archival file: it does not replace the
  currently selected game's save or live SRAM. AirDrop currently receives ROMs
  only, matching its existing input flow.
- Completion means the new file(s) passed byte-for-byte verification. Play from
  the EverDrive menu afterward; this destination does not automatically launch
  the new ROM. Keep the cartridge inserted and power connected until completion.

Supported: the Game Boy EverDrive **X7**, with an SDHC/SDXC card formatted as one
MBR FAT32 partition, 512-byte sectors and two matching FATs. `Games` and
`GBCSYS/SAVE` must already exist. Raw payloads, including an appended save, are
limited to 4 MiB total. Raw save files are limited to 128 KiB; RTC footer import
is not implemented. ExFAT, SD v1, other flash carts, path traversal and excessive
fragmentation/directory depth are refused before any payload write.

## Preservation and interruption

The receiver finishes staging in PSRAM. The MCU then starts the X7 bridge and
reads **all 128 KiB of SRAM twice**, storing the first capture in its own flash
and comparing the second against it. It hashes the staged payload again before
initializing the SD card. No game-save SRAM payload writes are performed.

The actual firmware FatFs runs against an in-memory sector overlay during
planning. A bounded audit checks reachable chains, FAT mirrors, cross-links and
volume geometry. Four cached original FAT sectors avoid reading the same FAT
sector separately for each cluster. No existing file is opened for writing.
New file data, FAT changes, directory entries and FSInfo are published in that
order. Every changed metadata sector's original bytes are stored and checked in
MCU flash before committing. NVS records the card identity and the LBA about to
be submitted before each CMD24. Writes are submitted once and read back; the
complete files and SRAM are verified again before normal bridge exit is accepted.

A failed/unknown write or verification stops without an automatic retry, exit,
reset or rollback. An unfinished journal prevents another integrated transfer,
console cartridge job or firmware update from overwriting that evidence. The
backup occupies 256 KiB of the inactive app's existing staging area, and is
replaced by the next successful preparation after a completed session.

This is **not an atomic FAT32 filesystem**. A power cut may leave new directory
or FAT sectors incomplete. The MCU journal supports deliberate recovery but
cannot protect against an SD controller corrupting unrelated blocks. Recovery
is manual; the device does not automatically undo metadata on reboot. If a
transfer stops, leave the cartridge stopped and export before restarting or
updating firmware:

```sh
.venv-everdrive/bin/python tools/chromatic-x7-backup \
  --output "$HOME/Downloads/cartridge-backups/x7-interrupted-transfer"
```

This read-only export uses the normal USB console without reader mode, cartridge
reset or SD writes. It validates the complete flash export, SRAM CRC and each
undo-sector CRC, and produces private `x7-store.bin`, `everdrive-sram-128k.bin`,
`manifest.json` and `console.log` files. Do not commit those files: they contain
the player's save and card identifier. A damaged export keeps the raw evidence.
The console commands are `cart x7 status` and `cart x7 export`.

Recovery must match the card identity and account for any subsequent changes
before restoring the original metadata. Do not clear the NVS lock or reinstall
firmware as a substitute for recovery. The USB installer's full MCU backup also
captures this region, but an update can overwrite the inactive app staging area;
export the journal first. The physical card reader remains the conservative
fallback for inspection/repair of an interrupted filesystem.

## Reproduce and test

Use ESP-IDF 5.3.4, its ESP32 toolchain, and RGBDS 1.0.4. From the repository root:

```sh
python3 mcu/components/nw/cartflash/sm83/make_everdrive.py
./tools/chromatic-airdrop build
```

FatFs needs at least two logical volumes. `sdkconfig.defaults` now selects two;
the build wrapper also migrates an existing AirDrop build cache from one to two.
Custom build configurations must set `CONFIG_FATFS_VOLUME_COUNT=2` or greater.
The existing internal SD slot stays on drive 0; the X7 overlay uses drive 1.

```sh
python3 -m venv .venv-everdrive
.venv-everdrive/bin/pip install -r tools/requirements-everdrive-test.txt
make -C mcu/components/nw/cartflash/host cf_x7_fs_test cf_x7_runtime_test cf_install_test
.venv-everdrive/bin/python -m unittest discover -s tools -p test_x7_destination.py -v
.venv-everdrive/bin/python -m unittest discover -s tools -p test_everdrive.py -v
SAMEBOY_LIB=/path/to/libsameboy.dylib .venv-everdrive/bin/python \
  -m unittest discover -s tools -p test_everdrive_sm83.py -v
mcu/components/nw/cartflash/host/cf_install_test
```

The controller test compiles the production controller, planner and firmware
FatFs, replacing the RTOS, PSRAM, MCU flash, NVS and bridge endpoint with host
models. It covers success, torn CMD24, changed SRAM between captures, bad source
hash, bad readback, lost exit confirmation, corrupt NVS and verified journal
export. It asserts backups/journaling before writes, no further writes or exit
after a fault, and refusal to begin another session with recovery pending.

The filesystem tests cover paired naming/collisions, save-only preservation,
directory expansion, partial final sectors, a ROM larger than 2 MiB, malformed
metadata and each torn-write cut point of a small transfer. The cut-point test
explicitly restores recorded metadata in the host model before checking the
original files; production firmware does **not** perform that rollback itself.
An independent PyFatFS reader checks the resulting files. The native SM83 bridge
has seven separate SameBoy tests. The wireless offer/state-machine C regression
has 333 passing assertions, including seven new X7 offer checks.

The firmware build checks flash boundaries and bounded stack paths for both
12 KiB X7/AirDrop workers. No physical power-cut test, full-size physical ROM
upload, native Finder AirDrop-to-X7 or website-to-X7 transfer has been run yet.
Firmware installation should be done with the EverDrive removed, after saving
in-game and backing up the newest SRAM. See the [USB build/install guide](everdrive-usb.md).
