/* sd_card.c: lane sdcard1: the microSD card itself. The ESP32's SDMMC host, slot 1, 4 bits (IO_MUX
 * pins 14 CLK, 15 CMD, 2 D0, 4 D1, 12 D2, 13 D3; the board pulls every line up), 20 MHz (writes at 40 MHz
 * failed CRC checks on the bench). FatFs (components/fatfs: the IDF's with exFAT on, 512-byte sectors, one volume, files share
 * the volume's window). Everything is heap and exists only while a card is mounted: the card record,
 * the FATFS object (with its 512-byte window, DMA-capable), the host driver's queue.
 * No card-detect pin: a mounted card is asked (CMD13) before it is used (Sd_Present); a gone card is
 * unmounted. All of it under one recursive lock (any task: the OSD's, the RAM cart's, the HTTP task).
 *
 * lane sdfix2: the card's DAT0 is GPIO2, and on the Chromatic GPIO2 follows the boot-mode line (the FPGA's ESP32_IO0 output,
 * which also drives GPIO0): the FPGA's USB serial bridge (ModRetro's logic, top.v: IO0 = (DTR, RTS) == 0) pulls it low
 * whenever the computer on the USB port asserts DTR, as a terminal or pyserial does when it opens the port. With DAT0 held
 * low a card transfer reads the low line as a start bit and fails, and the ESP32's SDMMC host is left with its data state
 * machine busy: every later command waited 1 s for a start that never came (0x107), the card looked gone, and pages that
 * read the card hung for minutes; nothing reset the host, so it stayed that way until a restart. The card itself is fine.
 * Now: no command starts while DAT0 stays low with nothing running (600 ms, longer than any card busy; then every command fails
 * at once until DAT0 is high again: bus_wait_free, Sd_BusHeld), and a host left wedged by a failed command is reset and the
 * card set up again (CMD0 ...) before the next command, with the volume kept mounted (Sd_BusRecover).
 *
 * lane sdfix3 (Unit 2's bench, agents/sdfix3, 2026-11-16): the write fault. (1) With the Wi-Fi radio on, what the ESP32 sends
 * the card arrives damaged and the card refuses it (CRC; it keeps its old data): 4-bit writes in modem sleep 0 of 200 taken,
 * 1-bit 5 MHz 82-99%, 1-bit 2 MHz 99-100% (radio scanning: 2 MHz 90-97%, 400 kHz 600 of 600), Wi-Fi off 200 of 200;
 * reads are never hurt (Unit 1, its own card: every write taken, 4 bits 20 MHz, same radio state). A refused write is now sent
 * again at 400 kHz, whole then sector by sector (sd_bus.c), and after a card's first refusal writes go 1 bit wide at 2 MHz
 * until a restart (bus_mode, _WSafe); reads stay 4 bits 20 MHz. (2) A write cut short (the host's
 * timeout) left the host's data state machine running with THIS ESP32's DAT0 pad driving low, and any drive on GPIO2 pulls
 * GPIO0 (the boot line) low too: the sdfix2 guard read that as the USB port's DTR and refused every command, the host reset
 * included, until an unmount and a mount. Now (bus_check): DAT0 low with nothing running is waited out with the clock running
 * (a card finishing a write), then this ESP32's own pad is let go; still low with GPIO0 low = DTR (nothing sent); still low
 * with GPIO0 high = the card (behind its level shifter) holds it: the host is reset with its clock running (the card let go
 * at once on the bench), then the card set up again (CMD0). A card holding DAT0 can pull the boot line low as well (bench: after
 * DTR cut a write, GPIO0 stayed low with the port shut, and the next reset stopped in the ROM's download mode), so the clock is
 * tried when GPIO0 is low too (a running clock with no command does nothing to the port's hold). (3) Before any esp_restart
 * the card is made to let go of DAT0 (clock, CMD12, CMD0), the host stopped and the pad let go. */
#ifndef TRK
#define TRK(s) (s)   // jpmenu1: marks an id of the string table (components/l10n); the page that draws the text translates it
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/sdmmc_host.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "sd_bus.h"
#include "hal/sdmmc_ll.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include "ff.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "sd.h"
#include "sd_core.h"
#include "sd_protocol_defs.h"
#include "soc/gpio_reg.h"
#include "soc/io_mux_reg.h"
#include "soc/gpio_periph.h"
#include "soc/soc.h"

static void sd_shutdown(void);
static SemaphoreHandle_t _Mtx;
static SemaphoreHandle_t _BusMtx;          /* lane sdfix2: every card command and a bus reset, one at a time (innermost: nothing taken inside) */
static sdmmc_card_t *_Card;
static FATFS *_Fs;
static int _HostOn;
static volatile int _St = kSdSt_None;
static uint32_t _TotalMb, _FreeMb, _Gen;
static uint8_t _Exfat;
static uint8_t _Off;                    /* bench (`sd off`): the unit behaves as if it had no card (RAM only) */
void Sd_BenchOff(int off) { _Off = (uint8_t)(off != 0); if (_Off) Sd_Unmount(); }

void Sd_Lock(void) { if (_Mtx) (void)xSemaphoreTakeRecursive(_Mtx, portMAX_DELAY); }
int Sd_TryLock(uint32_t ms) { return _Mtx && xSemaphoreTakeRecursive(_Mtx, pdMS_TO_TICKS(ms)) == pdTRUE; }
void Sd_Unlock(void) { if (_Mtx) (void)xSemaphoreGiveRecursive(_Mtx); }
void Sd_CardInit(void)
{
    if (!_Mtx) _Mtx = xSemaphoreCreateRecursiveMutex();
    if (!_BusMtx) _BusMtx = xSemaphoreCreateRecursiveMutex();
    PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[0]);      /* lane sdfix2: GPIO0 read (Sd_BusHeld, the log); its function, pulls and output untouched */
    static uint8_t reg;
    if (!reg) { reg = 1; (void)esp_register_shutdown_handler(sd_shutdown); }   /* lane sdfix3 */
}

int Sd_State(void) { return _St; }
int Sd_Mounted(void) { return _St == kSdSt_Ready || _St == kSdSt_ReadOnly; }
int Sd_Writable(void) { return _St == kSdSt_Ready; }
uint32_t Sd_Generation(void) { return _Gen; }
int Sd_IsExfat(void) { return _Exfat; }
void Sd_Space(uint32_t *total_mb, uint32_t *free_mb)
{
    if (total_mb) *total_mb = _TotalMb;
    if (free_mb) *free_mb = _FreeMb;
}
uint32_t Sd_CardMb(void) { return _Card ? (uint32_t)((uint64_t)_Card->csd.capacity * _Card->csd.sector_size / 1048576u) : 0; }

