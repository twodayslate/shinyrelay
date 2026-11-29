# Network window v1 (Chromatic)

A memory-mapped mailbox in the Chromatic FPGA that a GB/GBC game reads and
writes directly, with the ESP32 (Wi-Fi) behind it. It gives Shiny Gen GBC games
generic internet access (game updates, leaderboards, fetching content) and
leaves the link port free for multiplayer (CWL2, `PROTOCOL.md`).

```
 GB CPU ── FF58-FF5F ──► net_window.v ── UART 0x8F packets ──► ESP32 ── HTTPS ──► Shiny Gen gateway
          (hClk)          TX 2 KiB / RX 4 KiB   (gClk, 115200)     credentials,      allow-list,
                          BSRAM mailboxes                          policy, rate      per-game data
```

Status (2026-10-09 evening): **integrated and verified on the Chromatic** (FPGA
18.21 in SRAM, ESP32 0.13.15 flashed), not flashed to FPGA flash yet. See
section 10 for the hardware results and how to rerun them. Earlier the same
day: simulation only (RTL, testbenches, C reference of the ESP32 service,
GBDK library + test ROM, SameBoy hook).

---

## 1. Where it lives in the GB address map

The window uses **FF58-FF5F** (8 registers) in the I/O page.

What is already taken around there, on a real CGB and in this core
(`fpga/esp32t/src/rtl/EMU/CORE/gb.v`):

| Address | CGB | This core |
|---|---|---|
| FF4C KEY0 | boot ROM only | `sel_key0` (while the boot ROM runs) |
| FF4D KEY1 | speed switch | `sel_key1` |
| FF4F VBK | VRAM bank | `sel_vram_bank` |
| FF50 | boot ROM off | `sel_FF50` |
| FF51-FF55 | HDMA | `sel_hdma` |
| FF56 RP | infrared | `sel_rp` |
| **FF57-FF67** | **unmapped (reads 0xFF)** | **not decoded (reads 0xFF)** |
| FF68-FF6B | palettes | `sel_video_reg` (FF68-FF6C) |
| FF6C OPRI | object priority | `sel_video_reg` |
| FF70 SVBK | WRAM bank | `sel_wram_bank` |
| FF72-FF75 | undocumented, read/write | `sel_FF72`..`sel_FF75` |
| FF76/FF77 | PCM12/PCM34 | `sel_audio` |
| FF78-FF7F | unmapped | not decoded (Tetris writes FF7F by a known bug) |

FF57-FF67 is the largest hole that no CGB, GBA-in-CGB-mode or this core uses.
The window takes FF58-FF5F and leaves FF57 and FF60-FF67 for later.

**Cartridges are not affected.** The FFxx page never reaches the cartridge bus:
in `gb.v`, `cart_sel = ext_bus_rom_sel | ext_bus_cram_sel`, i.e. only
0000-7FFF and A000-BFFF assert cartridge strobes; FF58-FF5F asserts neither
`cart_rd` nor `cart_wr`. MBC mappers, flash carts (EZ-Flash, EverDrive) and
RTC carts see nothing. Works the same in DMG-compatibility mode.

**Accidental use is guarded by a lock.** Until a game writes the 4-byte key,
the window does not drive the bus at all: every read of FF58-FF5F returns 0xFF
exactly as on stock hardware, and writes other than the key are ignored. A game
that clears the whole I/O page in a loop (some do) cannot open it: the key has
to be `'S' 'G' 'N' 'W'` in order (a zero, which such loops write, also *locks*
an open window). A game reset locks it too.

## 2. Registers

| Addr | Name | Read | Write |
|---|---|---|---|
| FF58 | NW_ID | `0x4E` ('N') once unlocked | key bytes `53 47 4E 57`; `00` = lock |
| FF59 | NW_VER | `0x10` = v1.0 (high nibble major, low nibble minor) | - |
| FF5A | NW_CMD / NW_ERR | NW_ERR: first error since the last CLR_ERR (sticky) | command, below |
| FF5B | NW_STAT | status bits, below | - |
| FF5C | NW_PTRL | pointer bits 7:0 | pointer bits 7:0 |
| FF5D | NW_PTRH | pointer bits 12:8 | pointer bits 12:8 |
| FF5E | NW_DATA | `RX[ptr++]` (0xFF + error if not available) | `TX[ptr++]` |
| FF5F | reserved | 0xFF | ignored |

While locked, all eight read 0xFF.

