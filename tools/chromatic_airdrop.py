import argparse
import fcntl
import hashlib
import hmac
import http.client
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "mcu/build"
CACHE = BUILD / "shiny-relay-1.1.15"
BACKUPS = Path.home() / ".local/share/chromatic-airdrop/backups"
RELEASE_URL = "https://install.shinyrelay.com/images/"
FLASH_SIZE = 0x400000
APP_SLOT_SIZE = 0x1E0000
MAC = r"(?:[\da-f]{2}:){5}[\da-f]{2}"

BOOTLOADER = "esp/bootloader.bin"
PARTITION_TABLE = "esp/partition-table.bin"
STOCK_APP = "esp/mcu_fw.bin"
OTA_DATA = "esp/ota_data_initial.bin"
FULL_FPGA = "fpga/r1836_p3r2.bin"
RECOVERY_FPGA = "fpga/r1831rec3.fs"
RELEASE_FILES = {
    BOOTLOADER: (26768, "859c337e27f7fc1d186dd5d9392f429f3fde50bf54499255777c97daabcbe365"),
    PARTITION_TABLE: (3072, "9157cce3e8df6a80a3e0509c5d55c3157102a9b128975c01f765e7c386f71132"),
    STOCK_APP: (1559104, "5d3b6819291fc7bcf44952960a8372f02931bb3aaa7193bde1d2f521112d83da"),
    OTA_DATA: (8192, "7d2c7ac4888bfd75cd5f56e8d61f69595121183afc81556c876732fd3782c62f"),
    FULL_FPGA: (776998, "13dad32275454077b3307d27984db3a5d7f21715db688432783f76580f2f90de"),
    RECOVERY_FPGA: (2988984, "b69605ffbfedd231711268534b3d53daef3412863b68433db434fbe79a6d6d05"),
}
RECOVERY_PAYLOAD = (372061, "2d3bb12c035eb8cb9210c52342fe1736f74d96fccdadea091892b78e65d7e831")
RECOVERY_HEADER = 0x7C0
FULL_HEADER = 0x780
RECOVERY_BASE = 0x800
GAME_BASE = 0x5C000


class Error(Exception):
    pass


def run(*command, capture=False, timeout=300):
    result = subprocess.run(
        command, text=True, errors="replace", timeout=timeout,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.STDOUT if capture else None,
    )
    if result.returncode:
        if capture:
            print(result.stdout.strip(), file=sys.stderr)
        raise Error(f"{Path(command[0]).name} exited with status {result.returncode}.")
    return result.stdout if capture else None


def fingerprint(data):
    return len(data), hashlib.sha256(data).hexdigest()


def asset(name):
    path = CACHE / name
    if not path.is_file() or fingerprint(path.read_bytes()) != RELEASE_FILES[name]:
        raise Error(f"Missing or invalid release file {path}. Run setup to prepare the cache.")
    return path


def prepare():
    for name, expected in RELEASE_FILES.items():
        path = CACHE / name
        if path.is_file() and fingerprint(path.read_bytes()) == expected:
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
            download = Path(tmp) / path.name
            run("curl", "--fail", "--silent", "--show-error", "--location", "--max-time", "60",
                "--output", str(download), RELEASE_URL + name)
            if fingerprint(download.read_bytes()) != expected:
                raise Error(f"Hash or size mismatch for {name}.")
            download.replace(path)
    print(f"Verified Shiny Relay 1.1.15 release cache at {CACHE}")


def chromatic_ports():
    try:
        from serial.tools.list_ports import comports
    except ImportError as exc:
        raise Error("Run setup to install the local ESP32 tools.") from exc

    return [port.device for port in comports() if port.vid == 0x374E and
            (port.pid in range(0x0101, 0x0109) or
             (port.pid == 0x0100 and port.product == "Chromatic - Player XX"))]


def serial_port(wait=0, allow_missing=False):
    deadline = time.monotonic() + wait
    while True:
        matches = chromatic_ports()
        if len(matches) == 1:
            return matches[0]
        if matches or time.monotonic() >= deadline:
            if not matches and allow_missing:
                return None
            raise Error("Connect and power on exactly one Chromatic over a USB data cable.")
        time.sleep(0.25)