/* ---- lane sdfix2 + sdfix3: the bus guard and its recovery */
static volatile uint8_t _NeedReset, _InRecover, _InInit, _Held, _PadFree;
static volatile uint32_t _HeldRefused, _Resets, _ResetFails, _HeldTimes, _OwnPad, _CardHeld, _CardFreed, _Switches, _WRetries, _WSplits, _WFails;
static int64_t _TriedAt;
static sdbus_mode_t _RMode = { SDBUS_READ_WIDTH, SDBUS_READ_KHZ }, _WMode = { SDBUS_READ_WIDTH, SDBUS_READ_KHZ }, _Now;
static uint8_t _WSafe;                     /* lane sdfix3: the card refused a write: writes 1 bit wide at 2 MHz until the next restart */
static int dat0_high(void) { return (REG_READ(GPIO_IN_REG) & BIT(2)) != 0; }
static int io0_high(void) { return (REG_READ(GPIO_IN_REG) & BIT(0)) != 0; }
static int wait_dat0(int ms)
{
    const int64_t until = esp_timer_get_time() + (int64_t)ms * 1000;
    while (!dat0_high() && esp_timer_get_time() < until) vTaskDelay(1);
    return dat0_high();
}
/* this ESP32's DAT0 pad let go (a plain input with its pull-up): the pins are the host's again at the next set-up */
static void pad_release(void) { gpio_reset_pin(GPIO_NUM_2); _PadFree = 1; _NeedReset = 1; esp_rom_delay_us(100); }
/* the host up with its card clock running and nothing else (what a card holding DAT0 needs to end it) */
static void host_clock_on(void)
{
    if (_HostOn) { (void)sdmmc_host_deinit(); _HostOn = 0; }
    if (sdmmc_host_init() != ESP_OK) return;
    _HostOn = 1;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.flags = 0;
    if (sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot) != ESP_OK) { (void)sdmmc_host_deinit(); _HostOn = 0; return; }
    _PadFree = 0;
    (void)sdmmc_host_set_cclk_always_on(SDMMC_HOST_SLOT_1, true);
    _NeedReset = 1;
}
/* DAT0 low with no command running (sd_bus.h kSdBus_*): a card finishing a write, this ESP32's own pad left driving by a cut
   transfer, the USB port's DTR (the FPGA holds the boot line, GPIO0, and DAT0 with it), or the card holding it. Caller holds _BusMtx */
static int bus_check(void)
{
    if (dat0_high()) {
        if (_Held) { _Held = 0; printf("sd: the card's DAT0 is free again\n"); }
        return kSdBus_Free;
    }
    const int64_t now = esp_timer_get_time();
    if (_PadFree && _TriedAt && now - _TriedAt < 2000000)            /* (looked at less than 2 s ago: the same answer, no wait) */
        return io0_high() ? kSdBus_Card : kSdBus_Dtr;
    /* a card finishing a write: up to 250 ms with the clock running (a healthy host only: on a host a cut transfer left with its
       data state machine running, each clock change waits ~1 s for nothing; that one is reset below) */
    if (_HostOn && !_PadFree && !_NeedReset && !(SDMMC_LL_GET_HW(0)->status.val & BIT(10))) {
        (void)sdmmc_host_set_cclk_always_on(SDMMC_HOST_SLOT_1, true);
        const int up = wait_dat0(250);
        (void)sdmmc_host_set_cclk_always_on(SDMMC_HOST_SLOT_1, false);
        if (up) return kSdBus_Free;
    }
    pad_release();
    if (dat0_high()) {
        _OwnPad++;
        printf("sd: the card's DAT0 was held low by this unit's own card host (a transfer cut short): let go, the card is set up again\n");
        return kSdBus_Free;
    }
    /* still low: the card (it may pull the boot line too) or the USB port's DTR. A running card clock ends a card's hold and
       does nothing to the port's (no command is sent: a transfer with DAT0 held is what wedged the host): tried, at most every 2 s */
    const int g0 = io0_high();
    _TriedAt = esp_timer_get_time();
    host_clock_on();
    const int up = wait_dat0(g0 ? 1000 : 300);
    if (_HostOn) (void)sdmmc_host_set_cclk_always_on(SDMMC_HOST_SLOT_1, false);
    if (up) {
        const long long ms = (long long)(esp_timer_get_time() - _TriedAt) / 1000;
        _CardHeld++; _CardFreed++; _TriedAt = 0;
        if (_Held) _Held = 0;
        printf("sd: DAT0 was low (the card or its level shifter; the boot line %s); with the card clock running it rose in %lld ms: set up again\n", g0 ? "high" : "low too", ms);
        return kSdBus_Free;
    }
    pad_release();                                                   /* (the pad let go again for the wait) */
    if (sdbus_classify(0, io0_high()) == kSdBus_Dtr) {
        if (!_Held) { _Held = 1; _HeldTimes++; printf("sd: the card's DAT0 and the boot line are held low (the USB port's DTR): no card command until they are free\n"); }
        return kSdBus_Dtr;
    }
    _CardHeld++;
    printf("sd: the card still holds DAT0 low after 1 s of card clock: it is reset (CMD0) and set up again\n");
    return kSdBus_Card;
}