**NW_STAT** (FF5B): bit 0 `BUSY` (a request is with the ESP32; TX is locked),
bit 1 `RX_READY` (a response is in RX), bit 2 `ERR` (NW_ERR != 0), bit 3 `SVC`
(the ESP32 service is attached and alive), bit 4 `ONLINE` (it has Internet),
bit 5 `NOTIFY` (the service has something for this game: poll with `POLL`),
bits 6-7 read 0. So an open window never reads STAT = 0xFF.

**Commands** (write FF5A): `00` CLR_ERR, `01` SEND, `02` RX_ACK, `03` ABORT.

| SEND | requires `SVC`, not `BUSY`, `1 <= PTR <= 2048`. Request length = PTR. Sets BUSY, clears RX_READY (an implicit RX_ACK), resets PTR to 0. |
|---|---|
| RX_ACK | done with the response: clears RX_READY. |
| ABORT | gives up on the request in flight (BUSY -> 0) and drops RX_READY. A late response for it is discarded. |

**NW_ERR codes:** 0 none, 1 BUSY (SEND or a data write while busy), 2 NOSVC
(SEND with no service), 3 TX_OVERRUN (write past 2 KiB; PTR stops at 2048),
4 RX_UNDERRUN (read at or past the response length), 5 BADLEN, 6 BADCMD,
7 NOT_READY (data read with no response), 8 SVC_LOST (the service went away
while BUSY; the request is aborted). The first error sticks until CLR_ERR, so a
loop can check once at the end.

**Pointer and data port.** One pointer serves both buffers: writes to NW_DATA
go to TX[ptr], reads come from RX[ptr], and each access steps the pointer.
Set PTR to 0 before writing a request (SEND resets it anyway) and before reading
a response. Random access (set PTR, read) is allowed in RX.

**Speed.** `ld a,[c]` with C = `$5E` takes 2 M-cycles; the copy loop
`ld a,[c] / ld [hl+],a` is 4 M-cycles per byte, so 1 KiB moves in 3.9 ms at
normal speed (23% of a frame) and 2 ms in double speed. `nwlib`'s 8x unrolled
routine is 4.5 M-cycles per byte. Measured in RTL sim: 1000 bytes in 4000
M-cycles = 3.8 ms. Writes are the same cost.

## 3. Detection and lifecycle

```c
if (nw_open()) {                 // write the key, then FF58 == 0x4E and FF59 >> 4 == 1
    if (nw_wait_svc(180)) {      // up to 3 s for the ESP32 (it may be waking from sleep)
        nw_identify(game_id, version, "TITLE");
        ...
    }
}                                 // not present: stock Chromatic, real GBC, emulator -> play offline
```

- Stock Chromatic / real GBC / GBA: FF58 reads 0xFF after the key, so
  `nw_open()` returns 0. The key writes are harmless there (unmapped).
- A newer window (v2) keeps the v1 registers; games check `NW_VER >> 4 == 1`
  and may use features of a higher minor.
- `SVC` can drop at any time (OSD switch, ESP32 reboot, 4 s without a
  keepalive). A request in flight then fails with SVC_LOST; the game retries
  later.
- GB reset or writing 0 to FF58 locks the window and aborts any request; the
  ESP32 forgets the IDENTIFY session.
- Save states / rewind do not capture window state. Loading a state while a
  request is in flight just leaves a stale BUSY; games treat a long BUSY as a
  timeout (ABORT).

## 4. Requests and responses

The game writes a request into TX at offset 0, SENDs, polls STAT (once per
frame is plenty), reads the response from RX, then RX_ACKs.

**Request** (TX): `[ver=1, op, flags=0, 0, body...]`, at most 2048 bytes.

**Response** (RX): `[ver=1, status, handle, flags, body_len u16, total_len u32, body...]`
(10-byte header, little endian), at most 4096 bytes, so a body of up to 4086.
`flags` bit 0 `MORE`: the resource is `total_len` bytes; read the rest with
`BLOB_READ(handle, offset, max)`.