def versions(port, attempts=3):
    from serial import Serial, SerialException

    try:
        with Serial(port=None, baudrate=115200, timeout=0.3) as uart:
            uart.dtr = False
            uart.rts = False
            uart.port = port
            uart.open()
            for _ in range(attempts):
                uart.write(b"\r\nfwversion\r\n")
                deadline = time.monotonic() + 0.8
                while time.monotonic() < deadline:
                    line = uart.readline()
                    match = re.search(rb'\{[^\r\n]*"fpga"[^\r\n]*\}', line)
                    if match:
                        return json.loads(match[0])
    except (SerialException, ValueError):
        pass
    return {}


def esp(port, *args, **kwargs):
    return run(sys.executable, "-m", "esptool", "--chip", "esp32", "--port", port,
               "--baud", "115200", *args, **kwargs)


def identify_esp(port):
    details = esp(port, "flash_id", capture=True)
    mac = re.search(rf"^MAC:\s*({MAC})\s*$", details, re.I | re.M)
    if not (mac and re.search(r"Chip is ESP32-U4WDH \(revision v3\.\d+\)", details)
            and re.search(r"^Features:.*\bEmbedded Flash\b", details, re.M)
            and re.search(r"^Manufacturer:\s*(20|46)\s*$", details, re.I | re.M)
            and re.search(r"^Device:\s*4016\s*$", details, re.I | re.M)
            and "Detected flash size: 4MB" in details):
        raise Error(f"Unrecognized Chromatic ESP32 or flash chip.\n{details.strip()}")
    return mac[1].lower()


def check_esp_security(port):
    fields = ("ABS_DONE_0", "ABS_DONE_1", "FLASH_CRYPT_CNT", "SECURE_VERSION")
    with tempfile.TemporaryDirectory() as tmp:
        summary = Path(tmp) / "efuses.json"
        run(sys.executable, "-m", "espefuse", "--chip", "esp32", "--port", port,
            "--baud", "115200", "summary", "--format", "json", "--file", str(summary),
            *fields, capture=True)
        fuses = json.loads(summary.read_text())
    if any(not fuses[name]["readable"] for name in fields):
        raise Error("Could not verify the ESP32's boot security configuration.")
    if fuses["ABS_DONE_0"]["value"] or fuses["ABS_DONE_1"]["value"]:
        raise Error("Secure boot is enabled. This installer requires a Chromatic that accepts the unsigned app.")
    if bin(int(fuses["FLASH_CRYPT_CNT"]["value"])).count("1") % 2:
        raise Error("ESP32 flash encryption is enabled. This installer writes unencrypted images.")
    if fuses["SECURE_VERSION"]["value"]:
        raise Error("The ESP32 has a nonzero anti-rollback version. This installer requires the stock fuse setting.")


def has_relay_partitions(port):
    with tempfile.TemporaryDirectory() as tmp:
        table = Path(tmp) / "partitions.bin"
        esp(port, "read_flash", "0x8000", "0xc00", str(table), capture=True)
        return fingerprint(table.read_bytes()) == RELEASE_FILES[PARTITION_TABLE]


def matches_mac(port, expected):
    if identify_esp(port) != expected:
        raise Error("The connected Chromatic has a different ESP32 MAC address from the backup.")


def fpga_loader():
    loader = shutil.which("openFPGALoader") or shutil.which("openfpgaloader")
    if not loader:
        raise Error("Install openFPGALoader with brew install openfpgaloader for FPGA operations.")
    return loader


def fpga(*args, timeout=300):
    return run(fpga_loader(), "--cable", "gwu2x", *args, capture=True, timeout=timeout)


def identify_fpga():
    bridges = run(fpga_loader(), "--scan-usb", capture=True)
    if len(re.findall(r"^\s*\d+\s+\d+\s+(?:0x)?33aa:(?:0x)?0120\b", bridges, re.I | re.M)) != 1:
        raise Error("Connect exactly one Chromatic GWU2X USB bridge.")
    output = fpga("--detect")
    ids = re.findall(r"\bidcode\s+(?:0x)?([0-9a-f]+)\b", output, re.I)
    if len(ids) != 1 or int(ids[0], 16) & 0x0FFFFFFF != 0x1281B:
        raise Error(f"Unrecognized Chromatic FPGA.\n{output.strip()}")