/* the card cannot be reached now: DAT0 held by the USB port's DTR (a card holding DAT0 is not: its reset is tried) */
int Sd_BusHeld(void)
{
    if (dat0_high()) { if (_Held) _Held = 0; return 0; }
    if (!_BusMtx) return 1;
    if (xSemaphoreTakeRecursive(_BusMtx, 0) != pdTRUE) return 0;   /* (a command runs: it sees the line itself) */
    const int k = bus_check();
    xSemaphoreGiveRecursive(_BusMtx);
    return k == kSdBus_Dtr;
}
static void host_off(void);
static esp_err_t card_up(sdmmc_card_t *card);
int Sd_BusRecover(const char *why)
{
    if (!_BusMtx || !_Card || _InRecover) return -1;
    (void)xSemaphoreTakeRecursive(_BusMtx, portMAX_DELAY);
    if (bus_check() == kSdBus_Dtr) { _NeedReset = 1; xSemaphoreGiveRecursive(_BusMtx); return -2; }
    _InRecover = 1;
    const int64_t t0 = esp_timer_get_time();
    if (_HostOn) { (void)sdmmc_host_deinit(); _HostOn = 0; }
    const esp_err_t e = card_up(_Card);
    _InRecover = 0;
    if (e == ESP_OK) _NeedReset = 0;
    xSemaphoreGiveRecursive(_BusMtx);
    if (e == ESP_OK) { _Resets++; printf("sd: the card's bus was reset and the card set up again (%s) in %lld ms\n", why, (long long)(esp_timer_get_time() - t0) / 1000); return 0; }
    _ResetFails++;
    printf("sd: the card's bus reset (%s) failed: 0x%x\n", why, e);
    return -1;
}
/* lane sdfix3: the bus as a data command wants it (sd_bus.h: reads 4 bits at 20 MHz; writes the same until the card refuses one, then 1 bit at 2 MHz). Caller holds _BusMtx */
static esp_err_t bus_mode(const sdbus_mode_t *m)
{
    esp_err_t e = ESP_OK;
    if (m->width != _Now.width) {
        sdmmc_command_t a = { .opcode = MMC_APP_CMD, .arg = MMC_ARG_RCA(_Card->rca), .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = 100 };
        e = sdmmc_host_do_transaction(SDMMC_HOST_SLOT_1, &a);
        if (e == ESP_OK) e = a.error;
        if (e == ESP_OK) {
            sdmmc_command_t w = { .opcode = SD_APP_SET_BUS_WIDTH, .arg = m->width == 4 ? 2 : 0, .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = 100 };
            e = sdmmc_host_do_transaction(SDMMC_HOST_SLOT_1, &w);
            if (e == ESP_OK) e = w.error;
        }
        if (e == ESP_OK) e = sdmmc_host_set_bus_width(SDMMC_HOST_SLOT_1, m->width);
        if (e != ESP_OK) return e;
        _Now.width = m->width;
        _Switches++;
    }
    if (m->khz != _Now.khz) {
        e = sdmmc_host_set_card_clk(SDMMC_HOST_SLOT_1, m->khz);
        if (e != ESP_OK) return e;
        sdmmc_ll_set_data_timeout(SDMMC_LL_GET_HW(0), sdbus_data_timeout_clocks(m->khz));
        _Now.khz = m->khz;
    }
    return ESP_OK;
}
/* every command the IDF sends the card goes through here (the card's host.do_transaction) */
static esp_err_t bus_transaction(int slot, sdmmc_command_t *c)
{
    (void)xSemaphoreTakeRecursive(_BusMtx, portMAX_DELAY);
    if (!_InInit && !_InRecover) {
        const int k = bus_check();
        if (k == kSdBus_Dtr) {                /* (nothing sent: a transfer now would wedge the host) */
            _HeldRefused++;
            xSemaphoreGiveRecursive(_BusMtx);
            c->error = ESP_ERR_INVALID_STATE;
            return ESP_ERR_INVALID_STATE;
        }
        if (k == kSdBus_Card) _NeedReset = 1;  /* (the set-up's CMD0 may end it) */
    }
    if ((_NeedReset || !_HostOn) && !_InRecover && !_InInit) {
        const int r = Sd_BusRecover(_NeedReset ? "after a failed command" : "the host was off");
        if (r != 0) { xSemaphoreGiveRecursive(_BusMtx); c->error = ESP_ERR_INVALID_STATE; return ESP_ERR_INVALID_STATE; }
    }
    if (!_HostOn) { xSemaphoreGiveRecursive(_BusMtx); c->error = ESP_ERR_INVALID_STATE; return ESP_ERR_INVALID_STATE; }
    if (c->data && !_InInit && !_InRecover && _Card) {
        const int d = sdbus_data_dir(c->opcode);
        if (d >= 0) {
            const esp_err_t me = bus_mode(d ? &_WMode : &_RMode);
            if (me != ESP_OK) { _NeedReset = 1; xSemaphoreGiveRecursive(_BusMtx); c->error = me; return me; }
            const uint32_t tmo = sdbus_cmd_timeout_ms(c->datalen, _Now.width, _Now.khz);
            if (c->timeout_ms == 0 || c->timeout_ms > tmo) c->timeout_ms = tmo;
        }
    }
    const esp_err_t e = sdmmc_host_do_transaction(slot, c);
    /* a failed transfer, or a command that timed out, can leave the host's data state machine busy for good (the IDF
       never resets it): reset before the next command. (Not during a card's set-up, where some commands fail by design.) */
    if ((e != ESP_OK || c->error != ESP_OK) && !_InInit && !_InRecover && (c->data || e == ESP_ERR_TIMEOUT || c->error == ESP_ERR_TIMEOUT)) _NeedReset = 1;
    xSemaphoreGiveRecursive(_BusMtx);
    return e;
}
/* lane sdfix3: a write sent until the card takes it (sd_bus.c); FatFs's writes come here (diskio_sdmmc.c's weak hook) */
static uint32_t now_ms(void *ctx) { (void)ctx; return (uint32_t)(esp_timer_get_time() / 1000); }
static int try_write(void *ctx, const uint8_t *b, uint32_t lba, uint32_t n)
{
    const esp_err_t e = sdmmc_write_sectors((sdmmc_card_t *)ctx, b, lba, n);
    if (e == ESP_OK) return 0;
    if (e == ESP_ERR_INVALID_STATE && _Held) return SDBUS_REFUSED;
    _NeedReset = 1;                                   /* the next try on a fresh host, the card reset and set up again */
    if (!_WSafe) {
        _WSafe = 1;
        printf("sd: the card refused a write at %u bits %lu kHz (0x%x): writes go %u bit%s wide at %lu kHz from now on (until a restart)\n", _WMode.width,
               (unsigned long)_WMode.khz, e, SDBUS_WRITE_WIDTH, SDBUS_WRITE_WIDTH == 1 ? "" : "s", (unsigned long)SDBUS_WRITE_KHZ);
        _WMode.width = SDBUS_WRITE_WIDTH;
    }
    if (_WMode.khz > SDBUS_RETRY_KHZ) _WMode.khz = SDBUS_RETRY_KHZ;   /* the tries left: slower still (put back at the end) */
    return -1;
}
esp_err_t ff_sdmmc_write_sectors(sdmmc_card_t *card, const void *buf, size_t lba, size_t n)
{
    const sdbus_write_ops_t o = { try_write, now_ms, card };
    sdbus_write_stats_t st = { 0 };
    const int64_t t0 = esp_timer_get_time();
    const uint32_t khz = _WMode.khz;
    const int r = sdbus_write_robust(&o, buf, (uint32_t)lba, (uint32_t)n, 512, &st);
    _WMode.khz = _WSafe ? (khz < SDBUS_WRITE_KHZ ? khz : SDBUS_WRITE_KHZ) : khz;
    if (st.refused_by_card) {
        _WRetries += st.refused_by_card; _WSplits += st.split;
        printf("sd: card write of %u sectors at %lu: %s after %lu refused (%lu tries%s) in %lld ms\n", (unsigned)n, (unsigned long)lba, r == 0 ? "taken" : "NOT taken",
               (unsigned long)st.refused_by_card, (unsigned long)st.tries, st.split ? ", sector by sector" : "", (long long)(esp_timer_get_time() - t0) / 1000);
    }
    if (r) _WFails++;
    return r == 0 ? ESP_OK : r == SDBUS_REFUSED ? ESP_ERR_INVALID_STATE : ESP_FAIL;
}
/* lane sdfix3: before any esp_restart (an update's; a crash's is the chip reset alone): the card made to let go of DAT0, the host
   stopped, this ESP32's DAT0 pad let go (either pulls the boot line: GPIO0 low at the restart is the ROM's download mode) */
