# Building Shiny Relay

Two parts, built separately. The installer ships one image of each, listed with their
sha256 in its `images/manifest.json`; the commit each was built from is in the manifest too.

## FPGA (Gowin GW5A-25)

Shipping image: FPGA version 18.21 (`system_monitor.sv`, the `version` register; the debug
bit is set, which marks a build that is not an official ModRetro release).

You need:

* Gowin EDA V1.9.12.04 Standard edition, with a Gowin license (free for individuals on
  request from Gowin, node-locked). The Education edition does not include the
  GW5A-EV25UG256CC1/I0 part.
* The tree in `fpga/`. It contains Gowin IP that ships encrypted (see `NOTICE.md`); the
  Gowin tools decrypt it during synthesis. `fpga/esp32t/src/Gameboy_MiSTer` is the MiSTer
  Gameboy core at the commit named in `fpga/SUBMODULES.txt` (a git submodule upstream; this
  release includes its files, without its prebuilt `releases/` binaries).

Build:

```sh
cd fpga/esp32t
GOWIN_PLACE_OPTION=2 GOWIN_SH=/path/to/gw_sh sh build_evt1_x2.sh
```

* Output: `impl/pnr/evt1_x2.fs`, copied to `build/evt1_x2.fs`. Flash the copy in `build/`.
* `GOWIN_PLACE_OPTION=2`: with the IDE's default placement (0) one PSRAM reset-recovery
  path misses timing by 0.047 ns. Check the timing report (`impl/pnr/evt1_x2.tr`): 0 setup
  and 0 hold violations, no negative recovery or removal slack.
* macOS: Gowin's `gw_sh` needs `DYLD_LIBRARY_PATH` and `DYLD_FRAMEWORK_PATH` set to the
  app bundle's `Contents/Resources/Gowin_EDA/IDE/lib`.
* Windows: `build_evt1_x2.bat`. Linux: the same shell script.

Simulations (Icarus Verilog 12+): `fpga/esp32t/sim_cwl/` has the testbenches for the link
port (`tb_link_net`), the system monitor UART (`tb_sysmon_link`), the network window
(`tb_net_window`, `tb_nw_sysmon`). Build each with `iverilog -g2012` and run it with `vvp`;
the network window testbenches give the exact command line in their header comment.
`PROTOCOL.md` in that folder describes the link protocol the testbenches check.

### Open-source flow (secondary, not the shipping image)

`fpga/esp32t/open_build/build_open.sh` builds with Yosys, GHDL, nextpnr-himbaechel and
Apicula (no Gowin tools). It replaces the encrypted parts: an open FIFO for `fifo1k`, and a
stub for the USB block, so a bitstream from this flow has **no USB device** (no serial
port, no video capture). It needs the two patches in `open_build/patches/` (nextpnr pad to
PLL map, Apicula PLL input select). Set `THIRD_PARTY` to the folder holding
`oss-cad-suite/`, `nextpnr_src/` and `apicula_patched/`. Load its output to SRAM only
(`openFPGALoader --cable gwu2x -m out/top.fs`); never write it to flash.

## ESP32 firmware

Shipping image: MCU 0.17.10 (`CONFIG_APP_PROJECT_VER` in `mcu/sdkconfig.defaults`; mcu commit 78a4d11). Release build: the `CWS?` status probe is off (`CONFIG_SHINY_RELAY_DEBUG_STATUS_PROBE`, on only with `sdkconfig.debug`).

You need ESP-IDF v5.3 (https://idf.espressif.com, `git clone -b v5.3 --recursive`).

```sh
cd mcu
. $IDF_PATH/export.sh
idf.py set-target esp32
idf.py build
```

* The LVGL 8.4.0 component is fetched by the component manager; `dependencies.lock` pins
  its hash.
* Outputs and offsets (from `build/flasher_args.json`): `0x1000 bootloader/bootloader.bin`,
  `0x8000 partition_table/partition-table.bin`, `0x10000 mcu_fw.bin`. Flash mode DIO,
  40 MHz, 4MB.
* The partition table keeps the stock NVS (0x9000, 24 KB) and PHY (0xf000) partitions
  and grows the app partition from 1 MB to 3 MB for the Wi-Fi stack. Writing it keeps the
  stock settings.

Flash by hand (the installer does the same with more checks):

```sh
python -m esptool --chip esp32 -p PORT -b 115200 --before default_reset --after hard_reset \
  write_flash --flash_mode keep --flash_freq keep --flash_size keep -z \
  0x1000 build/bootloader/bootloader.bin 0x8000 build/partition_table/partition-table.bin \
  0x10000 build/mcu_fw.bin
```

PORT is the Chromatic's USB serial port (USB ID 374e:0101): `/dev/cu.usbmodem*` on macOS,
`/dev/ttyACM*` on Linux, a COM port on Windows. 115200 baud only.

## Things to know before flashing anything by hand

* The Chromatic's USB serial port is made by the FPGA. Any FPGA flash or SRAM operation over
  JTAG drops it; `openFPGALoader --cable gwu2x -r` brings it back.
* The FPGA's JTAG bridge (GWU2X, USB ID 33aa:0120) is a separate chip, so the FPGA can always
  be rewritten even when the FPGA image is bad.
* `openFPGALoader --dump-flash` also stops the FPGA (it erases SRAM to reach the flash).
* Back up both flash chips before the first write:
  `esptool ... read_flash 0 0x400000 esp32.bin` and
  `openFPGALoader --cable gwu2x --dump-flash --file-size 4194304 fpga.bin`.
* Bump the FPGA version when you change the RTL, so the ModRetro Update Tool can still
  recognise and restore the console.