| op | name | body | answer |
|---|---|---|---|
| 01 | INFO | - | `[nw_ver, fw_major, fw_minor, online, enabled, identified, tx_size u16, rx_size u16]`, answered by the ESP32 itself |
| 02 | IDENTIFY | `game_id[16], version u16, title (NUL)` | OK. Required once per session before anything below |
| 03 | GET | `path (NUL)` | resource bytes (first 4086; `MORE` + handle for the rest) |
| 04 | POST | `path (NUL), content` | the server's answer |
| 05 | SERVICE | `service u8, opaque` | opaque; routed by the gateway to a named service |
| 06 | UPDATE_CHECK | - (uses the IDENTIFY id + version) | `[available u8, new_version u16, size u32, handle u8]` |
| 07 | BLOB_READ | `handle u8, offset u32, max u16` | bytes |
| 08 | POLL | - | pending notifications (clears NOTIFY) |
| 09 | LB_SUBMIT | `board u8, score u32, name[8]` | `[rank u16]` |
| 0A | LB_TOP | `board u8, start u16, count u8` | `count x [rank u16, score u32, name[8]]` |

Status: 0 OK, 1 BAD_REQUEST, 2 NOT_IDENTIFIED, 3 DENIED, 4 NOT_FOUND,
5 OFFLINE, 6 TIMEOUT, 7 SERVER_ERROR, 8 TOO_LARGE, 9 RATE_LIMITED,
10 UNSUPPORTED.

**Versioning.** Three independent numbers: `NW_VER` (registers, FPGA),
the message `ver` byte (this table; the ESP32 answers UNSUPPORTED to an unknown
`ver` or `op`), and `INFO` (ESP32 firmware). New ops and new trailing fields
are minor changes: senders zero reserved bytes, readers ignore bytes past what
they know. Anything else bumps `ver`.

**A game must handle:** NOT_IDENTIFIED (the ESP32 rebooted and lost the
session: IDENTIFY again and retry), RATE_LIMITED / OFFLINE / TIMEOUT (back off,
retry later), SVC_LOST / its own timeout (ABORT, retry later). Every request
gets exactly one response unless aborted: the ESP32 answers TIMEOUT itself
after 10 s.

**Interrupts.** None in v1: the five IF bits are all taken (VBlank, STAT, Timer,
Serial, Joypad); Serial belongs to the link port, and faking a Joypad IRQ would
confuse games that use it for STOP wake-up. Poll STAT once per frame. A v2 could
add an opt-in "raise Joypad IRQ on RX_READY" bit for games that want it.

## 5. Security

- **Credentials never reach the game.** The ESP32 holds the Wi-Fi password and
  the device token (NVS). The token is added by the ESP32 to its HTTPS calls; it
  is never written into RX, and nothing the game can send asks for it.