static void sd_shutdown(void)
{
    const int got = _BusMtx && xSemaphoreTakeRecursive(_BusMtx, pdMS_TO_TICKS(1500)) == pdTRUE;
    /* a card holding DAT0 can pull the boot line low through the restart (bench: it did, the ROM waited for a download):
       the host reset with its clock running lets it go (a card finishing a write the same way) */
    if (got && !dat0_high()) {
        pad_release();
        if (!dat0_high()) { host_clock_on(); (void)wait_dat0(300); }
        if (!dat0_high() && _HostOn) {                      /* a card left receiving a cut write: CMD12, then CMD0 (idle: it lets go) */
            sdmmc_command_t st = { .opcode = MMC_STOP_TRANSMISSION, .flags = SCF_CMD_AC | SCF_RSP_R1B, .timeout_ms = 100 };
            (void)sdmmc_host_do_transaction(SDMMC_HOST_SLOT_1, &st);
            sdmmc_command_t go = { .opcode = MMC_GO_IDLE_STATE, .flags = SCF_CMD_BC | SCF_RSP_R0, .timeout_ms = 100 };
            (void)sdmmc_host_do_transaction(SDMMC_HOST_SLOT_1, &go);
            (void)wait_dat0(200);
        }
    }
    if (got && _HostOn) { (void)sdmmc_host_deinit(); _HostOn = 0; }
    gpio_reset_pin(GPIO_NUM_2);
    printf("sd: restart: the card's bus idle (DAT0 %d, GPIO0 %d)\n", dat0_high(), io0_high());
}
/* lane sdfix2: light sleep stops the SDMMC host's clock: never in the middle of a card job or command (the transfer it cut
   wedged the host like a held DAT0 does) */
int Sd_CardActive(void) { return (_Mtx && xSemaphoreGetMutexHolder(_Mtx) != NULL) || (_BusMtx && xSemaphoreGetMutexHolder(_BusMtx) != NULL); }
int Sd_SleepHold(void) { return !_BusMtx || xSemaphoreTakeRecursive(_BusMtx, 0) == pdTRUE; }
void Sd_SleepRelease(void) { if (_BusMtx) (void)xSemaphoreGiveRecursive(_BusMtx); }
/* bench (`sd wedge`, with the USB port's DTR raised): one read sent straight to the host, past the guard, the way a transfer
   that DAT0 was pulled under ends: the host's data state machine left busy (STATUS bit 10). The next command resets it. */
int Sd_BenchWedge(void)
{
    if (!_Card || !_HostOn) return -1;
    uint8_t *b = heap_caps_malloc(512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!b) return -1;
    (void)xSemaphoreTakeRecursive(_BusMtx, portMAX_DELAY);
    sdmmc_command_t c = { .opcode = MMC_READ_BLOCK_SINGLE, .arg = 0, .flags = SCF_CMD_ADTC | SCF_CMD_READ | SCF_RSP_R1, .blklen = 512, .data = b, .datalen = 512, .buflen = 512, .timeout_ms = 1000 };
    const esp_err_t e = sdmmc_host_do_transaction(SDMMC_HOST_SLOT_1, &c);
    const uint32_t st = SDMMC_LL_GET_HW(0)->status.val;
    if (e != ESP_OK || c.error != ESP_OK) _NeedReset = 1;
    xSemaphoreGiveRecursive(_BusMtx);
    heap_caps_free(b);
    printf("sd: wedge: a read with DAT0 %d: 0x%x/0x%x, host status %08lx (data state machine %s)\n", dat0_high(), e, c.error, (unsigned long)st, (st & BIT(10)) ? "BUSY: wedged" : "idle");
    return (st & BIT(10)) ? 0 : 1;
}
void Sd_BusInfo(char *b, size_t n)
{
    snprintf(b, n, "bus %s, DAT0 %d GPIO0 %d, held %lu times, %lu commands refused, resets %lu (%lu failed), own pad %lu, card held %lu (let go %lu), "
             "writes %ub %lukHz reads %ub %lukHz now %ub %lukHz (%lu switches), write retries %lu (%lu split, %lu not taken)%s", _Held && !dat0_high() ? "HELD" : "free", dat0_high(), io0_high(),
             (unsigned long)_HeldTimes, (unsigned long)_HeldRefused, (unsigned long)_Resets, (unsigned long)_ResetFails, (unsigned long)_OwnPad, (unsigned long)_CardHeld,
             (unsigned long)_CardFreed, _WMode.width, (unsigned long)_WMode.khz, _RMode.width, (unsigned long)_RMode.khz, _Now.width, (unsigned long)_Now.khz,
             (unsigned long)_Switches, (unsigned long)_WRetries, (unsigned long)_WSplits, (unsigned long)_WFails, _NeedReset ? ", reset due" : "");
}

