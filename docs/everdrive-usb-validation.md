# EverDrive USB validation — December 12–13, 2026

Implementation: `codex/everdrive-sd-bridge`, based on `8c6bfb7` of this fork.
Build: ESP-IDF 5.3.4, RGBDS 1.0.4; the generated cartridge programs are included
in the source. See [build and usage commands](everdrive-usb.md).

## Automated checks

- 21 Python host/filesystem tests passed. PyFatFS independently parsed the new
  files, long filenames and extended directories. Tests reject cross-links,
  truncated chains, inconsistent FAT copies, incorrect card identities and
  damaged journals. A mounted volume's dirty flag is retained after auditing.
  A backup boot sector with a stale volume label is preserved; differences in
  other boot-sector bytes stop creation before any writes.
  Long console commands now use paced chunks and require a complete literal echo
  before sending the line terminator. Tests inject dropped bytes and short sends;
  neither case submits the incomplete command or retries it.
  The dedicated transport diagnostic only rewrites identical data in its
  independently prepared fixture; tests confirm it changes no metadata or files.
  A latest-save reference guard rejects changed SRAM before SD access and never
  sends that reference to the cartridge as a write payload.
- 7 SameBoy tests passed while executing the actual assembled SM83 programs.
  These cover cartridge identity, register readback, two-pass backup gating,
  SD initialization/reads, write/readback, duplicate sequence rejection and a
  card that stays busy after a write. Loss of the host after a confirmed write
  halts instead of booting the EverDrive OS automatically.
- The C image-selection/session test and existing DevDay regression test passed.
  The proxy test also checks complete 525-byte responses across packet boundaries
  for zero-heavy, all-ones and varied payloads, and rejects late console replies.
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

## First physical write attempt — incomplete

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

At that stage, console pacing passed simulation but had **not** passed
a repeat physical file transfer. The backend was not considered qualified.
The scratch file was not confirmed published, and final post-write SRAM/save
comparisons were not reached. Both pre-write SRAM captures and the active SD save
are preserved privately, along with every affected sector's original bytes.

## Independent card-reader inspection

The card was moved to the Mac's SD reader. The complete 2 MiB game, 32 KiB save
and 80 KiB OS were read again; all three SHA-256 values match the trusted values
from before the USB test. They were backed up again. Additional accessible files
were copied; macOS denied access to its protected `.Spotlight-V100` directory.

The first filesystem-check attempt could not unmount because CoreDeviceService
held the volume open. Only the identified SD card was then unmounted; no process
was killed. `diskutil verifyVolume` ran `fsck_msdos -n` on the unmounted partition
and returned **0**, with no errors or orphaned clusters. Its free count, 973397
clusters, agrees with the earlier 187 reachable allocations. No repair or journal
rollback was performed. Raw-device sector reads require permissions unavailable
to this session, so this was an independent filesystem check, not a byte-for-byte
comparison of the unconfirmed FAT sector.

A dedicated 1536-byte transport fixture was then created through the Mac's normal
filesystem interface. It contains zero-heavy, FAT-like and pseudorandom sectors.
The fixture reference is stored privately. A second unmounted `fsck_msdos -n`
check also returned **0**, and the card was safely ejected.

The subsequent diagnostics checked the fixture before attempting identical-data
writes to its three sectors, with a readback after each. This stage must pass
before the test creates a new file and submits any FAT/directory metadata. The
original failed transaction is retained; these are separate bounded diagnostics,
not replays of its write.

## December 13: updated save and transport investigation

After the user played further, two new complete 128 KiB SRAM captures matched.
The 32 KiB adventure passed validation and differs from December 12. The active
SD save was backed up separately; its main checksum also passes, but it differs
from SRAM. Neither version was replaced with an older backup.

The updated SRAM adventure records 8:42:18 playtime; the SD copy records 8:00:01.
These were checked against the game's playtime symbols, rather than inferred
from file timestamps. The newer 32 KiB SRAM backup is the required reference for
the next diagnostic; a mismatch stops before any SD access.

The installed OS again matched the independent reference. Filesystem auditing
and fixture identity checks passed. The first identical-data write to fixture
sector 26816 timed out, despite its entire console command being echoed intact.
The program stopped without replay or normal exit. **No FAT, directory or FSInfo
write was attempted in this run.** Final SRAM/save comparisons were not reached.

This shows console pacing alone did not resolve the transport failure. Inspection
found that the console task called `cf_esp_host_answer` directly, modifying the
network response state and shared FPGA transmit buffer concurrently with the
network task. Replies are now queued to the network task, which owns both. Late
replies are rejected if the network call has already ended. The host tests, C
regressions and ESP32 release build passed before the retest below.

The user powered off and removed the EverDrive before the console firmware
update, so that update cannot reset or write the cartridge. The updated save
captures and both interrupted journals remain available privately.

With the EverDrive removed, the queued-reply MCU image was installed on December
13. A fresh full ESP backup was verified first. Both programmed flash regions
passed hash verification, and the console boot check reported MCU 1.1.15 and
FPGA 18.36. The installed MCU image is 1,673,136 bytes, SHA-256
`07132919b50bc0e869608a00207964761c06f8665b916f6abe1c7697dd563004`.

## December 13: queued-reply physical retest — passed

The user reinserted the EverDrive after the firmware update. Two fresh complete
128 KiB SRAM captures matched each other and the earlier captures. The 32 KiB
adventure still exactly matched the required 8:42:18 reference before SD access.
The installed OS again matched the independent Mac copy.

The independently prepared 1536-byte fixture matched exactly, resolving the
earlier identical-data write's contents. All three new identical-data writes
were acknowledged and read back correctly. The filesystem audit checked 107
files, 22 directories, 189 reachable clusters and the relevant FAT mirrors.

A new 104-byte text file, `Games/Chromatic USB bridge check 20261213-135905.txt`,
was then created using six changed sectors: one data sector, two FAT sectors,
one directory sector and two FSInfo sectors. All six writes were acknowledged
and read back, and reading the completed file returned the exact intended bytes.
Both journals ended `committed`, with no in-flight sector.

The active SD save was read again and remained byte-for-byte equal to its
pre-write copy. A final complete 128 KiB SRAM capture matched both initial
captures. The bridge acknowledged normal exit; the host process exited 0.
The active SD file still records 8:00:01, while the preserved current SRAM and
private save backup record 8:42:18. The tool did not replace either version or
force the EverDrive OS to flush a pending save.

Offline analysis of the physical USB trace and durable sector journals found
exactly nine CMD24 commands in planned order, with no duplicates. No data sector
belonging to the existing game, OS or active save was targeted. Their directory
entries and FAT chains remained unchanged, as did both boot sectors. The complete
2 MiB game was not reread over USB in this retest; its last independent full-file
hash check was the card-reader inspection above.

## Scope

This is a CLI backend, not a Finder-mounted disk. The physical write result is
limited to this X7/card and the test files above; other flash carts and card
formats remain unsupported. No large ROM upload, battery retention test, physical
interrupted write, card-reader filesystem check after the successful transfer,
or observed launch of a newly uploaded game was performed. Personal saves, raw
serial logs, card identifiers and console backups are kept outside Git.