- **No arbitrary hosts.** The game names *paths*, not URLs. The ESP32 talks to
  one fixed gateway (`https://<shiny gen api>/gbnet/v1/`), scoped to the
  identified game: `GET levels/w1.bin` becomes `.../games/<game_id>/levels/w1.bin`.
  Paths are checked on the ESP32 (`nw_path_ok`): relative only, `[A-Za-z0-9._~/-?=&+]`,
  no `..`, `//`, `:`, `@`, `%`, `\`, spaces or controls, at most 200 characters.
  Anything else is DENIED before it leaves the device. Adding another host is an
  ESP32 firmware / user setting, never something a ROM can do.
- **IDENTIFY is a claim, not authentication.** A ROM can be read and copied,
  so it holds no secrets and can claim any game id. The gateway decides what a
  game id may do (allow-list per game: which paths, which leaderboards, size
  quotas), and treats leaderboard scores as untrusted (plausibility checks,
  per-device limits). The device token identifies the console, so abuse is
  attributable and revocable per device.
- **The user decides.** OSD SYSTEM > NETWORK (next to WI-FI LINK) switches the
  service off: the ESP32 then sends CONFIG without SVC, games see `SVC = 0`,
  SEND fails with NOSVC.
- **Rate limits on the device.** Token bucket on the ESP32 (default 4 requests
  per second, burst 8) plus one request in flight at a time (the mailbox
  enforces it): a looping ROM cannot flood the gateway or keep the radio busy.
- **The FPGA trusts nothing it does not have to.** RXDATA only lands while a
  request is active, for its id, at the expected offset; a response is posted
  only for the request in flight; stale responses (aborted ids) are dropped;
  the RX length is checked against what actually arrived.
- **Responses are data.** The window never executes or maps anything; the game
  copies bytes into its own RAM.

## 6. How the use cases map

**Leaderboards:** IDENTIFY, `LB_SUBMIT(board, score, name)` at game over,
`LB_TOP(board, 0, 10)` for the table. Each is one round trip of < 100 bytes.

**Fetching content** (levels, text, daily challenges): `GET path`. Up to 4086
bytes come back in one response; bigger resources set `MORE` and the game pulls
the rest with `BLOB_READ(handle, offset, 4086)` into WRAM/SRAM banks.

**Game updates.** `UPDATE_CHECK` after IDENTIFY says whether a newer version
exists (and sets NOTIFY when the ESP32 learns of one in the background). Applying
an update is *not* done through the 4 KiB window by default:
- Preferred (roadmap C): the game shows "update available, apply from the
  menu"; the ESP32 downloads the ROM itself and the system (outside the game)
  either reflashes a writable cart or boots it from the PSRAM virtual cart. The
  window only carries the question and the answer.
- In-game self-update (a Shiny Gen cart whose flash the game can program):
  `BLOB_READ` the new image chunk by chunk and program it from a WRAM routine.
  At UART speed (~11 KB/s) 1 MiB takes ~95 s; with the QSPI fast path (section
  8) a few seconds.

**Notifications / push:** the ESP32 sets NOTIFY in CONFIG; the game sees STAT
bit 5 and sends `POLL`.

**Opaque services** (e.g. a Shiny Gen app relay, chat, cloud saves): `SERVICE
id, payload`; the gateway routes by id. Same limits and policy.

## 7. FPGA <-> ESP32 transport

### Choice

| | UART (system monitor packets) | QSPI slave (`qspi_slave.v`) |
|---|---|---|
| Direction | both | ESP32 -> FPGA only (MISO is an input; the FPGA never drives it) |
| Speed | 115200: ~11 KB/s each way | 40 MHz quad: ~10-20 MB/s |
| Existing plumbing | packet framing + CRC both sides, a free RX address and TX channel | writes PSRAM through `mm_burst_write` (OSD/menu); the address's top bits are free |
| Cost to add | a sniffer on the RX byte stream + one TX channel; no pins | a decode on `qAddress[31]` + a QSPI-clock -> gClk FIFO into the RX BSRAM, and gating `mm_burst_write` |

**v1 uses the UART for everything.** It is the only FPGA -> ESP32 path (requests
must travel that way anyway), it needs no new pins or clocks, and at 11 KB/s a
4 KiB response takes ~0.37 s (measured in the C model: 370 ms request to
response for a full 4 KiB GET), fine for leaderboards, text and levels.
**QSPI is the v2 fast path for responses** (ESP32 -> RX buffer): see "Later" in
section 9. A higher UART baud rate (the ESP32 UART does 2-5 Mbaud; the FPGA
`UART2` divider is a parameter) is the cheaper v1.1 speed-up for both
directions.

### Packets

Same framing as everything else on that UART: `[0x8F, addr, len, payload..., CRC-8 J1850]`
(poly 0x1D, init 0xFF, over header, address, length and payload). Payloads
here may be up to 255 bytes.

FPGA -> ESP32, **address 0x0B** (system monitor TX channel 11), payload
`[type, id, a lo, a hi, ...]`:

| type | name | a | follows | when |
|---|---|---|---|---|
| 1 | COMMIT | request length | - | game SENT request `id` |
| 2 | TXDATA | offset | up to 128 bytes (32 while the link cable is in use) | streamed after COMMIT, and again on TXREAD |
| 3 | ABORT | - | - | game ABORT, lock, GB reset, service lost |
| 4 | RXACK | - | - | game RX_ACKed |
| 5 | POSTED | length | - | RXPOST accepted: the game sees RX_READY |
| 6 | RXNAK | bytes held | - | RXDATA out of order / RXPOST too early: resend from `a` |
| 7 | STATE | flags (bit0 unlocked, 1 active, 2 posted, 3 streaming) + NW_VER << 8 | `act_len u16, rx_have u16` | on unlock/lock, every CONFIG, STATUS, stale packets |

ESP32 -> FPGA, **address 0x11**, payload `[type, ...]`:

| type | name | payload | effect |
|---|---|---|---|
| 1 | CONFIG | `[1, flags]` bit0 SVC, 1 ONLINE, 2 NOTIFY, 3 AWAKE | STAT bits; keepalive (send every 1 s; the FPGA drops SVC after 4 s of silence); AWAKE = no wake preamble needed |
| 2 | RXDATA | `[2, id, off u16, data <= 240]` | written to RX at `off` if `off` = bytes held so far |
| 3 | RXPOST | `[3, id, len u16]` | response complete: game sees RX_READY with length `len` |
| 4 | TXREAD | `[4, id, off u16, cnt u16]` | re-stream TX[off, off+cnt) (clipped to the request) |
| 5 | STATUS | `[5]` | FPGA answers STATE |

### Reliability

- Corrupted packets fail the CRC and vanish. Every loss is recovered by the
  sender of the next step: a lost COMMIT/TXDATA leaves a gap the ESP32 sees
  (`TXREAD` the rest, also after 150 ms without progress); a lost RXDATA makes the
  next one out of order (`RXNAK(have)`, the ESP32 resends from there); a lost
  RXPOST / POSTED is caught by a 300 ms timer (`STATUS` -> STATE says whether it
  was posted and how much arrived).
- The FPGA NAKs every out-of-order chunk; the ESP32 resends once per NAK point
  (250 ms debounce) so a burst of NAKs does not multiply traffic.
- Request ids (8 bit, never reset by a GB reset) tag every packet; anything for
  a stale id is ignored and answered with STATE.
- An ESP32 that reboots mid-request learns the active request from STATE
  (`act_len`) and re-fetches it with TXREAD (C model: tested).
- 5% packet loss each way in the C model: 40/40 requests byte-exact.

### Clock-domain crossing (inside `net_window.v`)

- Two dual-clock BSRAMs: TX (written on hClk by the CPU, read on gClk for
  TXDATA) and RX (written on gClk from the UART, read on hClk by the CPU).
- **Buffer ownership** passes with toggle handshakes, so the two ports never
  touch the same buffer at once: TX belongs to the game until SEND (commit
  toggle), then to the gClk side until the response is posted or the request
  aborted; RX belongs to the gClk side from COMMIT until RXPOST (post toggle),
  then to the game until its next SEND / RX_ACK / ABORT / lock.
- Each toggle's payload (id, length) is written in the same clock as the toggle
  and held until that toggle flips again, which is always many destination clocks
  later (a CPU instruction or a UART packet). The receiver compares the 3-flop
  synchronised toggle against a local "seen" copy, so a reset on one side can
  never fake an edge (toggles are never reset).
- A post is applied only between two data-port reads, so the byte a read
  returns and the pointer step at its end always agree (tested: a game polling
  NW_DATA while the response lands reads 0xFF until ready, then bytes 0..63 with
  none skipped).
- SVC/ONLINE/NOTIFY are levels, synchronised with 2 flops.

### Power

`STATE(unlocked)` on unlock is the ESP32's cue that a network game is running:
it should go to (at least) the "low" power level and send CONFIG, and stay awake
while the window is unlocked; on lock it may drop back to the CWL rules
(`PROTOCOL.md`, Power). While CONFIG says AWAKE the FPGA skips the 20-byte wake
preamble before window packets; without it every packet carries the preamble,
as link events do.

## 8. Files and results

| File | What |
|---|---|
| `fpga/esp32t/src/rtl/BSP/net_window.v` | the block (registers, CDC, UART sniffer, TX channel engine) |
| `fpga/esp32t/src/rtl/BSP/net_window_dpram.v` | dual-clock simple dual-port RAM (BSRAM) |
| `fpga/esp32t/sim_cwl/tb_net_window.v` | RTL bench: T80-like CPU M-cycles (normal + double speed, gb.v write strobe), real `uart_packet_wrapper_tx`/`_rx`, UART2 BUSY model, behavioural ESP32 |
| `fpga/esp32t/sim_cwl/tb_nw_sysmon.sv` | the window through the *patched* `system_monitor` at UART byte level |
| `fpga/esp32t/open_build/patches/net_window_integration.patch` | the hookup (not applied) |
| `tools/nw/nw_proto.h` | constants for all C users (ESP32, tests, GBDK) |
| `tools/nw/nw_fpga_model.[ch]` | packet-level C model of the block (also the emulator hook) |
| `tools/nw/nw_esp.[ch]` | ESP32 service reference: transport, policy, rate limit, backend interface |
| `tools/nw/nw_sim.[ch]`, `nw_test.c` | UART model with loss + mock gateway; 29 checks |
| `tools/nw/nw_sameboy.c` | headless SameBoy with the window attached |
| `tools/nw/gb/nwlib.[ch]`, `gb/nwtest.c` | GBDK library and test ROM (`gb/nwtest.gb`) |

Results (2026-10-09):

- `tb_net_window`: 69 checks pass at gClk 8.37 MHz (asynchronous to hClk),
  15.97 MHz and 5.96 MHz. Covers locked/stock behaviour, key, NOSVC, 300-byte and
  2 KiB requests (128- and 32-byte chunks), back-to-back data-port writes and
  reads (normal and double speed), CRC-corrupted RXDATA -> RXNAK -> repair,
  early RXPOST, TXREAD repair and clipping, TX overrun at 2048, RX overrun past
  4096, underrun, NOT_READY, ABORT with a stale response, polling the data port
  while the post lands, lock and GB reset aborts, foreign UART packets with 0x8F
  inside, service watchdog. Every FPGA->ESP32 packet CRC-good, no UART byte
  dropped.
- `tb_nw_sysmon`: the patched `system_monitor` carries window packets on
  address 0x0B with a link event interleaved mid-stream, wake preamble only
  while the ESP32 is not AWAKE, RX through the shared UART path.
- yosys `synth_gowin -family gw5a`: ~860 LUTs, ~480 FFs, 3 BSRAM (the cwl1
  Gowin build uses 44 of 56 BSRAM).
- `nw_test`: 29 checks (detection, session, policy, 1500-byte POST echo, 10000-byte
  blob via BLOB_READ, leaderboard, update check, NOTIFY/POLL, rate limit, 5%
  loss both ways 40/40, abort, lock, ESP32 reboot mid-request, service off,
  offline, ESP32 hang -> SVC_LOST).
- `nwtest.gb` in `nw_sameboy`: detects the window, INFO, IDENTIFY, GET, a
  1000-byte echo read within the same frame, leaderboard; with `--stock` it
  reports "NO NETWORK WINDOW". Screenshots `tools/nw/nwtest.png`,
  `tools/nw/nwtest_stock.png`.

Run them:

```sh
cd fpga/esp32t/sim_cwl
iverilog -g2012 -o tb_net_window tb_net_window.v ../src/rtl/BSP/net_window.v ../src/rtl/BSP/net_window_dpram.v \
    ../src/rtl/BSP/uart_packet_wrapper_tx.sv ../src/rtl/BSP/uart_packet_wrapper_rx.sv && vvp tb_net_window   # ~2 min