/* the host and the slot up, the card set up (CMD0 ...) at 20 MHz, 4 bits: the mount's and the recovery's one way */
static esp_err_t card_up(sdmmc_card_t *card)
{
    esp_err_t e = sdmmc_host_init();
    if (e != ESP_OK) return e;
    _HostOn = 1;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = _RMode.width;
    slot.flags = 0;                              /* (the board has its own pull-ups) */
    e = sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot);
    if (e != ESP_OK) { (void)sdmmc_host_deinit(); _HostOn = 0; return e; }
    /* 20 MHz, default speed: at 40 MHz (high speed) reads were right but writes failed with CRC errors on the bench
       (unit 2's card: 49 of 50 single-block writes; unit 1: now and then), at 20 MHz none in hundreds */
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_1;
    host.max_freq_khz = (int)_RMode.khz;
    if (_RMode.width == 1) host.flags &= ~(SDMMC_HOST_FLAG_4BIT | SDMMC_HOST_FLAG_8BIT);
    host.do_transaction = bus_transaction;
    _InInit = 1;
    memset(card, 0, sizeof *card);
    e = sdmmc_card_init(&host, card);
    _InInit = 0;
    if (e != ESP_OK) { (void)sdmmc_host_deinit(); _HostOn = 0; return e; }
    /* the host's data timeout: the IDF sets 100 ms, and a card may stay busy longer than that between the blocks of
       a write (the spec allows 250 ms for SDHC, 500 ms for SDXC): a write at a slow moment failed with 0x107
       (FORMAT CARD, a download). The register's most: 2^24 card clocks (839 ms at 20 MHz). */
    _Now.width = card->log_bus_width == 2 ? 4 : 1;
    _Now.khz = (uint32_t)_RMode.khz;
    sdmmc_ll_set_data_timeout(SDMMC_LL_GET_HW(0), sdbus_data_timeout_clocks(_Now.khz));
    _NeedReset = 0;
    _PadFree = 0;
    return ESP_OK;
}

static void host_off(void)
{
    if (_Fs) { (void)f_unmount(""); heap_caps_free(_Fs); _Fs = NULL; }
    if (_Card) { ff_diskio_unregister(0); free(_Card); _Card = NULL; }
    if (_BusMtx) (void)xSemaphoreTakeRecursive(_BusMtx, portMAX_DELAY);
    if (_HostOn) { (void)sdmmc_host_deinit(); _HostOn = 0; }
    pad_release();                                     /* lane sdfix3: a stopped host never keeps driving DAT0 (and the boot line) */
    _NeedReset = 0;
    if (_BusMtx) xSemaphoreGiveRecursive(_BusMtx);
}

static volatile uint8_t _Lent;
/* lane ui110dev: what the card was when it was lent (recv/start's summary: a lent card is still in the unit, and a card send
   mounts it again; before this a receive mode's start said no sd1 once the card had been lent, so the site and GET GAMES
   saw NO CARD) */
static uint8_t _LentWritable;
static int _LentGames = -1;
static uint32_t _LentTotal, _LentFree;
void Sd_Lend(void)
{
    const int g = SdLib_Count();
    Sd_Lock();
    if (Sd_Mounted() || _St == kSdSt_NoFs) {
        _Lent = 1;
        _LentWritable = _St == kSdSt_Ready;
        _LentGames = g;
        _LentTotal = _TotalMb; _LentFree = _FreeMb;
    }
    Sd_Unlock();
    Sd_Unmount();
}
int Sd_LentInfo(int *writable, int *games, uint32_t *total_mb, uint32_t *free_mb)
{
    if (!Sd_Lent()) return 0;
    *writable = _LentWritable; *games = _LentGames; *total_mb = _LentTotal; *free_mb = _LentFree;
    return 1;
}
int Sd_Lent(void) { return _Lent && !Sd_Mounted(); }
void Sd_LentClear(void) { _Lent = 0; }

void Sd_Unmount(void)
{
    Sd_Lock();
    if (_St != kSdSt_None) printf("sd: card unmounted\n");
    host_off();
    _St = kSdSt_None;
    _TotalMb = _FreeMb = 0;
    _Gen++;
    Sd_Unlock();
}

/* the unit's own left-overs in /SAVES: a save's *.new dropped when its save is there (a write cut before the swap)
   or when it is empty, else kept: Sd_ReadOpen takes it (the old save was already removed: it is the whole new one).
   /GAMES's *.new are a USB copy's parts (they live across the restarts between parts: never swept here; a new copy
   or download under the name starts its part file again, `sd imp abort` drops one) */
static void sweep(const char *dir, int all)
{
    FF_DIR *d = malloc(sizeof *d);
    FILINFO *fi = malloc(sizeof *fi);
    char *p = malloc(SDC_PATH_MAX + 16);
    if (d && fi && p && f_opendir(d, dir) == FR_OK) {
        while (f_readdir(d, fi) == FR_OK && fi->fname[0]) {
            const size_t l = strlen(fi->fname);
            if (l < 5 || strcmp(fi->fname + l - 4, ".new") || (fi->fattrib & AM_DIR)) continue;
            if (l > 100) continue;
            snprintf(p, SDC_PATH_MAX + 16, "%s/%.*s", dir, (int)(l - 4), fi->fname);
            FILINFO *t = malloc(sizeof *t);
            const int has = t && f_stat(p, t) == FR_OK;
            free(t);
            if (all || has || fi->fsize == 0) { if (snprintf(p, SDC_PATH_MAX + 16, "%s/%.100s", dir, fi->fname) >= SDC_PATH_MAX + 16) continue; if (f_unlink(p) == FR_OK) printf("sd: %s: a part file left by a cut, dropped\n", p); }
        }
        (void)f_closedir(d);
    }
    free(d); free(fi); free(p);
}

