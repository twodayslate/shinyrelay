# Experimental AirDrop receiver

This opt-in ESP32 build adds **System → AirDrop** to Shiny Relay 1.1.15.
Press **B** to choose a destination, then press **A** to listen for two minutes.
AirDrop uses a direct Wi-Fi link and works independently of the local network.
In Finder on your Mac, share one `.gb` or `.gbc` file via AirDrop and look for
**Chromatic**. Press **A** on the console to approve the pending request. An
approved transfer can continue if the menu closes. The console shows **Waiting
for ROM** until the sender starts its upload, then shows a percentage once it
knows the ROM size. If the transfer fails, the console shows the receive error.
Press **B** in the AirDrop menu to cancel before the transfer finishes receiving.
Each listen window advertises a fresh AirDrop service once the receiver is
ready. The service refreshes while listening and expires shortly after stopping
if Finder misses the final announcement.
Finder can still take several seconds to connect on a fresh listen window.
If Finder has trouble finding Chromatic or getting an approval prompt, run
`./tools/chromatic-airdrop browse` from the project root before retrying. On a
Mac with the Swift command-line tools, this keeps peer-to-peer discovery active
for up to ten minutes while Finder handles the transfer. Press **Control-C**
after the session to stop browsing.

## Send over local Wi-Fi

Use **Local Wi-Fi** for large ROMs such as a full 4 MiB cartridge image.
The Mac and Chromatic need to be on the same local network. You can keep the
Mac's usual Wi-Fi settings. The Chromatic joins its saved network.

1. Open **System → AirDrop** on the Chromatic. Press **Left** or **Right**
   to select **Local Wi-Fi**.
2. Press **B** to select the destination. Choose **Cartridge** for the
   OpenAI DevDay cartridge. Press **A** to listen.
3. Run the command below with the IPv4 address shown on the console.
   Enter the 20-character code shown below the address when prompted.
4. Press **A** on the Chromatic to accept the incoming ROM. For the
   cartridge destination, the command reports the console's verified
   SHA-256. The final overwrite confirmation appears on the console.

```sh
./tools/chromatic-airdrop send DISPLAYED_IP /path/to/game.gbc
```

The command uses Python 3. The ROM is sent directly to the console over TLS
using the displayed code to verify the receiver. Local Wi-Fi streams the
raw ROM into the FPGA in 1 KiB writes. It requires no cloud service, USB
data connection, or SD card for a cartridge transfer.

## Destinations

The serial console also supports `airdrop start [auto|device|sd|play|cart]` for
Finder or `airdrop local [auto|device|sd|play|cart]` for Local Wi-Fi.
Use `airdrop status` to see the receive state and `airdrop stop` to cancel.

- **Auto** (default) saves the ROM in the Chromatic's game library. It uses the
  SD card if the console library is unavailable or the ROM will not fit.
- **On Chromatic** saves directly to the console's internal game library.
- **SD card** saves to `/GAMES` using the received filename, with a suffix
  added when the name is already taken.
- **Play now** launches the ROM from RAM for the current play session.
- **Cartridge** installs to the OpenAI DevDay cartridge with the supported
  4 MiB ISSI IS29GL032 flash. With this firmware running, the ROM transfer
  and cartridge install require neither a USB cable nor an SD card. Select
  **Cartridge** before listening. The console receives and checks the entire
  ROM, with a separate verification percentage, before showing
  **OVERWRITE CARTRIDGE?**. The verified ROM stays ready while the console is
  powered, even if you close and reopen the AirDrop screen. Press **A** to
  replace the game, or **B** to cancel. The write erases the current game,
  saves may be lost, and this workflow makes no backup of the cartridge.

  The console checks the flash ID, command set, and erase geometry before
  writing. On the first install, it verifies that a blank sector outside the
  current ROM can be programmed and erased. If none is available, it stops
  before modifying the current ROM. It then programs the game in 1 KiB
  chunks, retains cartridge save RAM, and verifies the ROM before reporting
  success. The cartridge screen shows separate writing and verification
  percentages. The verification bar follows bytes read back from the cartridge,
  including the boot sector committed at the end. **WRITE COMPLETE** holds at
  100% for about five seconds before the game boots. Keep the Chromatic powered
  and the cartridge inserted until the write ends. After an interrupted write,
  send the same ROM to resume.

Games saved to the internal library or SD card appear under **System → Games**.
Finder reports progress from the Mac's upload queue. It can reach 100% while
the Chromatic is still receiving the archive over Wi-Fi. Check the console
for received bytes, ROM verification, and the result of saving or writing it.

Finder sends one ROM in a DvZip-compressed or stored CPIO archive.
For the cartridge destination, it receives the archive into FPGA scratch RAM
in 1 KiB chunks. When the archive fits in the scratch area, the receiver closes
the Wi-Fi link and shows **UNPACKING ROM...** while decoding it into a separate
FPGA RAM region. Larger archives are decoded as they arrive. For every
destination, the unpacked ROM can be at most 4 MiB and the receiver finishes
saving after releasing the radio.
Stop an existing RAM game before listening. This requires the full Shiny
Relay FPGA design with version 18.30 or later. The wireless link is paused
while the receiver owns the radio.

## Install locally over USB

Run these commands from the project root. Use a USB data cable, switch the
Chromatic on, and keep it connected until the script finishes. Use charged or
fresh batteries. The firmware install and subsequent AirDrop
transfers can both run offline after setup. Setup downloads the ESP32 tools and
caches the verified Shiny Relay 1.1.15 and FPGA 18.36 release files. On macOS,
`setup --fpga` installs openFPGALoader via Homebrew for the FPGA checks. The
script uses an existing copy if it is already on your `PATH`.