make -C tools/nw test          # C reference
make -C tools/nw rom-test      # GBDK ROM in SameBoy (needs third_party/SameBoy built)
```

## 9. Integration steps (done 2026-10-09 evening, see section 10)

### FPGA (after the CWL agent's current edits land)

1. `git apply esp32t/open_build/patches/net_window_integration.patch` (checked
   with `git apply --check` against fpga HEAD 7a246ce (18.17) and against the
   CWL agent's uncommitted working tree on 2026-10-09). It:
   - `gb.v`: exports the CPU bus (`nw_cpu_addr/do/rd_n`, `nw_cpu_wr_stb = ce_cpu & ~cpu_wr_n_edge`,
     the same strobe the I/O registers use) and adds `nw_sel ? nw_do :` as the
     last entry of the `cpu_di` mux before `8'hff`;
   - `emu_system_top.v`: passes those six signals through;
   - `top.v`: instantiates `net_window` (hClk side reset = `emulator_was_reset`,
     gClk side reset = `~lock_o`, UART RX bytes = `uart_rx_data[7:0]`/`uart_rx_val`,
     `g_link_busy = link_g_net_en`);
   - `system_monitor.sv`: `NUM_CH` 11 -> 12, channel 11 = window packets
     (request-once like channel 10, `tx_byteCount = nw_tx_len`, payload byte by
     `tx_bytepos`), `stayAwake |= nw_esp_awake`.