/* lane sdfix3: 1 = the card took a small file (written, closed, removed), 0 = an I/O error, -1 = the card refused it as locked */
static uint8_t _RoIo;
static int rw_probe(void)
{
    FRESULT m = f_mkdir(SDC_SHINY_DIR);
    if (m == FR_WRITE_PROTECTED) return -1;
    if (m != FR_OK && m != FR_EXIST) return 0;
    FIL f;
    UINT w = 0;
    FRESULT r = f_open(&f, SDC_SHINY_DIR "/RW.TMP", FA_CREATE_ALWAYS | FA_WRITE);
    if (r == FR_WRITE_PROTECTED || r == FR_DENIED) return -1;
    if (r != FR_OK) return 0;
    int ok = f_write(&f, "SHNY", 4, &w) == FR_OK && w == 4;
    if (f_close(&f) != FR_OK) ok = 0;
    if (f_unlink(SDC_SHINY_DIR "/RW.TMP") != FR_OK) ok = 0;
    return ok;
}
/* the card answered: its FAT volume. 0 = a volume (read-only or not) */
static int volume_up(void)
{
    if (!_Fs && !(_Fs = heap_caps_calloc(1, sizeof(FATFS), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL))) return -1;
    FRESULT r = f_mount(_Fs, "", 1);
    if (r == FR_NO_FILESYSTEM) { printf("sd: no FAT32 or exFAT volume on the card\n"); _St = kSdSt_NoFs; return -2; }
    if (r != FR_OK) { printf("sd: mount: FatFs %d\n", r); _St = kSdSt_Error; return -3; }
    _Exfat = _Fs->fs_type == FS_EXFAT;
    /* writable? one small file written and removed (a locked card, a worn card: read-only). lane sdfix3: a test that failed on
       an I/O error (not the card's lock) is tried again after a bus reset, and remembered: the next look tries once more */
    int rw = 0;
    for (int t = 0; t < 3 && !rw; t++) {
        if (t) { (void)Sd_BusRecover("the card's write test failed"); vTaskDelay(pdMS_TO_TICKS(200)); }
        rw = rw_probe();
        if (rw < 0) break;                       /* the card's own lock / write protect: no second try */
    }
    _RoIo = rw == 0;
    if (rw < 0) rw = 0;
    if (rw) { (void)f_mkdir(SDC_GAMES_DIR); (void)f_mkdir(SDC_SAVES_DIR); sweep(SDC_SAVES_DIR, 0); }
    _St = rw ? kSdSt_Ready : kSdSt_ReadOnly;
    Sd_RefreshSpace();
    printf("sd: card mounted: %s, %lu MB, %lu MB free%s\n", _Exfat ? "exFAT" : _Fs->fs_type == FS_FAT32 ? "FAT32" : "FAT", (unsigned long)_TotalMb,
           (unsigned long)_FreeMb, rw ? "" : ", READ ONLY");
    return 0;
}

void Sd_RefreshSpace(void)
{
    Sd_Lock();
    DWORD fc = 0;
    FATFS *fs = NULL;
    if (_Fs && f_getfree("", &fc, &fs) == FR_OK && fs) {
        const uint64_t cl = (uint64_t)fs->csize * 512u;
        _FreeMb = (uint32_t)((uint64_t)fc * cl / 1048576u);
        _TotalMb = (uint32_t)((uint64_t)(fs->n_fatent - 2) * cl / 1048576u);
    }
    Sd_Unlock();
}

/* the card up and its volume mounted (idempotent: a mounted card is asked whether it is still there). 0 = mounted */
int Sd_Mount(void)
{
    if (_Off) return 1;
    Sd_Lock();
    if (Sd_Mounted()) {
        if (Sd_BusHeld()) { Sd_Unlock(); return 2; }        /* lane sdfix2: the card is there, just not reachable now */
        const int there = sdmmc_get_status(_Card) == ESP_OK;
        if (there && _St == kSdSt_ReadOnly && _RoIo && rw_probe() == 1) {     /* lane sdfix3: read-only after an I/O error: writable again */
            _RoIo = 0; _St = kSdSt_Ready; _Gen++;
            (void)f_mkdir(SDC_GAMES_DIR); (void)f_mkdir(SDC_SAVES_DIR);
            printf("sd: the card takes writes again (it was read-only after a failed write test)\n");
        }
        if (there) { Sd_Unlock(); return 0; }
        /* lane sdfix2: a host left wedged answers nothing: reset it and ask again before calling the card gone */
        if (Sd_BusRecover("a mounted card did not answer") == 0 && sdmmc_get_status(_Card) == ESP_OK) { Sd_Unlock(); return 0; }
        printf("sd: the card is gone\n");
        Sd_Unmount();
    }
    if (Sd_BusHeld()) { Sd_Unlock(); return 2; }            /* lane sdfix2: (no set-up with DAT0 held: it would only time out) */
    host_off();
    const int64_t t0 = esp_timer_get_time();
    _Card = calloc(1, sizeof *_Card);
    if (!_Card) { Sd_Unlock(); return -1; }
    const esp_err_t e = card_up(_Card);
    if (e != ESP_OK) {
        free(_Card); _Card = NULL;
        host_off();
        if (_St != kSdSt_None) _Gen++;
        _St = kSdSt_None;
        Sd_Unlock();
        return e == ESP_ERR_INVALID_STATE && Sd_BusHeld() ? 2 : 1;   /* no card (or one that does not answer) */
    }
    ff_diskio_register_sdmmc(0, _Card);
    _Gen++;
    const int r = volume_up();
    printf("sd: card %lu MB at %d kHz, 4 bits: %s in %lld ms\n", (unsigned long)Sd_CardMb(), _Card->real_freq_khz,
           r == 0 ? "mounted" : r == -2 ? "no volume (FORMAT CARD makes one)" : "not mounted", (long long)(esp_timer_get_time() - t0) / 1000);
    if (r && r != -2) {                          /* (a card with no volume stays up: FORMAT CARD needs it) */
        if (_Fs) { heap_caps_free(_Fs); _Fs = NULL; }
    }
    Sd_Unlock();
    return r;
}

/* still there? (CMD13) A gone card is unmounted. 1 = mounted and there */
int Sd_Present(void)
{
    Sd_Lock();
    int there = 0;
    if (_Card && (Sd_Mounted() || _St == kSdSt_NoFs)) {
        if (Sd_BusHeld()) { Sd_Unlock(); return 0; }       /* lane sdfix2: not reachable now, but not gone: kept mounted */
        there = sdmmc_get_status(_Card) == ESP_OK;
        if (!there && Sd_BusRecover("the card did not answer") == 0) there = sdmmc_get_status(_Card) == ESP_OK;
        if (!there) { printf("sd: the card is gone\n"); Sd_Unmount(); }
    }
    Sd_Unlock();
    return there && Sd_Mounted();
}

/* FORMAT CARD's view of the card: the volume from 4 MiB on (the SD rule: the partition and its data area on the
   card's 4 MiB erase-unit boundaries, as the SD Association's formatter makes them; FatFs alone puts it at 63) */
