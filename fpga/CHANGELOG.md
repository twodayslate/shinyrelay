## v18.36 (18.34's design, achievements memory watch removed)

The FPGA for Shiny Relay 1.1.13. The RTL is 18.34's (0c25706) exactly, with only the version stamp changed to minor 36:
the RetroAchievements work of 18.35 (ra_watch, WRAM on dpramV_dp, the overlay chip bit cmd 0x14, status flag bit 1) is
reverted, because 1.1.13 ships without achievements (owner 2026-11-15). The 18.35 tree is kept on branch ra-archive
(97f7854). `git diff 0c25706 -- esp32t/src` shows only the version line in system_monitor.sv.

Built with place option 3, route option 2 and Replicate_Resources on (build r1836_p3r2_rep, from 45ffc55 with the
Gameboy_MiSTer submodule at 44f43d5: 0 setup / 0 hold violations; logic 21,971 of 23,040 = 96% (19,585 LUT, 2,277 ALU,
109 ROM16; 18.34: 21,948), CLS 11,383 of 11,520, registers 12,030 (11,989 FF), BSRAM 55 of 56; .bin 776,998 bytes, .fs
sha256 248c3cc3d58ce02091968743d5ea712be6f97816e897a2660a6bcfd7029e5fd5).

USB bridge gate (esp32t/tools/bridge_gate.sh, image in SRAM, each read against the unit's own bytes): Unit 1 two runs,
each 32/32 at 921600 + 8/8 at 2000000; Unit 2 two runs, each 32/32 + 8/8. The same RTL without Replicate_Resources
(place 3 route 2, r1836_p3r2_norep, .fs 4cddcf22, .bin 773,112) closed timing but lost one read on Unit 1 ("expected
0x1000 bytes but received 0xfa4", 31/32, then 32/32 on a second run; Unit 2 32/32 + 8/8 twice); in the same session Unit 1
running its own 18.33 from flash read 32/32 + 8/8. Place 2 route 2 left setup violations (1 without, 2 with Replicate).

The design is 1 sector bigger in the boot flash than 18.33's (776,998 rounded to 4 KiB = 778,240 against 774,144), so a
Wi-Fi update to it moves the design's base down one sector into the game area (18.35: three); that is refused (nothing
written, a USB update instead) only when that sector holds library bytes. Version 18.36.

### Removed
- ra_watch.v, dpramV_dp.v, the overlay chip bit and the status flag bit 1 (all of 18.35's additions); the RA-only test
  benches tb_ra_watch and tb_ra_watch_loss. Kept: tb_uart_packet_rx (uartfix1, no RTL), esp32t/tools/bridge_gate.sh,
  the Replicate_Resources build setting.

## v18.35 (RetroAchievements memory watch and overlay chip, lanes ra1 / ra2 / uartfix1)

18.34 plus what SYSTEM > ACHIEVEMENTS (firmware 1.1.13) needs: the FPGA watches the game's memory for the ESP32 and lets
the ESP32 draw a small overlay over the running game. Built with place option 3, route option 2 and Replicate_Resources on
(build r1835e_p3r2, from 4677bfa with the Gameboy_MiSTer submodule at 44f43d5: 0 setup / 0 hold violations; logic 22,762
of 23,040 = 99% (18.34: 21,948), CLS 11,507 of 11,520, registers 12,574 FF (18.34: 11,690), BSRAM 56 of 56 (18.34: 55);
.bin 783,656 bytes, .fs sha256 9b9566c8a79cc30731d1f511962abbc0b6d023c49516b401ccef8bc1b5d04284).

USB bridge gate (esp32t/tools/bridge_gate.sh; 256 KiB of the ESP32 flash read back through the bridge, each read against
the unit's own bytes): Unit 1 32/32 at 921600 + 8/8 at 2000000; Unit 2 two runs, each 32/32 + 8/8. The same RTL without
Replicate_Resources (place 3 route 2, .fs 16b01bcd) closed timing but lost bytes on Unit 2 (4 of 96 reads at 921600 over
three runs: "expected 0x1000 bytes but received 0xf9a", "invalid head of packet"), and place 3 route 0 lost 1 of 64; on the
same unit and method 18.33 and 18.34 lost 0 of 96 (Unit 1: 32/32 with every image). Route_Maxfan, Max_Fanout,
Clock_Route_Order and Optimization_Goal changed nothing in the place 3 bitstream (identical .bin); place 0/1/2 and route 1
left setup violations or did not route.

The design is 12 KiB bigger in the boot flash than 18.33's (rounded to 4 KiB: 786,432 against 774,144), so a Wi-Fi
update to it moves the design's base down three sectors into the game area; that is refused (nothing written, a USB
update instead) only when those sectors hold library bytes (the library fills from the bottom). No locked file is touched
(no constraint files, src/rec, board, cart_xs / cart_engine / qspi_slave, the ports of top keep their pins).

### Added
- ra_watch.v (rtl/BSP): a list of up to 256 Game Boy addresses the ESP32 sets (the rcheevos memory map: 0x0000-0xFFFF as
  on the bus, 0x10000-0x15FFF = GBC WRAM banks 2-7), read continuously from the running core's WRAM / HRAM through the
  second port of those block RAMs (no CPU bus access, the game sees nothing). Only the CHANGES go to the ESP32, as
  packets on system monitor channel 13 (ESP address 0x0D), with a heartbeat about once a second; every entry is
  reported once after a SET or RESYNC. ESP32 -> FPGA on UART packet address 0x13: SET, RUN (count, 0 = stop), PING
  (status: running, capacity), RESYNC. The entry list lives in the HRAM block RAM (widened from 128 to 2048 bytes; the
  CPU only addresses the first 128). WRAM moved to dpramV_dp (true dual port, normal write mode; dpramV's
  read-before-write was refused by the DPB primitive in place and route).
- The overlay chip bit (system monitor command 0x14): the ESP32's overlay shows with the menu closed (hDrawOSD = menu OR
  chip), and the colour key shows the game undimmed in chip mode (the in-game unlock chip). Status packet flag bit 1 says
  the chip bit exists.

### Fixed (found on Unit 1)
- ra_watch no longer overwrites a packet the gclk side is still sending (a 16-entry list lost entries).

### Tests
- Sim (iverilog): tb_ra_watch (every burst value checked), tb_ra_watch_loss (the watch list upload at the real UART pace:
  SETs sent while ra_watch drains forced reports overwrote each other in its one command slot, 4 of 48 lost; with
  STOP, the reports waited out, SET, RUN: none lost, and the ESP32's upload now does that), tb_uart_packet_rx (the system
  monitor's receiver under the ESP32's real traffic: 1089 of 1089 good packets once and correct, 111 corrupt ones
  dropped; no RTL change). Version 18.35.

## v18.34 (Game Boy / Game Boy Color mode and boot logo, lane gbmode1)

Two player options for the ESP32 menu (SYSTEM > GAME MODE, firmware 1.1.14): play a game in Game Boy or in Game Boy Color
mode, and show the Game Boy boot logo when a game starts. Built with place option 2, route option 2 (build g1834f: 0 setup /
0 hold violations; logic 21,948 of 23,040 = 96% (18.33: 21,963), CLS 99%, registers 11,690 FF, BSRAM 55 of 56 = unchanged;
.bin 772,497 bytes, .fs sha256 6b66f75e6c4bb45d46371fc8be05795a9e4a47f3cf85f560f7a3d15edb681e88). place 1 route 2 (the 18.33
setting) left 1 setup violation on a cart output path (g1834a), 2/2, 0/2 and 3/2 close; 1/1 was not built. No locked file
is touched (no constraint files, src/rec, board, cart_xs / cart_engine / qspi_slave, the ports of top).

### Boot ROM: what runs today and what changed
- The core always runs the CGB boot ROM image (BootROMs/cgb_boot.mif.vmem, 2 KiB = the one BRAM block it already used; no
  new BRAM). It is the SameBoy open source CGB boot ROM as the MiSTer Gameboy core adapted it, MIT license (Copyright (c)
  2015-2023 Lior Halphon; the license text is at the top of BootROMs/cgb_boot.asm and in Gameboy_MiSTer/BootROMs), then
  ModRetro's edits (no frame waits, the CGB logo data removed, the boot animation skipped because CheckFastBoot is a
  constant). No Nintendo boot ROM is used or embedded. The boot ROM decides the mode like a real Game Boy Color: it reads
  the cart's $143; no bit 7 = Game Boy mode (KEY0 = 4, the colorization palette is loaded), else Game Boy Color mode.
