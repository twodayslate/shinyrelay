/* sd_bus.h: lane sdfix3: the card bus's portable rules (no IDF in here: components/sdcard/host/sd_bus_test.c checks them on the Mac).
 *
 * What the bench found (Unit 2, 2026-11-16; agents/sdfix3): with this unit's Wi-Fi radio on, data the ESP32 SENDS to the card
 * arrives damaged: the card answers CRC error and keeps its old data (read back: always the old data, never a wrong one).
 * Wi-Fi in modem sleep: 4-bit writes 0 of 200 taken at 20 MHz (1-bit: 75%, 1-bit 5 MHz: 82-99%, 1-bit 2 MHz: 99-100%; with the radio scanning for its network,
 * worse: 1-bit 5 MHz 75%, 2 MHz 90-97%, 1 MHz 95-99%, 400 kHz 600 of 600); Wi-Fi off: 200 of 200 either
 * way; reads (the card sending) are right in every case. TX power makes no difference. Unit 1 (its own card) took every write
 * in the same radio state at 4 bits 20 MHz. So writes start at 4 bits 20 MHz; the first write a card refuses switches the unit to
 * 1 bit at 2 MHz until a restart (sd_card.c), a refused write is sent again at 400 kHz (whole, then sector by sector), and reads
 * stay 4 bits at 20 MHz. */
#pragma once
#include <stdint.h>

/* the bus for reads (and for writes until the card refuses one), and for writes after that */
typedef struct { uint8_t width; uint32_t khz; } sdbus_mode_t;
#define SDBUS_READ_WIDTH   4
#define SDBUS_READ_KHZ     20000u
#define SDBUS_WRITE_WIDTH  1
#define SDBUS_WRITE_KHZ    2000u   /* after a card's first refusal (bench, radio scanning: 1 bit 5 MHz 25% refused, 2 MHz 3-10%) */
#define SDBUS_RETRY_KHZ    400u    /* a refused write is sent again at 400 kHz (bench: 0 of 600 refused there) */

/* 1 = the command is a data write (CMD24 / CMD25), 0 = a data read (CMD17 / CMD18), -1 = anything else (no switch for it:
   ACMD13 / ACMD51 / CMD6 come right after a CMD55 or at set-up) */
int sdbus_data_dir(uint32_t opcode);

/* the host's data timeout in card clocks: 600 ms at the clock (the most a card may stay busy between blocks is 250 ms SDHC,
   500 ms SDXC), never above the register's 2^24 - 1 */
uint32_t sdbus_data_timeout_clocks(uint32_t khz);
/* the wait for a data command's end (ms): the transfer at the bus width and clock twice over, plus 250 ms (a write whose start
   the card missed gets no CRC status: the host would wait for it until this ends) */
uint32_t sdbus_cmd_timeout_ms(uint32_t datalen, uint32_t width, uint32_t khz);

/* DAT0 low with no command running, after this ESP32's own DAT0 pad was let go (made an input) */
enum {
    kSdBus_Free = 0,     /* DAT0 high: nothing holds it (or it was this ESP32's own pad, a host left in the middle of a transfer) */
    kSdBus_Dtr = 1,      /* DAT0 and the boot line (GPIO0) both low: the FPGA's USB bridge holds the boot line for the port's DTR */
    kSdBus_Card = 2,     /* DAT0 low, GPIO0 high: the card (behind its level shifter) holds DAT0: busy, or a write left open */
};
int sdbus_classify(int dat0_high, int gpio0_high);

/* a write the card may refuse, sent until it is taken: the whole run twice, then sector by sector, each up to kSdBus_Tries;
   a refused bus (ret kSdBus_Refused: DAT0 held by the USB port) ends it at once. ops->write: 0 = taken */
#define SDBUS_REFUSED (-103)
enum { kSdBus_WholeTries = 2, kSdBus_Tries = 8, kSdBus_BudgetMs = 8000 };
typedef struct {
    int (*write)(void *ctx, const uint8_t *buf, uint32_t lba, uint32_t n);
    uint32_t (*now_ms)(void *ctx);
    void *ctx;
} sdbus_write_ops_t;
typedef struct { uint32_t tries, refused_by_card, split; } sdbus_write_stats_t;
int sdbus_write_robust(const sdbus_write_ops_t *ops, const uint8_t *buf, uint32_t lba, uint32_t n, uint32_t sector_bytes, sdbus_write_stats_t *st);