#define SD_PART_LBA 8192u
static DSTATUS ofs_init(unsigned char p) { (void)p; return 0; }
static DSTATUS ofs_status(unsigned char p) { (void)p; return 0; }
static DRESULT ofs_read(unsigned char p, unsigned char *b, uint32_t s, unsigned n) { (void)p; return sdmmc_read_sectors(_Card, b, s + SD_PART_LBA, n) == ESP_OK ? RES_OK : RES_ERROR; }
static DRESULT ofs_write(unsigned char p, const unsigned char *b, uint32_t s, unsigned n)
{
    (void)p;
    return ff_sdmmc_write_sectors(_Card, b, s + SD_PART_LBA, n) == ESP_OK ? RES_OK : RES_ERROR;
}
static DRESULT ofs_ioctl(unsigned char p, unsigned char c, void *b)
{
    (void)p;
    if (c == CTRL_SYNC) return RES_OK;
    if (c == GET_SECTOR_COUNT) { *(DWORD *)b = _Card->csd.capacity - SD_PART_LBA; return RES_OK; }
    if (c == GET_SECTOR_SIZE) { *(WORD *)b = 512; return RES_OK; }
    if (c == GET_BLOCK_SIZE) { *(DWORD *)b = SD_PART_LBA; return RES_OK; }
    return RES_PARERR;
}
static const ff_diskio_impl_t _OfsImpl = { ofs_init, ofs_status, ofs_read, ofs_write, ofs_ioctl };

/* FORMAT CARD: one partition, FAT32 up to 32 GB, exFAT above (the SD rules), or exFAT when asked. 0 = done (mounted again) */
int Sd_Format(int exfat, void (*pct)(int))
{
    Sd_Lock();
    if (!_Card) { int m = Sd_Mount(); if (m && m != -2) { Sd_Unlock(); return -1; } }
    if (!_Card) { Sd_Unlock(); return -1; }
    if (_Fs) { (void)f_unmount(""); }
    _St = kSdSt_Busy;
    _Gen++;
    const uint32_t mb = Sd_CardMb();
    MKFS_PARM opt = { .fmt = (uint8_t)((exfat || mb > 32u * 1024u) ? FM_EXFAT : FM_FAT32), .n_fat = 0, .align = 0, .n_root = 0, .au_size = 0 };
    const UINT wl = 4096;
    void *work = heap_caps_malloc(wl, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!work) { _St = kSdSt_Error; Sd_Unlock(); return -2; }
    if (pct) pct(10);
    const int64_t t0 = esp_timer_get_time();
    /* the volume made in the view from 4 MiB on (no partition table of its own), then the card's partition table */
    opt.fmt |= FM_SFD;
    opt.align = SD_PART_LBA;
    ff_diskio_register(0, &_OfsImpl);
    FRESULT r = f_mkfs("", &opt, work, wl);
    ff_diskio_register_sdmmc(0, _Card);
    if (r == FR_OK) {
        uint8_t *m = work;
        memset(m, 0, 512);
        uint8_t *pe = m + 446;
        const uint32_t n = _Card->csd.capacity - SD_PART_LBA;
        pe[1] = 0xFE; pe[2] = 0xFF; pe[3] = 0xFF;                        /* CHS: past 8 GB, the LBA fields count */
        pe[4] = (opt.fmt & FM_EXFAT) ? 0x07 : 0x0C;
        pe[5] = 0xFE; pe[6] = 0xFF; pe[7] = 0xFF;
        pe[8] = (uint8_t)SD_PART_LBA; pe[9] = (uint8_t)(SD_PART_LBA >> 8); pe[10] = (uint8_t)(SD_PART_LBA >> 16); pe[11] = (uint8_t)(SD_PART_LBA >> 24);
        pe[12] = (uint8_t)n; pe[13] = (uint8_t)(n >> 8); pe[14] = (uint8_t)(n >> 16); pe[15] = (uint8_t)(n >> 24);
        m[510] = 0x55; m[511] = 0xAA;
        if (ff_sdmmc_write_sectors(_Card, m, 0, 1) != ESP_OK) r = FR_DISK_ERR;
    }
    heap_caps_free(work);
    printf("sd: format %s: FatFs %d in %lld ms\n", (opt.fmt & FM_EXFAT) ? "exFAT" : "FAT32", r, (long long)(esp_timer_get_time() - t0) / 1000);
    if (r != FR_OK) {
        _St = kSdSt_Error;
        if (r == FR_WRITE_PROTECTED) _St = kSdSt_ReadOnly;
        Sd_Unlock();
        return -3;
    }
    if (pct) pct(90);
    if (_Fs) { heap_caps_free(_Fs); _Fs = NULL; }
    const int v = volume_up();
    if (v == 0) (void)f_setlabel("SHINYRELAY");
    _Gen++;
    Sd_Unlock();
    return v;
}

const char *Sd_StateWord(void)
{
    switch (_St) {
    case kSdSt_Ready: return "READY";
    case kSdSt_ReadOnly: return TRK("READ  ONLY");
    case kSdSt_NoFs: return TRK("NOT  FORMATTED");
    case kSdSt_Error: return TRK("CANNOT  BE  READ");
    case kSdSt_Busy: return "BUSY";
    default: return TRK("NO  CARD");
    }
}

/* ---- small file helpers (paths are UTF-8, from the root) ---- */
int Sd_FileSize(const char *path, uint32_t *size)
{
    FILINFO *fi = malloc(sizeof *fi);
    if (!fi) return -1;
    const FRESULT r = f_stat(path, fi);
    if (r == FR_OK && size) *size = (uint32_t)fi->fsize;
    free(fi);
    return r == FR_OK ? 0 : 1;
}

/* raw sectors of the card (bench: the Mac-side check of the volume; buf DMA-capable, 4-byte aligned). 0 = read */
int Sd_RawRead(uint32_t lba, void *buf, uint32_t count)
{
    Sd_Lock();
    const int r = _Card && sdmmc_read_sectors(_Card, buf, lba, count) == ESP_OK ? 0 : -1;
    Sd_Unlock();
    return r;
}

/* bench: raw sector writes (destroys what is there: an unformatted bench card only) */
int Sd_RawWrite(uint32_t lba, const void *buf, uint32_t count)
{
    Sd_Lock();
    const int64_t t0 = esp_timer_get_time();
    const esp_err_t e = _Card ? ff_sdmmc_write_sectors(_Card, buf, lba, count) : ESP_FAIL;
    if (e != ESP_OK) printf("sd: raw write %lu x 512 at %lu: 0x%x in %lld us\n", (unsigned long)count, (unsigned long)lba, e, (long long)(esp_timer_get_time() - t0));
    Sd_Unlock();
    return e == ESP_OK ? 0 : -1;
}

