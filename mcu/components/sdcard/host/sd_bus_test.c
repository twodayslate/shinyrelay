/* sd_bus_test.c: lane sdfix3: the card bus's portable rules (sd_bus.c) on the Mac: the write mode per command, the timeouts,
 * what a held DAT0 is, and a write sent until the card takes it against a fake card that refuses on a schedule.
 *   make -C components/sdcard/host sd_bus_test && ./sd_bus_test */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../sd_bus.h"

static int ok, bad;
#define CHECK(c, ...) do { if (c) ok++; else { bad++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* the fake card: 64 sectors of 512; a write is refused (CRC) by the schedule, taken writes land; a write of more than one
   sector the card refuses lands its first `partial` sectors (a run cut in the middle) */
enum { NS = 64 };
static uint8_t card[NS][512];
static struct {
    uint32_t now, calls, refuse_left, refuse_every, refuse_multi_always, partial, held, ms_per_try;
    uint32_t log_lba[256], log_n[256];
} F;
static uint32_t f_now(void *ctx) { (void)ctx; return F.now; }
static int f_write(void *ctx, const uint8_t *b, uint32_t lba, uint32_t n)
{
    (void)ctx;
    if (F.calls < 256) { F.log_lba[F.calls] = lba; F.log_n[F.calls] = n; }
    F.calls++;
    F.now += F.ms_per_try;
    if (F.held) return SDBUS_REFUSED;
    int refuse = 0;
    if (F.refuse_left) { F.refuse_left--; refuse = 1; }
    if (F.refuse_every && F.calls % F.refuse_every == 0) refuse = 1;
    if (F.refuse_multi_always && n > 1) refuse = 1;
    if (refuse) {
        for (uint32_t i = 0; i < n && i < F.partial; i++) memcpy(card[lba + i], b + i * 512, 512);
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) memcpy(card[lba + i], b + i * 512, 512);
    return 0;
}
static const sdbus_write_ops_t O = { f_write, f_now, NULL };
static void reset(void) { memset(&F, 0, sizeof F); F.ms_per_try = 3; memset(card, 0xEE, sizeof card); }
static uint8_t src[NS * 512];
static int same(uint32_t lba, uint32_t n) { for (uint32_t i = 0; i < n; i++) if (memcmp(card[lba + i], src + i * 512, 512)) return 0; return 1; }