def dump_fpga(path, paired_port=None, size=FLASH_SIZE):
    identify_fpga()
    args = ("--dump-flash", "--file-size", str(size), str(path))
    if paired_port is None:
        output = fpga(*args, timeout=900)
    else:
        if serial_port() != paired_port:
            raise Error("The Chromatic serial connection changed before the FPGA backup.")
        command = (fpga_loader(), "--cable", "gwu2x", *args)
        deadline = time.monotonic() + 900
        serial_disconnected = False
        with tempfile.TemporaryFile() as log:
            with subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT) as proc:
                try:
                    while proc.poll() is None:
                        if not serial_disconnected and not chromatic_ports():
                            serial_disconnected = True
                        if time.monotonic() >= deadline:
                            raise Error("The FPGA flash read timed out.")
                        time.sleep(0.1)
                finally:
                    if proc.poll() is None:
                        proc.kill()
            log.seek(0)
            output = log.read().decode(errors="replace")
        if proc.returncode:
            raise Error(f"FPGA read failed.\n{output.strip()}")
        if not serial_disconnected:
            raise Error("Could not confirm that the FPGA bridge and the serial port belong to the same Chromatic.")
    if (not re.search(r"JEDEC ID:\s*0xef4016\b", output, re.I)
            or not path.is_file() or path.stat().st_size != size):
        raise Error(f"Could not read a complete, recognized Chromatic FPGA flash.\n{output.strip()}")
    return path.read_bytes()


def check_esp_backup(data):
    if len(data) != FLASH_SIZE or data[0x1000] != 0xE9:
        raise Error("The ESP32 backup is incomplete or has no bootloader at 0x1000.")
    table = data[0x8000:0x8C00]
    for offset in range(0, len(table), 32):
        entry = table[offset:offset + 32]
        if entry[:2] == b"\xeb\xeb":
            if offset and hashlib.md5(table[:offset], usedforsecurity=False).digest() == entry[16:]:
                return
            break
        if entry[:2] != b"\xaa\x50":
            break
        start = int.from_bytes(entry[4:8], "little")
        size = int.from_bytes(entry[8:12], "little")
        if not size or start + size > FLASH_SIZE:
            break
    raise Error("The ESP32 backup does not contain a valid, checksummed partition table.")


def crc16(data):
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xA001 if crc & 1 else 0)
    return crc


def jump_header(target):
    body = bytes.fromhex("060000000001281b6e800000") + target.to_bytes(4, "big")
    return b"\xff" * 24 + b"\xde" * 4 + b"\xff" * 6 + b"\xa5\xc3" + body + crc16(body).to_bytes(2, "little")


def jump_target(data):
    commands = data[:RECOVERY_BASE]
    sync = commands.find(bytes.fromhex("a5c3060000000001281b6e"))
    if sync != -1:
        start = sync + 2
        body = commands[start:start + 16]
        if len(body) == 16 and commands[start + 16:start + 18] == crc16(body).to_bytes(2, "little"):
            return int.from_bytes(body[12:], "big")
    return None


def check_fpga_image(data):
    target = jump_target(data) or 0
    if target not in (0, RECOVERY_BASE, 0x100000, 0x200000) and not GAME_BASE <= target < FLASH_SIZE:
        raise Error("The FPGA backup points outside a Chromatic firmware slot.")
    payload = data[target:target + 266]
    sync = payload.find(b"\xa5\xc3", 0, 256)
    if (sync == -1 or payload[sync + 2:sync + 3] != b"\x06"
            or int.from_bytes(payload[sync + 6:sync + 10], "big") & 0x0FFFFFFF != 0x1281B):
        raise Error("The FPGA backup has no recognizable Chromatic boot image.")