/* ---- lane sdfix3 bench (the console's sd knobs / scan / cut / restart; the unit's own files are never touched) */
void Sd_BenchKnobs(int rw, int rkhz, int ww, int wkhz)
{
    if (rw == 1 || rw == 4) _RMode.width = (uint8_t)rw;
    if (rkhz > 0) _RMode.khz = (uint32_t)rkhz;
    if (ww == 1 || ww == 4) { _WMode.width = (uint8_t)ww; _WSafe = ww == SDBUS_WRITE_WIDTH && ww != SDBUS_READ_WIDTH; }
    if (wkhz > 0) _WMode.khz = (uint32_t)wkhz;
    printf("sd: knobs e=0 reads %u bits %lu kHz, writes %u bits %lu kHz (reads' width and clock: at the next set-up)\n", _RMode.width, (unsigned long)_RMode.khz,
           _WMode.width, (unsigned long)_WMode.khz);
}
static uint32_t _ScanLba;
static int scan_area(void)
{
    if (_ScanLba) return 0;
    FIL *f = malloc(sizeof *f);
    if (!f) return -1;
    FRESULT r = f_open(f, SDC_SHINY_DIR "/WSCAN.BIN", FA_OPEN_ALWAYS | FA_WRITE | FA_READ);
    if (r == FR_OK && f_size(f) == 0) r = f_expand(f, 1024u * 1024u, 1);
    if (r == FR_OK && f_size(f) != 1024u * 1024u) r = FR_DENIED;
    if (r == FR_OK) _ScanLba = (uint32_t)(_Fs->database + (LBA_t)_Fs->csize * (f->obj.sclust - 2));
    (void)f_close(f);
    free(f);
    printf("sd: scan area %s/WSCAN.BIN (1 MiB, contiguous): FatFs %d, LBA %lu\n", SDC_SHINY_DIR, r, (unsigned long)_ScanLba);
    return r == FR_OK ? 0 : -1;
}
/* sd scan N SECTS [robust]: N writes of SECTS (1..8) sectors inside /SHINY/WSCAN.BIN, each read back and compared. Plain: one try
   each (how often the card takes a write at once); robust: the product's write (ff_sdmmc_write_sectors) */
void Sd_BenchScan(uint32_t n, uint32_t secs, int robust)
{
    Sd_Lock();
    if (!Sd_Writable() || scan_area()) { Sd_Unlock(); printf("sd: scan e=1 (no writable card)\n"); return; }
    if (secs < 1) secs = 1;
    if (secs > 8) secs = 8;
    uint32_t *wb = heap_caps_malloc(secs * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL), *rb = heap_caps_malloc(secs * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!wb || !rb) { heap_caps_free(wb); heap_caps_free(rb); Sd_Unlock(); printf("sd: scan e=1 no memory\n"); return; }
    uint32_t ok = 0, fail = 0, refused = 0, wrong = 0, rdfail = 0;
    int64_t maxus = 0, sumus = 0;
    const uint32_t r0 = _WRetries;
    const int64_t T0 = esp_timer_get_time();
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t lba = _ScanLba + ((i * 37u + (uint32_t)(T0 & 0xff)) % (2048 / secs)) * secs;
        for (uint32_t k = 0; k < secs * 128; k++) wb[k] = (i << 20) ^ (k * 2654435761u) ^ (uint32_t)T0;
        const int64_t t0 = esp_timer_get_time();
        const esp_err_t e = robust ? ff_sdmmc_write_sectors(_Card, wb, lba, secs) : sdmmc_write_sectors(_Card, wb, lba, secs);
        const int64_t us = esp_timer_get_time() - t0;
        if (e == ESP_OK) { ok++; sumus += us; if (us > maxus) maxus = us; }
        else { fail++; if (e == ESP_ERR_INVALID_STATE) refused++; if (!robust) _NeedReset = 1; }
        if (refused >= 3) { printf("sd: scan: stopped (3 refused: %s)\n", _Held ? "DTR" : "the bus"); break; }
        memset(rb, 0, secs * 512);
        if (sdmmc_read_sectors(_Card, rb, lba, secs) != ESP_OK) { rdfail++; continue; }
        if (e == ESP_OK && memcmp(wb, rb, secs * 512)) { wrong++; printf("sd: scan %lu: taken but the read back DIFFERS (LBA %lu)\n", (unsigned long)i, (unsigned long)lba); }
    }
    heap_caps_free(wb); heap_caps_free(rb);
    printf("sd: scan e=%d %lu x %lu sectors (%s, writes %u bits %lu kHz) in %lld ms: %lu taken (avg %lld us, max %lld us), %lu not (%lu refused by the bus), "
           "%lu read back wrong, %lu read-backs failed, %lu retries inside\n", (fail || wrong || rdfail) ? 1 : 0, (unsigned long)n, (unsigned long)secs, robust ? "robust" : "one try",
           _WMode.width, (unsigned long)_WMode.khz, (long long)(esp_timer_get_time() - T0) / 1000, (unsigned long)ok, ok ? (long long)(sumus / ok) : 0LL, (long long)maxus,
           (unsigned long)fail, (unsigned long)refused, (unsigned long)wrong, (unsigned long)rdfail, (unsigned long)(_WRetries - r0));
    Sd_Unlock();
}
/* sd cut: a 16-sector write into the scratch file cut off after 1 ms (the host's wait ends in the middle of the transfer, as a
   slow or noisy write ended on the bench): the host and the card are left as such a write leaves them; the next command recovers */
int Sd_BenchCut(void)
{
    Sd_Lock();
    if (!Sd_Writable() || scan_area()) { Sd_Unlock(); return -1; }
    uint8_t *b = heap_caps_malloc(16 * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!b) { Sd_Unlock(); return -1; }
    memset(b, 0x3C, 16 * 512);
    (void)xSemaphoreTakeRecursive(_BusMtx, portMAX_DELAY);
    esp_err_t me = bus_mode(&_WMode);
    sdmmc_command_t c = { .opcode = MMC_WRITE_BLOCK_MULTIPLE, .arg = _ScanLba + 1024, .flags = SCF_CMD_ADTC | SCF_RSP_R1, .blklen = 512, .data = b,
                          .datalen = 16 * 512, .buflen = 16 * 512, .timeout_ms = 1 };
    const esp_err_t e = me == ESP_OK ? sdmmc_host_do_transaction(SDMMC_HOST_SLOT_1, &c) : me;
    const uint32_t st = SDMMC_LL_GET_HW(0)->status.val;
    printf("sd: cut: a 16-sector write cut after 1 ms: 0x%x/0x%x, DAT0 %d GPIO0 %d, host status %08lx (data state machine %s)\n", e, c.error, dat0_high(), io0_high(),
           (unsigned long)st, (st & BIT(10)) ? "BUSY" : "idle");
    _NeedReset = 1;
    xSemaphoreGiveRecursive(_BusMtx);
    heap_caps_free(b);
    Sd_Unlock();
    return 0;
}