2. Bump the version minor in `system_monitor.sv` to the next free number (the
   ESP32 uses it to know the window exists). Left out of the patch because the
   CWL agent is changing that line.
3. Add `net_window.v` and `net_window_dpram.v` to the Gowin project file list
   (and `open_build/build_open.sh`).
4. Build. Watch timing on the `cpu_di` mux (one more term) and that the RAMs map
   to BSRAM (yosys does: DPX9B + 2 DPB).
5. Run `tb_nw_sysmon` against the real file (no `SYSMON` override) and the
   existing `tb_sysmon_link` / `tb_link_net` (the link channel must be unchanged).

### ESP32 (`mcu/`)

1. `main/fpga_rx.c`: payloads are capped at `kSysMgmtConsts_MsgProtoV2Len = 10`
   (longer packets are rejected as errors). Raise the cap to 255 for address
   0x0B only (and size `DecodeBuffer` / `RxMsg_t.Payload` accordingly), and
   dispatch address 0x0B to `nw_esp_on_packet()`.
2. Add a component with `tools/nw/nw_esp.c` + `nw_proto.h`; `send()` = an FPGA
   TX packet to address 0x11 (any length up to 255). Call `nw_esp_tick()` every
   few ms from the CWL task; guard with the CWL mutex.
3. Backend: an HTTPS client task (esp_http_client, TLS with the gateway's CA
   pinned) that maps calls to `https://<gateway>/gbnet/v1/games/<game_id hex>/...`
   with `Authorization: Device <token>` from NVS, streams at most 4086 body bytes
   per answer and keeps a byte-range handle for `BLOB_READ` (HTTP Range).
   Completion -> `nw_esp_complete()`.