def fpga_payloads():
    full = asset(FULL_FPGA).read_bytes()
    bits = "".join(line.strip() for line in asset(RECOVERY_FPGA).read_text().splitlines()
                   if not line.lstrip().startswith("//"))
    if len(bits) % 8 or not re.fullmatch(r"[01]+", bits):
        raise Error("Invalid recovery FPGA bitstream.")
    recovery = int(bits, 2).to_bytes(len(bits) // 8, "big")
    if fingerprint(recovery) != RECOVERY_PAYLOAD:
        raise Error("Recovery FPGA payload hash or size mismatch.")
    return full, recovery


def relay_fpga_image(previous, full, recovery):
    base = FLASH_SIZE - ((len(full) + 0xFFF) & ~0xFFF)
    image = bytearray(b"\xff" * FLASH_SIZE)
    header = jump_header(RECOVERY_BASE)
    if previous[RECOVERY_HEADER:RECOVERY_HEADER + len(header)] == header:
        old_base = jump_target(previous)
        game_end = min(base, old_base) if old_base is not None and old_base >= GAME_BASE else base
        image[GAME_BASE:game_end] = previous[GAME_BASE:game_end]
    image[RECOVERY_HEADER:RECOVERY_HEADER + len(header)] = header
    image[FULL_HEADER:FULL_HEADER + len(header)] = jump_header(base)
    image[RECOVERY_BASE:RECOVERY_BASE + len(recovery)] = recovery
    image[base:base + len(full)] = full
    return image


def make_backup(port, mac, destination, include_fpga):
    destination.mkdir(parents=True, exist_ok=True, mode=0o700)
    path = Path(tempfile.mkdtemp(prefix="chromatic-", dir=destination))
    print(f"Backing up firmware to {path}", flush=True)
    esp_image = path / "esp.bin"
    esp(port, "read_flash", "0", hex(FLASH_SIZE), str(esp_image), timeout=900)
    check_esp_backup(esp_image.read_bytes())
    files = [esp_image]
    if include_fpga:
        fpga_image = path / "fpga.bin"
        print("Reading the FPGA flash twice over JTAG.", flush=True)
        original = dump_fpga(fpga_image, paired_port=port)
        check_fpga_image(original)
        with tempfile.TemporaryDirectory() as tmp:
            if dump_fpga(Path(tmp) / "verify.bin", paired_port=serial_port(wait=15)) != original:
                raise Error("The two FPGA backup reads differ.")
        matches_mac(serial_port(wait=10), mac)
        files.append(fpga_image)
    entries = {entry.name: fingerprint(entry.read_bytes()) for entry in files}
    if any(size != FLASH_SIZE for size, _ in entries.values()):
        raise Error(f"Incomplete flash backup in {path}.")
    (path / "backup.json").write_text(json.dumps({"format": 1, "esp_mac": mac, "files": entries}, indent=2) + "\n")
    load_backup(path)
    print(f"Backup verified at {path}", flush=True)
    return path


def load_backup(path):
    info = json.loads((path / "backup.json").read_text())
    entries = info["files"]
    if (info["format"] != 1 or not re.fullmatch(MAC, info["esp_mac"], re.I)
            or set(entries) not in ({"esp.bin"}, {"esp.bin", "fpga.bin"})):
        raise Error("Unrecognized backup manifest.")
    for name, saved in entries.items():
        actual = fingerprint((path / name).read_bytes())
        if actual[0] != FLASH_SIZE or list(actual) != saved:
            raise Error(f"Backup verification failed for {name}.")
    check_esp_backup((path / "esp.bin").read_bytes())
    if "fpga.bin" in entries:
        check_fpga_image((path / "fpga.bin").read_bytes())
    return info["esp_mac"].lower(), "fpga.bin" in entries


def write_esp(port, files, *, bootstrap=False):
    settings = ("dio", "40m", "4MB") if bootstrap else ("keep", "keep", "keep")
    segments = [part for offset, path in files for part in (hex(offset), str(path))]
    esp(port, "write_flash", "--verify", "--flash_mode", settings[0], "--flash_freq", settings[1],
        "--flash_size", settings[2], *segments, timeout=900)


def write_fpga(image, previous):
    if image.read_bytes() == previous:
        print("The FPGA flash already matches the requested image.")
        return
    print("Writing and verifying the FPGA flash over JTAG.", flush=True)
    identify_fpga()
    fpga("--external-flash", "--verify", str(image), timeout=1800)
    with tempfile.TemporaryDirectory() as tmp:
        if dump_fpga(Path(tmp) / "verify.bin") != image.read_bytes():
            raise Error("FPGA flash readback differs from the requested image.")


def relay_fpga_ready(version):
    match = re.fullmatch(r"18\.(\d+)", str(version.get("fpga", "")))
    return bool(match and int(match[1]) >= 30)


def verify_app_boot(data, backup):
    expected = "v" + data[0x30:0x50].split(b"\x00", 1)[0].decode("ascii")
    deadline = time.monotonic() + 18
    while time.monotonic() < deadline:
        port = serial_port(wait=3, allow_missing=True)
        if port:
            running = versions(port, attempts=4)
            if running.get("mcu") == expected and relay_fpga_ready(running):
                print(f"Running MCU {expected}, FPGA {running['fpga']}.")
                return
        time.sleep(0.5)
    raise Error(f"Flash verification passed, but the expected firmware did not report a successful boot. Backup: {backup}")


def install(args):
    app = asset(STOCK_APP) if args.official else args.image.resolve()
    data = app.read_bytes()
    if (data[:1] != b"\xe9" or data[12:14] != b"\x00\x00" or data[0x20:0x24] != b"\x32\x54\xcd\xab"
            or len(data) > APP_SLOT_SIZE):
        raise Error(f"Invalid ESP32 app or image too large for the app partition at {app}.")
    digest = hashlib.sha256(data).hexdigest()
    if args.sha256 and digest != args.sha256.lower():
        raise Error(f"ESP32 app SHA-256 differs from the requested checksum: {digest}")
    info = run(sys.executable, "-m", "esptool", "--chip", "esp32", "image_info", str(app), capture=True)
    if not re.search(r"Validation Hash:\s*[\da-f]+\s*\(valid\)", info, re.I):
        raise Error(f"Invalid ESP32 image validation hash.\n{info.strip()}")
    esp_files = [(0x10000, app), (0x200000, asset(OTA_DATA))]
    if args.bootstrap:
        esp_files[:0] = [(0x1000, asset(BOOTLOADER)), (0x8000, asset(PARTITION_TABLE))]
        payloads = fpga_payloads()

    identify_fpga()
    port = serial_port()
    running = versions(port)
    mac = identify_esp(port)
    if not args.bootstrap and not (has_relay_partitions(port) and relay_fpga_ready(running)):
        raise Error("Could not confirm a compatible Shiny Relay layout and FPGA version over USB. "
                    "Review the install --bootstrap plan first.")
    check_esp_security(port)
    print(f"Verified Chromatic FPGA GW5A-25 and ESP32-U4WDH rev. 3 with 4 MiB flash on {port} ({mac}).")
    print("Plan: " + ("back up both chips, install the Shiny Relay FPGA and ESP32 firmware."
                       if args.bootstrap else "back up the ESP32, install the app, and reset the OTA selection."))
    print(f"App image: {app}")
    print(f"App SHA-256: {digest}")
    if not args.apply:
        print("Run the same command with --apply to write the firmware.")
        return

    if not args.bootstrap:
        print("Checking the FPGA flash ID and its association with the USB serial port.", flush=True)
        with tempfile.TemporaryDirectory() as tmp:
            dump_fpga(Path(tmp) / "probe.bin", paired_port=port, size=0x10000)
        port = serial_port(wait=15)
        matches_mac(port, mac)
    backup = make_backup(port, mac, args.backup_dir, args.bootstrap)
    with tempfile.TemporaryDirectory() as tmp:
        checked_app = Path(tmp) / "mcu_fw.bin"
        checked_app.write_bytes(data)
        esp_files[-2] = (0x10000, checked_app)
        if args.bootstrap:
            previous = (backup / "fpga.bin").read_bytes()
            image = Path(tmp) / "shiny-relay-fpga.bin"
            image.write_bytes(relay_fpga_image(previous, *payloads))
            write_fpga(image, previous)
        port = serial_port(wait=10)
        matches_mac(port, mac)
        write_esp(port, esp_files, bootstrap=args.bootstrap)
    verify_app_boot(data, backup)
    print("Firmware verified. " + ("Check the console firmware screen." if args.official
                                   else "Open System > AirDrop on the Chromatic."))


def restore(args):
    path = args.backup.resolve()
    mac, include_fpga = load_backup(path)
    if args.fpga_only and not include_fpga:
        raise Error("This backup contains only ESP32 flash.")
    port = serial_port(allow_missing=args.fpga_only)
    if port is not None:
        matches_mac(port, mac)
        if not args.fpga_only:
            check_esp_security(port)
    if include_fpga:
        identify_fpga()
    parts = "FPGA" if args.fpga_only else ("FPGA and ESP32" if include_fpga else "ESP32")
    print(f"Plan: restore {parts} flash from {path} to {mac}.")
    if port is None:
        print("Serial is unavailable. Connect only the original Chromatic before restoring the FPGA.")
    if not args.apply:
        print("Run the same command with --apply to restore the firmware.")
        return
    if include_fpga:
        with tempfile.TemporaryDirectory() as tmp:
            print("Reading the FPGA flash over JTAG.", flush=True)
            previous = dump_fpga(Path(tmp) / "before.bin", paired_port=port)
            if port is not None:
                matches_mac(serial_port(wait=15), mac)
            write_fpga(path / "fpga.bin", previous)
    port = serial_port(wait=15)
    matches_mac(port, mac)
    if not args.fpga_only:
        write_esp(port, [(0, path / "esp.bin")])
    print("Restore verified.")


def send_rom(args):
    try:
        address = ipaddress.IPv4Address(args.address)
    except ipaddress.AddressValueError as exc:
        raise Error("Enter the IPv4 address displayed on the Chromatic.") from exc

    suffix = args.rom.suffix.lower()
    if suffix not in (".gb", ".gbc"):
        raise Error("Choose a .gb or .gbc file.")
    filename = re.sub(r"[^A-Za-z0-9_. -]", "_", args.rom.stem)[:59].strip(". ") or "game"
    code = (args.code or input("Code shown on the Chromatic: ")).strip().lower()
    if not re.fullmatch(r"[0-9a-f]{20}", code):
        raise Error("Enter the 20-character code shown under the address.")

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE  # The on-screen code pins the session certificate below.
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.maximum_version = ssl.TLSVersion.TLSv1_2
    connection = http.client.HTTPSConnection(str(address), 8770, timeout=180, context=context)
    try:
        with args.rom.open("rb") as source:
            size = os.fstat(source.fileno()).st_size
            if not 0x150 <= size <= 4 * 1024 * 1024:
                raise Error("The ROM must be between 336 bytes and 4 MiB.")
            connection.connect()
            certificate = connection.sock.getpeercert(binary_form=True)
            if not hmac.compare_digest(hashlib.sha256(certificate).hexdigest()[:20], code):
                raise Error("The Chromatic code did not match. Start a fresh listening session.")

            print("Press A on the Chromatic to accept the incoming ROM.", flush=True)
            connection.request("POST", "/Ask", body=b"")
            with connection.getresponse() as reply:
                reply.read()
                if reply.status != 200 or reply.will_close:
                    raise Error(f"The Chromatic could not accept the transfer (HTTP {reply.status}).")
            # Never reconnect without checking the new TLS session's certificate.
            connection.auto_open = False

            connection.putrequest("POST", "/Upload")
            connection.putheader("Content-Length", str(size))
            connection.putheader("X-Chromatic-File", filename + suffix)
            connection.endheaders()
            digest = hashlib.sha256()
            remaining = size
            next_progress = 10
            while remaining:
                block = source.read(min(8192, remaining))
                if not block:
                    raise Error("The ROM changed size during upload.")
                connection.send(block)
                digest.update(block)
                remaining -= len(block)
                percent = (size - remaining) * 100 // size
                if percent >= next_progress:
                    print(f"Sent {percent}%", flush=True)
                    next_progress = percent + 10
            print("Waiting for the Chromatic to check the ROM.", flush=True)
            with connection.getresponse() as reply:
                if reply.status != 200:
                    raise Error(f"The Chromatic could not stage the ROM (HTTP {reply.status}).")
                verified = reply.read(65)
            if verified:
                expected = digest.hexdigest()
                if not hmac.compare_digest(verified, expected.upper().encode("ascii")):
                    raise Error("The Chromatic reported a different ROM checksum. Cancel on the console.")
                print(f"Chromatic verified {size:,} bytes (SHA-256 {expected}).")
                print("The cartridge overwrite decision is on the Chromatic.")
            else:
                print("The ROM arrived. Check the Chromatic for the save result.")
    except (OSError, http.client.HTTPException) as exc:
        raise Error(f"Local Wi-Fi transfer failed: {exc}") from exc
    finally:
        connection.close()


def main():
    parser = argparse.ArgumentParser(prog="chromatic-airdrop", description="Set up and use Chromatic AirDrop locally.")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("setup", help="Install ESP32 tools and release files. Add --fpga for openFPGALoader.")
    commands.add_parser("prepare", help="Download only missing or invalid release files.")
    commands.add_parser("build", help="Build the app with ESP-IDF 5.3.4.")
    commands.add_parser("browse", help="Keep macOS peer-to-peer discovery active while using Finder AirDrop.")
    sender = commands.add_parser("send", help="Send a ROM to the Chromatic over local Wi-Fi.")
    sender.add_argument("address", help="IPv4 address shown on the Chromatic.")
    sender.add_argument("rom", type=Path, help="Local .gb or .gbc file.")
    sender.add_argument("--code", help="20-character code shown on the Chromatic. Prompts if omitted.")
    commands.add_parser("check", help="Identify the connected Chromatic and check its partition layout.")
    backup = commands.add_parser("backup", help="Back up flash without installing firmware.")
    backup.add_argument("--esp-only", action="store_true", help="Skip the FPGA flash backup.")
    installer = commands.add_parser("install", help="Plan or install the AirDrop firmware.")
    installer.add_argument("--bootstrap", action="store_true", help="Install the Shiny Relay FPGA and ESP32 layout.")
    selection = installer.add_mutually_exclusive_group()
    selection.add_argument("--official", action="store_true", help="Install the pinned public app without AirDrop.")
    selection.add_argument("--image", type=Path, default=BUILD / "airdrop/mcu_fw.bin", help="ESP32 app image path.")
    installer.add_argument("--sha256", help="Require the ESP32 app to match this SHA-256 checksum.")
    rollback = commands.add_parser("restore", help="Plan or restore a backup to the same console.")
    rollback.add_argument("backup", type=Path, help="Backup directory containing backup.json.")
    rollback.add_argument("--fpga-only", action="store_true", help="Recover the FPGA when its USB serial port is unavailable.")
    for writer in (installer, rollback):
        writer.add_argument("--apply", action="store_true", help="Write changes to the connected Chromatic.")
    for creator in (backup, installer):
        creator.add_argument("--backup-dir", type=Path, default=BACKUPS, help="Parent directory for private backups.")
    args = parser.parse_args()

    if args.command == "prepare":
        prepare()
        return
    if args.command == "browse":
        if sys.platform != "darwin":
            raise Error("Peer-to-peer browsing for Finder requires macOS.")
        run("xcrun", "swift", ROOT / "tools/chromatic-airdrop-browse.swift", timeout=660)
        return
    if args.command == "send":
        send_rom(args)
        return
    lock_dir = BACKUPS.parent
    lock_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    with (lock_dir / "usb.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise Error("Another Chromatic command is using USB.") from exc
        hardware_command(args)


def hardware_command(args):
    if args.command == "check":
        port = serial_port()
        running = versions(port)
        mac = identify_esp(port)
        layout = has_relay_partitions(port)
        print(f"Chromatic {mac} on {port}")
        print(f"Running versions: {json.dumps(running) if running else 'unavailable over USB'}")
        print(f"Shiny Relay partition table: {'matches' if layout else 'different layout'}")
        print(f"Suggested plan: install{'' if layout and relay_fpga_ready(running) else ' --bootstrap'}")
    elif args.command == "backup":
        port = serial_port()
        make_backup(port, identify_esp(port), args.backup_dir, not args.esp_only)
    elif args.command == "install":
        install(args)
    elif args.command == "restore":
        restore(args)


if __name__ == "__main__":
    os.umask(0o077)
    try:
        main()
    except (Error, OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        sys.exit(130)