- The backlight is held off while the boot ROM is mapped (top.v: LCD_INIT_DONE & ~boot_rom_enabled), so the boot screens
  were never seen.
- Changed (license: the same MIT; our additions are original code):
  - FF50 read (the MiSTer register the boot ROM reads): bit 2 = show the boot logo, bit 3 = play a GBC-compatible game in
    Game Boy mode. Both come from the ESP32 (command 0xF), are sampled while the core is in reset and are read back in
    status channel 8 byte 3 as "applied".
  - Boot ROM: with bit 3 set and a cart that can run in both modes ($143 bit 7 set, bit 6 clear) the boot ROM treats the
    cart as a Game Boy cart (EmulateDMG, KEY0 = 4). A cart that needs colour (bit 6) ignores it.
  - Boot ROM, new BootLogo (bit 2): the cart's own logo, read from the cart header at boot as on real hardware (the 48
    header bytes the boot ROM already copies to VRAM; no logo bitmap is in our code), laid out by LoadDMGTilemap, scrolls down
    from above the screen, a short pause, the chime (NR13/NR14), a short pause, then the game. The backlight is on during it
    (top.v: ~boot_rom_enabled | applied bit 1). Off: byte for byte the old behaviour.
  - Boot ROM, new ReportGame: before the game starts the boot ROM writes $14D, $14E, $14F and $143 to FF57 (only while the
    boot ROM is mapped; four writes shift into game_key). gb.v toggles game_evt when the boot ROM is unmapped.
  - Dead code out of the boot ROM to make room: the CGB logo tile loader and the intro animation (CheckFastBoot is a
    constant, they never ran). The image ends at $77D of $800.