```sh
./tools/chromatic-airdrop setup --fpga
./tools/chromatic-airdrop check
```

If `check` suggests `install`, use the app-only path. The first command previews
the operation. The second backs up the ESP32 and writes the AirDrop app.

```sh
./tools/chromatic-airdrop install
./tools/chromatic-airdrop install --apply
```

The installer checks the Chromatic's USB identity, ESP32 model and revision,
flash capacity and ID, FPGA model and flash ID, and ESP32 boot security
settings. It verifies that the USB interfaces belong to the same console and
validates the backup before writing. After flashing, it checks that the expected
firmware boots. Pass `--sha256` with the release checksum to require an exact
match for the app image.

For a first install from stock firmware or an older layout, use `--bootstrap`.
The bootstrap reads the FPGA flash twice and compares the copies. It then
writes both chips after verifying both backups. On the Shiny Relay recovery/full
FPGA layout, it copies the existing game area that fits below both FPGA image
slots. Keep the first full backup to recover your previous firmware and
internal game data.

```sh
./tools/chromatic-airdrop install --bootstrap
./tools/chromatic-airdrop install --bootstrap --apply
```

Once the write completes, open **System → AirDrop**. The installer uses
`mcu/build/airdrop/mcu_fw.bin` by default. Build the Local Wi-Fi firmware
from this branch with the command below. The older
[AirDrop prerelease](https://github.com/twodayslate/shinyrelay/releases/tag/v1.1.15-airdrop.5)
has the Finder receiver. To use an image from another path, pass
`--image /path/to/mcu_fw.bin` to each install command. Use
`install --official` for the cached public Shiny Relay release.

To keep the licensed ModRetro **Please Wait** image above the cartridge status,
supply the 160 × 144 `please_wait.bmp` from your ModRetro Cart Clinic
installation when building. The artwork is loaded from the local file at build
time. The bottom of the screen shows the current phase, measured progress, and
power warning while the writer works.

```sh
SHINYRELAY_CART_CLINIC_BMP='/Applications/ChromaticFirmwareUpdater.app/Contents/Resources/resources/img/cartclinic/please_wait.bmp' \
  ./tools/chromatic-airdrop build
```

### Back up and restore

Backups are stored in private directories under
`~/.local/share/chromatic-airdrop/backups`. A backup can contain Wi-Fi settings.
Use `backup` for both chips or `backup --esp-only` for the ESP32 alone. A full
backup and a full restore require openFPGALoader. Use the directory printed by
the backup or installer as the argument to `restore`.

```sh
./tools/chromatic-airdrop backup
./tools/chromatic-airdrop restore /path/to/backup-directory
./tools/chromatic-airdrop restore /path/to/backup-directory --apply
```

If a failed FPGA write leaves only the JTAG bridge visible, connect the original
Chromatic by itself and use `restore /path/to/backup-directory --fpga-only` to
preview recovery. Add `--apply` to restore the FPGA. Once USB serial returns,
run the full restore if the ESP32 also needs to be recovered.

## Build the ESP32 app

Use ESP-IDF 5.3.4 with the ESP32 toolchain and a fresh SDK configuration.
From the source root with the ESP-IDF environment loaded:

```sh
./tools/chromatic-airdrop build
```

The image is `mcu/build/airdrop/mcu_fw.bin`. The build uses the Shiny Relay
Wi-Fi install partition layout. See the generated `flasher_args.json` for
the layout.

The ESP32 cross-build, AirDrop advertisement encoding, and DvZip/CPIO decoder
passed their checks. The app-only USB install, reboot, and AirDrop listener
passed on a physical Chromatic with FPGA 18.36. Finder on macOS 27.2.1 listed
**Chromatic** under **Other Devices** with the Mac's Wi-Fi on Auto and no
Mac discovery helper running. With a fresh service identity and the connection
retry fix, the first identity reply arrived about 6, 9, and 12 seconds after
starting the listener in three hardware tests. One run needed a Finder retry
before the console appeared. The receiver also completed a controlled retry
after a completed TLS connection reset before sending its request.
A 32 KiB homebrew ROM transferred from Finder
to **Play Now** with the Mac's Wi-Fi on Auto. Saving to the device library and
SD card still needs end-to-end testing. The receiver uses the nearby-device
mode with a temporary certificate and local approval.

A physical Chromatic received a 4 MiB diagnostic ROM over AWDL, verified it
in FPGA RAM, and reached the cartridge overwrite prompt. The test canceled
there and the cartridge writer recorded zero writes. The DevDay flash writer
passed a host simulation, including model and protection checks, a failed
journal, and a complete 4 MiB write and readback.

A full 4 MiB Doom GBC build reached the cartridge overwrite prompt over
Local Wi-Fi with the Mac's Wi-Fi on Auto. The sender matched the SHA-256
reported after the Chromatic read back all 4 MiB. The test canceled
at the prompt and confirmed zero cartridge erase or program operations.
Finder timed out with this ROM. The first physical cartridge write still
needs end-to-end verification.

## Test the archive reader on a host

From the source root, with a C compiler, C++17 compiler, and zlib:

```sh
nw=mcu/components/nw
test_dir=$(mktemp -d)
cc -O2 -DCONFIG_NW_AIRDROP=1 -c "$nw/cartflash/cf_inflate.c" -o "$test_dir/inflate.o"
c++ -std=c++17 -O2 -DCONFIG_NW_AIRDROP=1 -I"$nw/cartflash" \
  "$nw/airdrop/archive.cpp" "$nw/airdrop/host/archive_test.cpp" "$test_dir/inflate.o" \
  -lz -o "$test_dir/archive-test"
"$test_dir/archive-test"
```
