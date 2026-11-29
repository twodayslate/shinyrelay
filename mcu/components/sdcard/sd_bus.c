/* sd_bus.c: lane sdfix3: the card bus's portable rules (sd_bus.h). */
#include "sd_bus.h"

int sdbus_data_dir(uint32_t opcode)
{
    if (opcode == 24 || opcode == 25) return 1;
    if (opcode == 17 || opcode == 18) return 0;
    return -1;
}

uint32_t sdbus_data_timeout_clocks(uint32_t khz)
{
    const uint64_t c = (uint64_t)khz * 600u;
    return c > 0xFFFFFFu ? 0xFFFFFFu : (c ? (uint32_t)c : 1u);
}

uint32_t sdbus_cmd_timeout_ms(uint32_t datalen, uint32_t width, uint32_t khz)
{
    if (!width) width = 1;
    if (!khz) khz = 400;
    const uint64_t ms = ((uint64_t)datalen * 8u + (uint64_t)width * khz - 1u) / ((uint64_t)width * khz);
    return 250u + 2u * (uint32_t)ms;
}

int sdbus_classify(int dat0_high, int gpio0_high)
{
    if (dat0_high) return kSdBus_Free;
    return gpio0_high ? kSdBus_Card : kSdBus_Dtr;
}

static int one(const sdbus_write_ops_t *o, const uint8_t *b, uint32_t lba, uint32_t n, int tries, uint32_t t0, sdbus_write_stats_t *st)
{
    int e = -1;
    for (int t = 0; t < tries; t++) {
        if (t && o->now_ms(o->ctx) - t0 > kSdBus_BudgetMs) break;
        st->tries++;
        e = o->write(o->ctx, b, lba, n);
        if (e == 0 || e == SDBUS_REFUSED) return e;
        st->refused_by_card++;
    }
    return e;
}

int sdbus_write_robust(const sdbus_write_ops_t *o, const uint8_t *buf, uint32_t lba, uint32_t n, uint32_t sector_bytes, sdbus_write_stats_t *st)
{
    sdbus_write_stats_t dummy = { 0 };
    if (!st) st = &dummy;
    if (!n) return 0;
    const uint32_t t0 = o->now_ms(o->ctx);
    int e = one(o, buf, lba, n, n == 1 ? kSdBus_Tries : kSdBus_WholeTries, t0, st);
    if (e == 0 || e == SDBUS_REFUSED || n == 1) return e;
    /* the run refused twice: sector by sector (a run the card took in part is written whole again: the same data) */
    st->split++;
    for (uint32_t i = 0; i < n; i++) {
        e = one(o, buf + (uint64_t)i * sector_bytes, lba + i, 1, kSdBus_Tries, t0, st);
        if (e) return e;
    }
    return 0;
}