int main(void)
{
    for (size_t i = 0; i < sizeof src; i++) src[i] = (uint8_t)(i * 31u + 7u);

    /* which commands switch the bus */
    CHECK(sdbus_data_dir(24) == 1 && sdbus_data_dir(25) == 1, "CMD24/25 are writes");
    CHECK(sdbus_data_dir(17) == 0 && sdbus_data_dir(18) == 0, "CMD17/18 are reads");
    CHECK(sdbus_data_dir(51) == -1 && sdbus_data_dir(13) == -1 && sdbus_data_dir(6) == -1 && sdbus_data_dir(12) == -1, "ACMD51 / ACMD13 / CMD6 / CMD12 never switch");
    CHECK(SDBUS_RETRY_KHZ == 400 && SDBUS_WRITE_WIDTH == 1 && SDBUS_WRITE_KHZ == 2000 && SDBUS_READ_WIDTH == 4 && SDBUS_READ_KHZ == 20000, "after a refusal: writes 1 bit 2 MHz, retries 400 kHz; reads 4 bits 20 MHz");

    /* timeouts */
    CHECK(sdbus_data_timeout_clocks(5000) == 3000000u, "600 ms at 5 MHz = 3,000,000 clocks (%u)", sdbus_data_timeout_clocks(5000));
    CHECK(sdbus_data_timeout_clocks(20000) == 12000000u && sdbus_data_timeout_clocks(40000) == 0xFFFFFFu, "20 MHz: 600 ms; 40 MHz: the register's most");
    CHECK(sdbus_data_timeout_clocks(400) == 240000u, "400 kHz: 240,000");
    CHECK(sdbus_data_timeout_clocks(0) == 1u, "0 kHz: never 0");
    CHECK(sdbus_cmd_timeout_ms(512, 1, 5000) == 252u, "one sector, 1 bit, 5 MHz: 250 ms + 2 x 1 ms (%u)", sdbus_cmd_timeout_ms(512, 1, 5000));
    CHECK(sdbus_cmd_timeout_ms(32768, 1, 5000) == 250u + 2u * 53u, "32 KiB, 1 bit, 5 MHz: 250 ms + 2 x 53 ms (%u)", sdbus_cmd_timeout_ms(32768, 1, 5000));
    CHECK(sdbus_cmd_timeout_ms(32768, 4, 20000) == 250u + 2u * 4u, "32 KiB, 4 bits, 20 MHz (%u)", sdbus_cmd_timeout_ms(32768, 4, 20000));
    CHECK(sdbus_cmd_timeout_ms(8192, 0, 0) < 5000u, "a missing width/clock still gives a bounded wait");
    CHECK(sdbus_cmd_timeout_ms(32768, 1, 400) == 250u + 2u * 656u, "32 KiB, 1 bit, 400 kHz (the retry clock): 250 ms + 2 x 656 ms (%u)", sdbus_cmd_timeout_ms(32768, 1, 400));
    CHECK(sdbus_data_timeout_clocks(2000) == 1200000u, "2 MHz: 600 ms = 1,200,000 clocks");

    /* a held DAT0, after this ESP32's own pad was let go */
    CHECK(sdbus_classify(1, 0) == kSdBus_Free && sdbus_classify(1, 1) == kSdBus_Free, "DAT0 high: free whatever GPIO0 is");
    CHECK(sdbus_classify(0, 0) == kSdBus_Dtr, "DAT0 and GPIO0 low: the USB port's DTR");
    CHECK(sdbus_classify(0, 1) == kSdBus_Card, "DAT0 low, GPIO0 high: the card holds DAT0 (never taken for DTR)");

    sdbus_write_stats_t st;
    /* taken at once */
    reset(); memset(&st, 0, sizeof st);
    CHECK(sdbus_write_robust(&O, src, 3, 8, 512, &st) == 0 && same(3, 8) && F.calls == 1 && st.refused_by_card == 0, "a write taken at once: one try");
    /* a single sector refused 5 times, then taken */
    reset(); memset(&st, 0, sizeof st); F.refuse_left = 5;
    CHECK(sdbus_write_robust(&O, src, 10, 1, 512, &st) == 0 && same(10, 1) && F.calls == 6 && st.refused_by_card == 5 && !st.split, "one sector: 5 refused, the 6th taken (%u calls)", F.calls);
    /* a single sector refused 8 times: not taken, exactly kSdBus_Tries tries */
    reset(); memset(&st, 0, sizeof st); F.refuse_left = 100;
    CHECK(sdbus_write_robust(&O, src, 10, 1, 512, &st) != 0 && F.calls == kSdBus_Tries, "one sector refused every time: %d tries, then an error (%u)", kSdBus_Tries, F.calls);
    /* a run refused once, then taken whole */
    reset(); memset(&st, 0, sizeof st); F.refuse_left = 1; F.partial = 3;
    CHECK(sdbus_write_robust(&O, src, 20, 8, 512, &st) == 0 && same(20, 8) && F.calls == 2 && !st.split, "a run refused once (3 sectors landed) is sent whole again");
    /* the card never takes a run: sector by sector, each sector its own LBA and data */
    reset(); memset(&st, 0, sizeof st); F.refuse_multi_always = 1; F.partial = 2;
    CHECK(sdbus_write_robust(&O, src, 30, 8, 512, &st) == 0 && same(30, 8) && st.split == 1, "runs always refused: written sector by sector");
    int order = F.calls == 2 + 8;
    for (uint32_t i = 0; i < 8 && order; i++) order = F.log_lba[2 + i] == 30 + i && F.log_n[2 + i] == 1;
    CHECK(order, "two whole tries, then sectors 30..37 once each in order (%u calls)", F.calls);
    /* sector by sector with refusals along the way */
    reset(); memset(&st, 0, sizeof st); F.refuse_multi_always = 1; F.refuse_every = 3;
    CHECK(sdbus_write_robust(&O, src, 40, 8, 512, &st) == 0 && same(40, 8), "sectors refused now and then are each sent again");
    /* the DTR-held bus: no retries at all */
    reset(); memset(&st, 0, sizeof st); F.held = 1;
    CHECK(sdbus_write_robust(&O, src, 3, 8, 512, &st) == SDBUS_REFUSED && F.calls == 1, "a bus held by DTR: one try, SDBUS_REFUSED (%u)", F.calls);
    /* the time budget ends it */
    reset(); memset(&st, 0, sizeof st); F.refuse_left = 1000; F.ms_per_try = 1500;
    const int r = sdbus_write_robust(&O, src, 0, 8, 512, &st);
    CHECK(r != 0 && F.now <= kSdBus_BudgetMs + 2u * 1500u, "a card that never takes it: given up within the budget (%u ms, %u calls)", F.now, F.calls);
    /* the 1-in-2 refusal the bench saw (4 bits, modem sleep) still lands everything */
    reset(); memset(&st, 0, sizeof st); F.refuse_every = 2;
    int all = 1;
    for (uint32_t k = 0; k < 8 && all; k++) all = sdbus_write_robust(&O, src + k * 8 * 512, k * 8, 8, 512, &st) == 0;
    int good = 1; for (uint32_t k = 0; k < 8 && good; k++) good = memcmp(card[k * 8], src + k * 8 * 512, 8 * 512) == 0;
    CHECK(all && good, "every other try refused: 64 sectors all written and right");
    /* zero sectors */
    reset();
    CHECK(sdbus_write_robust(&O, src, 0, 0, 512, NULL) == 0 && F.calls == 0, "nothing to write: nothing sent");

    printf("sd_bus_test: %d ok, %d failed\n", ok, bad);
    return bad ? 1 : 0;
}
