# EverDrive USB validation — December 12, 2026

Implementation: `codex/everdrive-sd-bridge`, based on `8c6bfb7` of this fork.
Build: ESP-IDF 5.3.4, RGBDS 1.0.4; the generated cartridge programs are included
in the source. See [build and usage commands](everdrive-usb.md).

## Automated checks

- 19 Python host/filesystem tests passed. PyFatFS independently parsed the new
  files, long filenames and extended directories. Tests reject cross-links,
  truncated chains, inconsistent FAT copies, incorrect card identities and
  damaged journals. A mounted volume's dirty flag is retained after auditing.
  A backup boot sector with a stale volume label is preserved; differences in
  other boot-sector bytes stop creation before any writes.
  Long console commands now use paced chunks and require a complete literal echo
  before sending the line terminator. Tests inject dropped bytes and short sends;
  neither case submits the incomplete command or retries it.
- 7 SameBoy tests passed while executing the actual assembled SM83 programs.
  These cover cartridge identity, register readback, two-pass backup gating,
  SD initialization/reads, write/readback, duplicate sequence rejection and a
  card that stays busy after a write. Loss of the host after a confirmed write
  halts instead of booting the EverDrive OS automatically.
- The C image-selection/session test and existing DevDay regression test passed.
- The ESP32 release build passed its stack/flash checks.

Torn writes were simulated at every sector of a planned transaction. Explicit
rollback restored the original sectors, including after a second interruption
during rollback. **No physical power-loss test was performed.**

## Physical read checks

Hardware: USB-connected Chromatic, user-identified EverDrive GB X7, 31,914,983,424
byte SDHC card, one MBR FAT32 partition, 32 KiB clusters, stock GBCOS v1.06.
The console runs Shiny Relay MCU 1.1.15 with the pinned FPGA 18.36 image.

Both original console firmware chips were backed up and validated before
installation; the FPGA backup was read twice and compared. Firmware programming
and readback verification completed, followed by a successful firmware boot check.

The native bridge passed register readback and captured all 128 KiB of save RAM
twice, byte-for-byte equal. The first 32 KiB contains a valid Pokémon Yellow
adventure and matches the prior trusted save backup. After SD reads, a third
complete SRAM capture matched the first two.

SD initialization, CID/CSD reads and CRC16 verification passed. The FAT32 reader
found the existing 2 MiB Pokémon ROM. The installed `GBCSYS/GBCOS.BIN` matched
the independently obtained Mac copy exactly:
`c61824768584b01f7fabe290eccc5dd9e10d78c49cc948a9addba1fb86204635`.
The active SD save also matched the captured Pokémon save.

An initial command sent before the console was ready did not arm a cartridge job;
the host now waits for a version response before issuing its single probe command.
The first SPI test stopped on CMD0 response `3f`. Matching the stock OS startup
sequence resolved initialization; hardware returned `3f`, then `01` in the bounded
CMD0 loop. No data write was replayed. A subsequent file test stopped on the
mounted-volume flag before any SD writes; the host now audits reachable chains
and corresponding FAT mirrors before planning, and does not clear that flag.
Another pre-write check found that only the volume labels differed between the
primary and backup boot sectors (`EVERDRIVE` versus `NO NAME`). The host accepts
that informational difference only, requires all other bytes to agree, and leaves
both sectors untouched. These stopped sessions acknowledged normal bridge exit;
neither sent a data-write command.

## Physical write check — incomplete

The audited card contained 105 files, 22 directories and 187 reachable clusters.
The planned 104-byte scratch file required seven changed sectors: one previously
free data sector, both FAT copies, two directory sectors and both FSInfo sectors.

The first CMD24, to free data sector 28800, was acknowledged and its readback
matched. The next command, for FAT sector 9362, timed out. Its echoed console line
contained 585 bytes instead of the intended 714. The host recorded an unknown
write outcome and did **not** replay it, submit later sectors or issue an exit or
reset command. The journal's `inflight` index is 1. FAT entry 68 is the only
intended FAT change, from free to end-of-chain. No ROM or save-data sector was
targeted. A subsequent read-only console query returned power-on boot output,
not a usable status snapshot; the hardware state remains unconfirmed.

The host transport fix described above passes simulation but has **not** passed
a repeat physical file transfer. Independent card-reader inspection and any
necessary journal rollback must come first. Do not treat the write backend as
qualified, or use this unresolved card for gameplay, until that inspection.
The scratch file was not confirmed published, and final post-write SRAM/save
comparisons were not reached. Both pre-write SRAM captures and the active SD save
are preserved privately, along with every affected sector's original bytes.

## Scope

This is a CLI backend, not a Finder-mounted disk. Tests establish this X7/card
combination; other flash carts and card formats remain unsupported. No battery
retention test, physical interrupted write, card-reader filesystem check after
the transfer, or observed launch of a newly uploaded game was performed. Personal
saves, raw serial logs, card identifiers and console backups are kept outside Git.