- system_monitor.sv: command 0xF (boot options, 2 bits, same 16-bit alignment rule as 0xE); status channel 8 grows from 4 to
  8 bytes: byte 3 = applied options, bytes 4..7 = $14D, $14E, $14F, $143 (a firmware before 1.1.14 ignores the extra
  bytes; kSysMgmtConsts_MsgProtoV2Len is 10). A game start (game_evt, synchronised) requests that status message once (the
  arbiter may send it twice, as for the palette hotkey).
- Sim: esp32t/sim_cwl/tb_gbmode.sv (iverilog -g2012, with system_monitor, arbiter and the UART wrappers): command 0xF in
  both alignments, the status packet bytes, one report per game start, none without. ALL PASSED. The boot ROM and the
  FF50/FF57 side were proved on Unit 1 (esp32t/sim_cwl/modetest.asm: bench ROMs that show the mode they found themselves
  in). Version 18.34.

## v18.33 (warm whites, lane warm1)

The color temperature setting (NEUTRAL, WARM 1..5) now also warms Game Boy (DMG) games. Built with place option 1,
route option 2 (build w1833b: 0 setup / 0 hold violations; logic 96%, CLS 99%, BSRAM 55 of 56; .bin 774,116 bytes,
.fs sha256 4600ac260694724034146dcdc395bc391e22fc5b0a3b1a2bff712b7a95a4f0ba). place 2 route 2 (w1833a) left 19 setup
violations on this tree, so 18.32's own settings do not close it. Like every Shiny Relay image it is a custom build
(the version's debug bit is set).

### Changed
- video.v: the warm shift (bright pixels only: red up, green half, blue down, the same levels) was applied only when the
  core ran in Game Boy Color mode (apply_color_temp = isGBC_mode). It now applies to every pixel. A Game Boy game's
  colors (the built-in palettes, custom palettes from the ESP32, the boot ROM's colorization) all end in lcd_rgb_raw, so
  one stage covers every palette. The rule "only bright colors move, dark ones are unchanged" is the old one: a pixel with
  fewer than two bright channels (bit 4 clear in two or more) is never moved, level 0 (NEUTRAL) adds and subtracts 0.
  Removing the enable mux costs no logic; the build costs +143 LUT/ALU and no registers (placement noise).
- system_monitor.sv: unchanged except the version. The level command (0xE) was already taken in every mode; the
  hardware hotkey keeps its meaning (GB mode: palette, GBC mode: color temperature), the level is set from the menu.
- Sim: esp32t/sim_cwl/tb_warm.v + run_tb_warm.sh run the stage of this video.v against the 18.32 video.v over all
  32,768 pixels x levels 0..7 x both modes: a GBC game identical to 18.32, NEUTRAL identical to the raw pixel, darks
  unmoved, red never falls and blue never rises, monotonic in the level (524,288 cases, PASS).

## v18.31 (Shiny Relay 1.1.0, lane fpgacomp1)

The FPGA image of Shiny Relay 1.1.0 in the boot flash layout "rf" (headers, a recovery design, one full design, the
game area). Built compressed (bit_compress), place 2 route 2 (build r1831a: 0 setup / 0 hold violations; logic 93%,
CLS 97%, BSRAM 55 of 56; 768,397 bytes). The recovery design (rec2.gprj, top_rec2.v) is built beside it (r1831rec:
0 / 0, 370,327 bytes). Like every Shiny Relay image it is a custom build (the version's debug bit is set).

### The boot flash layout rf (mcu cartflash/cf_fota.h; measured on both units)
- 0x000-0x7FF: 32 MSPI jump headers (the chip's sync scan reaches 0x7C0, not 0x800). 0x7C0: the recovery header ->
  0x000800. 0x780 down: full design headers, the lowest complete one is live; an update invalidates it (its sync
  programmed to 00 00: the chip skips it) before the full design is touched and writes the next one after.
- 0x000800-0x05BFFF: the recovery design. 0x05C000 up to the full design: the game area (3,047,424 bytes with this
  image). The full design at the top of the flash, its size rounded up to 4 KiB.
- With no full header live the recovery design boots: the ESP32 finishes an FPGA update from its staged copy by itself.

### Changed
- Compressed bitstream (17% smaller than 18.30's).
- cart_xs: the write guards are parameters (FLASH_W_BASE 0x05C000, FLASH_H_TOP 0x7C0, HDRERASE_OK 0): the recovery
  design and its header can be changed only over USB (JTAG); an erase is checked by the start of the sector / block it
  erases; FHDRERASE (sector 0) is refused. The guards are worked out as each op is queued (the same tests made at
  dispatch refused good ops now and then on unit 1 with no timing violation reported).
- cart_xs op 22 FREAD: boot flash bytes (up to 1 KiB) into a read window (one BSRAM), read over QSPI like the RAM cart's
  window, with their crc32 in the status. The QSPI read window is FREAD's or the RAM cart's, whichever op ran last.
- Timing: the cartridge read contract's multicycle now covers CART_WR / CART_RD / CART_DATA_DIR and the RAM cart's
  wr_q too (evt1_x2.sdc); their ends sit in a box beside the data capture flops (evt1_x2.cst).

### The recovery design (src/rec/top_rec2.v)
The ESP32 UART link (system_monitor_rec: version 18.31 with bit 13 set = recovery), the QSPI ring + window, the boot
flash ops (cart_xs with the same guards), a blue LED blinking once a second (four times while a flash op runs). No USB
(a unit stuck in it is rescued over the GWU2X JTAG), no screen, no PSRAM, no codec / charger I2C, no Game Boy core;
the cartridge slot stays off. (A bigger recovery with USB serial + UVC + the OSD screen exists, src/rec/top_rec.v,
544 KB: it does not fit the 3,040,000-byte game area.)

## v18.30 (Shiny Relay 1.1.0)

The FPGA image of Shiny Relay 1.1.0. Built with place option 2, route option 2 (build t1830k: 0 setup /
0 hold violations; logic 93%, CLS 97-98%, BSRAM 54 of 56). Like every Shiny Relay image it is a custom
build (the version's debug bit is set).

### Added
- The RAM cart (rtl/EMU/ramcart.v): a game in PSRAM (ROM at 0x100000 up to 4 MiB, save RAM at 0x040000
  up to 128 KiB) plays as the cartridge, MBC1 / MBC2 / MBC3 (+ clock) / MBC5, through a 4 KiB cache; the
  slot is powered off and isolated meanwhile (cartridge_interface disabled).
- The FPGA's own boot flash from the ESP32 (cart_xs ops 16-21): JEDEC id, 64 KiB erase / program at
  0x100000 and up, crc32, the jump header area (0x000-0x3FF, FF bytes left alone), its erase. With
  them the firmware updates this image over Wi-Fi (mcu cartflash/cf_fota.h: up to 16 jump headers,
  image slots A 0x100000 / B 0x200000; the USB installer lays the area down).
- QSPI reads from a PSRAM window (the RAM cart's checks), ops 32-34 (RCFG, RREAD, RRTC).

### Known: the USB serial bridge depends on placement
The Gowin USB 2.0 soft PHY (encrypted; its 960 MHz sampling clock is not timed) loses single bytes in the
ESP32 -> USB direction on some placements of the same RTL (t1830h, t1830j: 0 of 8 reads of 256 KiB exact
at 115200), while others are exact (t1830f / g / k / i_p2r2). Every image is gated on the units before it
ships (fpgaota1/bridge_gate.sh / bridge_soak.sh: 256 KiB read back 32 times at 921600 and 8 at 2000000 on
both units, each exact; 18.28 the same). t1830k passed (32 of 32 on both units).

## v18.28 (Shiny Relay 1.0.3)

The FPGA image of Shiny Relay 1.0.3: stock 18.21's network window (Wi-Fi link) plus the cart bus
engine (18.25), the express cart stream (18.26) and the USB bridge change below. Like every
Shiny Relay image it is a custom build: the version's debug bit is set (shown as a custom build;
the installer requires it).

### Added
- The express cart stream: the FPGA writes the cartridge flash from a 4 KiB ring the ESP32 fills
  over the QSPI bus (firmware 1.0.3). Ops and posts on UART address 0x12, status on system monitor
  channel 12 (address 0x0C).
- The cart bus engine (link cmd 9 ENGINE_ALLOW) and the boot image select for cart jobs (link
  cmd 10 BOOT_SELECT), as in 18.25: the stock CGB boot ROM on every normal boot.
- The USB serial bridge takes 1500000 and 2000000 from the host's line coding.

### Changed
- Opening the USB serial port no longer resets the ESP32: EN is held low only for RTS on with DTR
  off (the classic auto-reset circuit), not for DTR + RTS both on, which is how a browser opens a
  port. esptool's reset sequence is unchanged.

## v18.27 (cartspeed1, test; never released)

### Added
- The USB serial bridge follows esptool's CHANGE_BAUDRATE on its ESP32 side: after a CHANGE_BAUDRATE command (SLIP, op 0x0F, 8 bytes of data) and the ESP32's successful response, the bridge UART to the ESP32 runs at the new rate (115200, 460800, 921600, 1500000 or 2000000) while the host's port stays open. A browser (Web Serial) can then copy at 921600 or more without reopening the port, which on the Chromatic resets the ESP32. Any DTR/RTS change, RTS on, a USB reset or a CHANGE_BAUDRATE to 115200 returns to the host's line coding.
- The bridge UART takes 1500000 and 2000000 from the host's line coding too.

### Changed
- Reverted the cart ring's read-port fairness (it did not close timing and the firmware no longer sends long FF runs through the ring).

## v18.26 (cartspeed1, test; never released)

### Added
- The express cart stream: the FPGA writes the cartridge flash from a QSPI-fed ring (firmware 1.0.4-cs1 and later).

## v18.14

### Fixed

- Restore low-battery LED and icon behavior and align power-save thresholds across hardware versions.
- Correct the white charging indicator near full charge.

## v18.13

### Fixed
- Fixed a source of corrupted frames in OBS on macOS.

## v18.12

### Fixed
- Disable the charger watchdog so configured charging settings are not periodically reset.
- Correct temperature-based charge-current selection on hardware with a temperature sensor.
- Synchronize and latch hardware-revision detection before selecting the charging policy.
- Handle I2C NACKs and transaction timeouts, and retry failed charger writes.

## v18.11

### Added
- USB video streaming at 320x288 with 2x integer scaling, now the default. Native 160x144 streaming remains selectable in the capture application.

### Changed
- Reworked USB video capture, color conversion, and packetization to support both resolutions and recover from interrupted transfers.
- Identify USB game audio as a line input instead of a microphone.
- Reduced FPGA resource usage in the audio filters, USB serial FIFOs, and UART baud-rate calculation.
- Removed unused legacy modules, obsolete signal connections, and a stale clock constraint; cleaned up associated synthesis warnings and build references.

### Fixed
- Added hardware-revision-aware cartridge power and level-shifter sequencing to prevent leakage-driven cartridge signals while the updated hardware is switched off, including with USB connected.
- Hold the emulator in reset until cartridge startup sequencing completes.
- Corrected audio filter behavior when building with the updated Gowin tools.
- Improved menu-button synchronization and replaced a divided audio-system clock with a clock enable.

## v18.10

### Changed 
 - logic to support modified power switch network
 - modified USB charge functionality including temperature controlled charge current
 - add second version detect pin
 - add display id pin 
 - eliminate LCD ghosting
 - partial ESD mitigation
 - support for alternative PSRAM chip

## v18.9

### Changed 
 - added link-cable support for revised PCB
 - used `VERSION_DET` pin state for PCB-aware battery voltage thresholds
 - added bit to message payload sent to firmware for PCB-aware battery voltage estimate 
 - removed HDMI signals 
 - Additional `CART_RST` functionality.

### Fixed 
 - existing 3-wire interface for ST7785 LCD controller 

## v18.8

### Changed
- Enable audio until ESP32 can configure the FPGA

### Fixed
- IO0/En control sometimes fails to boot the ESP32
- The FPGA sometimes resets during play

## v18.7

### Fixed
- Custom sprite palettes distinguish betwen obj0 and obj1

## v18.6

### Added
- Support for streaming audio over USB.
- Support for custom palettes to override existing palette after boot.

### Changed
- Inverted audio polarity

## Fixed
- Reworked the design of frame blending

## v18.5

### Added
- Support for streaming on macOS and Discord.

### Changed
- The default palettes changed for `A + B + Right` and `A + B + Left`. All credit to **rayjt9**.
- Tuned settings for the Chromatic Power Core.

### Fixed
- LED indicator light now correct for AA, USB, and Chromatic Power Core use cases.
- Fixed an issue where the clock would skip in titles with an RTC (e.g. Pokemon Crystal).
- Fixed an issue where save data could be lost in some titles (e.g. Pokemon Crystal).
- Streaming no longer requires flipping the video in OBS.
- Miscellaneous compatibility fixes.

## v18.4

### Added
- Option to ignore diagonal inputs from the D-Pad
- Option to use the background palette 0 color (prevents screen transition flash)
- Option to set low battery icon display behavior

### Changed
- Tuned battery thresholds for 1.2V NiMH AA's

### Fixed
- Reduce backlight flashing when power source is nearly depleted
- Support for Kirby Tilt-n-Tumble
- Improved Chromatic firmware version detection
- Support streaming to Linux platforms

## v18.0

### Changed
- Improved button debouncing.

### Fixed
- Fully mute game audio when speaker wheel is turned to minimum.
- Silent mode mutes all device audio output.
- Suppress invalid DPAD inputs to correct character sprite glitch.
- Color decoding bug corrected (greyscale check).

## v17.0

### Note
The MCU must be updated to v0.12.X or newer as the underlying communication protocol changed.

### Changed
- Enable backlight switch on independent from MCU communication.
- Supports updated UART protocol.

## v16.0

### Note
The version of the IDE was switched to Gowin IDE v1.9.9.03. This resolves a synthensis bug which resulted in a palette flickering issue. Do not build with Gowin IDE v1.9.9.02 or older going forward.

### Added
- Reset the FPGA core when a cartridge is removed.
- Add hotkey for reset (Menu+A+B+Start+Select).
- Add hotkeys for brightness (Menu+Left/Right).

### Changed
- Only show icon overlays when the OSD is off.
- USB CDC descriptors for Linux & macOS.

### Fixed
- Improved AA/LiPo detection logic to resolve critical battery false positives.
- Fixes palette flickering issue seen on some games like Tetris.

## v13.1
This is the first production release.

## v13.0 and older
A preliminary engineering release.