4. OSD: SYSTEM > NETWORK on/off (NVS), shown next to WI-FI LINK.
5. Power manager: treat `STATE(unlocked)` as link use (stay at least "low"
   while unlocked), send CONFIG with AWAKE only while the radio and MCU are
   awake.
6. Only send CONFIG when the FPGA version has the window (older FPGAs ignore
   address 0x11 anyway, so this is a nicety).

### Gateway (Shiny Gen backend)

`/gbnet/v1/games/<id>/...` routes: static content per game, leaderboards,
update manifest (`UPDATE_CHECK`), notifications (`POLL`), services. Per-game
allow-lists and quotas; device tokens issued at Wi-Fi setup (`cwl wifi`).

### Emulator (SameBoy / `tools/cwl_peer`)

No SameBoy change is needed: its `GB_set_read_memory_callback` can override
the value of any read and `GB_set_write_memory_callback` sees every write.
`tools/nw/nw_sameboy.c` shows the whole hook. For `cwl_peer.c` (owned by the CWL
agent, so not touched here):
- in `on_read`: `if (addr >= 0xFF58 && addr <= 0xFF5F) { uint8_t v; return nw_fpga_read(&nw, addr, &v) ? v : 0xFF; }`;
- in `on_write`: `nw_fpga_write(&nw, addr, v);` before the existing SB/SC handling;
- each 1 ms emulation slice: exchange packets between `nw_fpga_to_esp` /
  `nw_esp_on_packet` and the `send` queue / `nw_fpga_from_esp` (see
  `nw_sim.c:step_ms`), then `nw_esp_tick`;
- a backend that does real HTTP (libcurl) or the mock;
- link `nw_fpga_model.c nw_esp.c` (+ backend) in its Makefile;
- never peek NW_DATA with `GB_safe_read_memory` (it also calls the read
  callback, and a DATA read steps the pointer); SameBoy logs "Wrote .. to ff58
  (HW Register)" for each window write, so install a log callback.

The same model can back the Shiny Gen app's own emulator, so a network game
behaves the same in the app and on the Chromatic.

### Later

- **QSPI fast path for responses:** decode `qAddress[31] = 1` as "window RX at
  offset `qAddress[11:0]`", gate those writes away from `mm_burst_write` (PSRAM),
  and feed `qData` through a small async FIFO into the RX BSRAM write port; the
  ESP32 then sends RXPOST over the UART as now. Responses at MB/s.
- **Faster UART** (both directions) as the simpler first step.
- Optional Joypad-IRQ-on-RX_READY bit; bigger buffers if BSRAM allows (12 blocks
  free today).

## 10. Integration (2026-10-09 evening) and hardware results

**FPGA 18.21** (fpga `cwl1` 9136eb7): the integration patch applied cleanly on
18.20; `net_window.v` / `net_window_dpram.v` in `evt1_x2.gprj` (the open build
reads the same list); version minor 21; `tb_sysmon_link` ties the new
system-monitor ports off. Sims: tb_link_net 76 ok, tb_sysmon_link all passed,
tb_net_window 69/69, tb_nw_sysmon PASS against the real `system_monitor.sv`.
Gowin (`GOWIN_PLACE_OPTION=2`): `build/evt1_x2_nwin.fs` (sha256 e3aaa3f0ef3db6e4...),
0 setup / 0 hold violations, no negative recovery/removal slack, BSRAM 47/56,
logic 76%.

**ESP32 0.13.15** (mcu e0beac7): `components/nw` = `nw_esp.c/.h` + `nw_proto.h`
(byte-identical to `tools/nw`) and `nw_dev.c` (service task, HTTP backend task,
console `nw`, OSD SYSTEM > NETWORK). `fpga_rx.c` accepts 255-byte payloads on
address 0x0B only. Wi-Fi stays owned by the CWL task: its session now runs when
the link OR the network service is on; an unlocked window keeps at least modem
sleep and the MCU awake (CONFIG AWAKE only then); window activity counts as
link use. Gateway base URL and device token: NVS `nw` (`nw url <base>`,
`nw token <t>`); `nw http <path> [body]` calls the gateway from the console.

Gateway routes the ESP32 uses (all below the base URL, binary bodies,
`Authorization: Device <token>` when set, `X-Game-Version`):

| op | HTTP |
|---|---|
| GET / POST path | `GET`/`POST games/<id>/content/<path>` (bigger than 4086 bytes: handle, `BLOB_READ` = `Range`) |
| SERVICE n | `POST games/<id>/service/<n>` |
| UPDATE_CHECK | `GET games/<id>/update?version=N` -> `[avail u8, ver u16, size u32]`; image `games/<id>/update/rom` (Range) |
| POLL | `GET games/<id>/poll` |
| LB_SUBMIT b | `POST games/<id>/lb/<b>` body `score u32, name[8]` -> `rank u16` |
| LB_TOP b | `GET games/<id>/lb/<b>?start=&count=` |

HTTP 200/206 OK, 400 BAD_REQUEST, 401/403 DENIED, 404/416 NOT_FOUND, 413
TOO_LARGE, 429 RATE_LIMITED, 501 UNSUPPORTED, other SERVER_ERROR, no connection
OFFLINE. `X-Total-Length` or `Content-Range` gives the total size.

**Mock gateway:** `tools/nw/mock_gateway.py` (port 8790, all routes above,
JSON request log). LAN-facing, so start it from Terminal:
`open -a Terminal run/gateway.command` (log `run/gateway.log`), then on the
device `nw url http://192.0.2.31:8790/gbnet/v1`.

**Boot-ROM self-test (no ROM on the SD needed):** a TEST-ONLY bitstream whose
CGB boot ROM runs `tools/nw/bootrom/nwtest_boot.inc` before booting the cart:
reads FF58-FF5F locked, writes a wrong key, unlocks, waits for SVC|ONLINE,
IDENTIFY ("BOOTTEST-NWIN-01"), GET `t` from the gateway, reads 32 response
bytes back through NW_DATA, POSTs them as `r` together with ID/VER/STAT and the
locked readings, locks, then boots the cartridge normally.
`tools/nw/bootrom/make_boottest.sh` reassembles the stock boot ROM byte-identical
first (rgbasm 1.0.4), then builds the test one; swap
`cgb_boot_nwtest.mif.vmem` in for the build only (`build/evt1_x2_nwin_boottest2.fs`,
timing clean). Never flash it. In SameBoy:
`./nw_sameboy ../linktest/linktest.gb --boot bootrom/nwtest_sameboy.bin`.

Results on the owner's Chromatic (all against the mock gateway over home Wi-Fi):

- Boot self-test 8/8 runs (FPGA loads + GB resets; 4 with the first test ROM,
  4 with the second, which adds the locked readings): every report
  `01 00 00 00 26 00 26 00 00 00 "SHINY GEN NETWORK WIND" 4e 10 1a [ff ff ff ff ff ff ff ff ff]`
  = response header OK + body read through the CPU bus, ID 0x4E, VER 0x10,
  STAT 0x1A (RX_READY, SVC, ONLINE), FF58-FF5F locked = 0xFF x 8, FF58 after the
  wrong key = 0xFF. Identical to SameBoy + C model. GET->POST ~110 ms with Wi-Fi up.
- From dormant (Wi-Fi off, MCU light-sleeping between events): GB reset -> the
  unlock wakes the ESP32 -> radio on (static rejoin) -> GET at 2.1 s, POST at 4.5 s.
- Idle with the service on: dormant, light sleep 115 s of 180 s (keepalive does
  not keep it awake); the game after the test boots normally (Gold/Silver intro,
  linktest).
- Link regression on the production 18.21 bitstream: linktest Chromatic slave
  1592 bytes 0 errors 0 no-peer 29/s, Chromatic master 1216 bytes 0 errors
  0 no-peer 41/s; Pokemon Silver (Chromatic) <-> Gold (Mac peer) trade
  completed (shots/nw_trade_completed.png). FPGA RX framing with window STATE
  packets interleaved: 5306 link events + 359 window packets, crc_err 0, len_err 0.
- OSD SYSTEM > NETWORK shows ON/OFF + status + request count; the toggle flips
  NVS `nw/enabled` (shots/osd3.png, osd4.png).
- Not run on hardware: a real network game ROM (`gb/nwtest.gb` is not on the
  EZ-Flash SD); leaderboard / blob / update ops are covered by `nw_test` and the
  mock gateway, not yet by a ROM on the device.
