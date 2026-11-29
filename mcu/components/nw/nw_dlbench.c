/* nw_dlbench.c (wifidl1, TEST builds only: CONFIG_NW_DL_BENCH): `nw dlb`, a Wi-Fi download bench.
 *
 *   nw dlb <http://url> [n=10] [ps=keep|none|min|max] [rd=2048] [rng=0] [max=0] [buf=2048] [pace=0]
 *
 * n runs of one download of url (max bytes of it, 0 = all), each on its own connection, through esp_http_client as
 * the update / play download do it. rng > 0: in ranged GETs of rng bytes on one keep-alive connection (as the old
 * 2 KiB cart fetch); 0: one GET (Range: bytes=0-). rd: bytes per esp_http_client_read. ps: the Wi-Fi power save set
 * once before every run (keep = what the radio has). pace: ms of vTaskDelay between reads (the HTTP task's turn).
 * Every second: bytes in that second, the power save now, the link's power level, RSSI, free heap. Per run: bytes,
 * ms, B/s, the longest gap between two reads, opens. At the end: min / median / max / mean B/s.
 * The network is asked for as a game's window use does it (CWL_NetworkUse) once before each run, never during it. */
#include "sdkconfig.h"
#ifdef CONFIG_NW_DL_BENCH
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cwl.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
    char url[200];
    int n, ps, rd, rng, max, buf, pace, hold, keep, up, prom, txp, to, bal, fl;
} dlb_t;
static volatile int _Busy, _Stop;
static uint32_t ms_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static const char *ps_name(void)
{
    wifi_ps_type_t p;
    if (esp_wifi_get_ps(&p) != ESP_OK) return "?";
    return p == WIFI_PS_NONE ? "none" : p == WIFI_PS_MIN_MODEM ? "min" : "max";
}
static int rssi(void)
{
    wifi_ap_record_t ap;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}
/* prom=1: the radio's own view (promiscuous, data frames): every data frame heard, those to this station, retries
   among them, and their mean RSSI; per second beside the bytes the socket got */
static volatile uint32_t _SockBytes;
static volatile uint32_t _PrAll, _PrMe, _PrMeRetry, _PrMeBytes, _PrFromMe;
static volatile int32_t _PrMeRssi;
static uint8_t _MyMac[6];
static void IRAM_ATTR prom_cb(void *b, wifi_promiscuous_pkt_type_t t)
{
    if (t != WIFI_PKT_DATA) return;
    const wifi_promiscuous_pkt_t *p = b;
    const uint8_t *h = p->payload;
    _PrAll++;
    if (!memcmp(h + 4, _MyMac, 6)) { _PrMe++; _PrMeBytes += p->rx_ctrl.sig_len; _PrMeRssi += p->rx_ctrl.rssi; if (h[1] & 0x08) _PrMeRetry++; }
    else if (!memcmp(h + 10, _MyMac, 6)) _PrFromMe++;
}
static void prom_line(int run, uint32_t t)
{
    static uint32_t a0, m0, r0, b0, f0, k0; static int32_t s0;
    const uint32_t k = _SockBytes;
    printf("dlb: sock %lu B, ", (unsigned long)(k - k0)); k0 = k;
    const uint32_t a = _PrAll, m = _PrMe, r = _PrMeRetry, by = _PrMeBytes, fm = _PrFromMe; const int32_t s = _PrMeRssi;
    printf("dlb: air %d t %5lu: data frames %lu, to me %lu (retry %lu, %lu B, rssi %ld), from me %lu\n", run, (unsigned long)t, (unsigned long)(a - a0),
           (unsigned long)(m - m0), (unsigned long)(r - r0), (unsigned long)(by - b0), (long)(m - m0 ? (s - s0) / (int32_t)(m - m0) : 0), (unsigned long)(fm - f0));
    a0 = a; m0 = m; r0 = r; b0 = by; s0 = s; f0 = fm;
}

static volatile int _PromRun;
static void prom_task(void *a)
{
    (void)a;
    const uint32_t t0 = ms_now();
    while (_PromRun) { vTaskDelay(pdMS_TO_TICKS(1000)); prom_line(0, ms_now() - t0); }
    _PromRun = -1;
    vTaskDelete(NULL);
}

static int cmp_u32(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

/* an upload run (TX): up bytes POSTed in rd-byte writes; bytes sent */
static uint32_t up_run(const dlb_t *p, int run, uint8_t *buf, uint32_t *ms_out, uint32_t *gap_out)
{
    esp_http_client_config_t cfg = { .url = p->url, .timeout_ms = 10000, .buffer_size = 1024, .buffer_size_tx = 1024, .method = HTTP_METHOD_POST };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    uint32_t sent = 0, gap = 0, sec_bytes = 0;
    const uint32_t t0 = ms_now();
    uint32_t last = t0, sec_t = t0;
    memset(buf, 0x5A, (size_t)p->rd);
    if (c && esp_http_client_open(c, p->up) == ESP_OK) {
        while (sent < (uint32_t)p->up && !_Stop) {
            uint32_t w = (uint32_t)p->rd;
            if ((uint32_t)p->up - sent < w) w = (uint32_t)p->up - sent;
            const int r = esp_http_client_write(c, (const char *)buf, (int)w);
            const uint32_t n = ms_now();
            if (n - last > gap) gap = n - last;
            last = n;
            if (r <= 0) { printf("dlb: run %d: write ended at %lu\n", run, (unsigned long)sent); break; }
            sent += (uint32_t)r; sec_bytes += (uint32_t)r;
            if (n - sec_t >= 1000) {
                printf("dlb: up %d t %5lu ms: %6lu B/s, at %lu, ps %s, power %s, rssi %d, heap %lu\n", run, (unsigned long)(n - t0),
                       (unsigned long)((uint64_t)sec_bytes * 1000u / (n - sec_t)), (unsigned long)sent, ps_name(), CWL_PowerName(), rssi(), (unsigned long)esp_get_free_heap_size());
                sec_t = n; sec_bytes = 0;
            }
        }
        (void)esp_http_client_fetch_headers(c);
        printf("dlb: up %d: http %d\n", run, esp_http_client_get_status_code(c));
    } else printf("dlb: up %d: open failed\n", run);
    if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
    *ms_out = ms_now() - t0; *gap_out = gap;
    return sent;
}

/* one run: bytes got (0 on a failure before any byte) */
static esp_ota_handle_t _FlH;
static int _FlOn;
static uint32_t _FlMs;
static uint32_t one_run(const dlb_t *p, int run, uint8_t *buf, uint32_t *ms_out, uint32_t *gap_out, uint32_t *opens_out)
{
    esp_http_client_config_t cfg = { .url = p->url, .timeout_ms = p->to, .buffer_size = p->buf, .buffer_size_tx = 512,
                                     .keep_alive_enable = true, .method = HTTP_METHOD_GET };
    esp_http_client_handle_t c = NULL;
    uint32_t got = 0, total = 0, opens = 0, gap = 0, sec_bytes = 0;
    const uint32_t t0 = ms_now();
    uint32_t last = t0, sec_t = t0;
    int fails = 0;
    for (;;) {
        const uint32_t want_total = total ? (p->max && (uint32_t)p->max < total ? (uint32_t)p->max : total) : (p->max ? (uint32_t)p->max : 0);
        if (want_total && got >= want_total) break;
        if (_Stop) break;
        if (!c) {
            c = esp_http_client_init(&cfg);
            if (!c) { printf("dlb: run %d: no client\n", run); break; }
        }
        char hv[48];
        if (p->rng > 0) snprintf(hv, sizeof hv, "bytes=%lu-%lu", (unsigned long)got, (unsigned long)(got + p->rng - 1));
        else snprintf(hv, sizeof hv, "bytes=%lu-", (unsigned long)got);
        (void)esp_http_client_set_header(c, "Range", hv);
        (void)esp_http_client_set_header(c, "User-Agent", "ShinyChromatic-dlbench/1");
        const uint32_t to = ms_now();
        opens++;
        esp_err_t e = esp_http_client_open(c, 0);
        int64_t clen = e == ESP_OK ? esp_http_client_fetch_headers(c) : -1;
        const int code = e == ESP_OK ? esp_http_client_get_status_code(c) : -1;
        const uint32_t ow = ms_now() - to;
        if (ow > gap) gap = ow;
        if (e != ESP_OK || (code != 206 && code != 200) || (code == 200 && got)) {
            printf("dlb: run %d: open at %lu: err %d http %d clen %lld (%lu ms)\n", run, (unsigned long)got, (int)e, code, (long long)clen, (unsigned long)ow);
            esp_http_client_close(c); esp_http_client_cleanup(c); c = NULL;
            if (++fails > 60) break;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (!total) {
            char *cr = NULL;
            if (esp_http_client_get_header(c, "Content-Range", &cr) == ESP_OK && cr) { const char *s = strchr(cr, '/'); if (s) total = (uint32_t)strtoul(s + 1, NULL, 10); }
            if (!total) { char *xt = NULL; if (esp_http_client_get_header(c, "x-total-length", &xt) == ESP_OK && xt) total = (uint32_t)strtoul(xt, NULL, 10); }
            if (!total && code == 200 && clen > 0) total = (uint32_t)clen;
        }
        const uint32_t this_end = p->rng > 0 ? got + (uint32_t)p->rng : 0xFFFFFFFFu;
        int ended = 0;
        while (got < this_end) {
            const uint32_t lim = want_total ? want_total : 0xFFFFFFFFu;
            if (got >= lim) break;
            uint32_t w = (uint32_t)p->rd;
            if (lim - got < w) w = lim - got;
            if (this_end - got < w) w = this_end - got;
            const int r = esp_http_client_read(c, (char *)buf, (int)w);
            const uint32_t n = ms_now();
            if (n - last > gap) gap = n - last;
            last = n;
            if (r <= 0) { ended = 1; break; }
            if (_FlOn) { const uint32_t f0 = ms_now(); if (esp_ota_write(_FlH, buf, (size_t)r) != ESP_OK) { printf("dlb: flash write failed\n"); _FlOn = 0; } _FlMs += ms_now() - f0; }
            got += (uint32_t)r;
            _SockBytes += (uint32_t)r;
            sec_bytes += (uint32_t)r;
            if (n - sec_t >= 1000) {
                printf("dlb: run %d t %5lu ms: %6lu B/s, at %lu, ps %s, power %s, rssi %d, heap %lu (min %lu, largest %lu)\n", run,
                       (unsigned long)(n - t0), (unsigned long)((uint64_t)sec_bytes * 1000u / (n - sec_t)), (unsigned long)got, ps_name(),
                       CWL_PowerName(), rssi(), (unsigned long)esp_get_free_heap_size(), (unsigned long)esp_get_minimum_free_heap_size(),
                       (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
                sec_t = n; sec_bytes = 0;
                if (p->keep) CWL_NetworkUse(false, true);
            }
            if (p->pace) vTaskDelay(pdMS_TO_TICKS(p->pace));
            if (_Stop) break;
        }
        if (ended) {
            const uint32_t lim = want_total ? want_total : 0;
            if (lim && got >= lim) break;
            if (!total && !p->rng) break;                     /* a whole answer with no stated total: done */
            esp_http_client_close(c); esp_http_client_cleanup(c); c = NULL;
            if (++fails > 60) break;
            printf("dlb: run %d: the read ended at %lu (%lu ms): open again\n", run, (unsigned long)got, (unsigned long)(ms_now() - t0));
            continue;
        }
        if (p->rng <= 0) break;
        if (!esp_http_client_is_complete_data_received(c)) { esp_http_client_close(c); esp_http_client_cleanup(c); c = NULL; }
    }
    if (c) { esp_http_client_close(c); esp_http_client_cleanup(c); }
    *ms_out = ms_now() - t0; *gap_out = gap; *opens_out = opens;
    return got;
}

static void dlb_task(void *arg)
{
    dlb_t *p = arg;
    uint8_t *buf = malloc((size_t)p->rd);
    uint32_t *bps = calloc((size_t)p->n, sizeof(uint32_t));
    if (!buf || !bps) { printf("dlb: no memory\n"); goto out; }
    int done = 0;
    if (p->hold) {
        /* as the update's / receive mode's hold: the link session ends, the radio stays up at full power */
        CWL_RecvHold(true);
        for (int i = 0; i < 100 && !CWL_RecvHeld(); i++) vTaskDelay(pdMS_TO_TICKS(100));
        printf("dlb: hold on (%s), heap %lu\n", CWL_RecvHeld() ? "held" : "NOT held", (unsigned long)esp_get_free_heap_size());
    }
    if (p->prom) {
        (void)esp_wifi_get_mac(WIFI_IF_STA, _MyMac);
        const wifi_promiscuous_filter_t fl = { .filter_mask = WIFI_PROMIS_FILTER_MASK_DATA };
        (void)esp_wifi_set_promiscuous_filter(&fl);
        (void)esp_wifi_set_promiscuous_rx_cb(prom_cb);
        printf("dlb: promiscuous %d\n", (int)esp_wifi_set_promiscuous(true));
        _PromRun = 1;
        if (xTaskCreatePinnedToCore(prom_task, "dlbprom", 2560, NULL, 5, NULL, 1) != pdPASS) _PromRun = 0;
    }
    for (int run = 1; run <= p->n && !_Stop; run++) {
        if (p->keep) { CWL_SetNetworkWanted(true); CWL_NetworkUse(false, true); }
        if (!CWL_IsOnline()) {
            CWL_SetNetworkWanted(true);
            CWL_NetworkUse(false, true);
            for (int i = 0; i < 150 && !CWL_IsOnline(); i++) vTaskDelay(pdMS_TO_TICKS(100));
            if (!CWL_IsOnline()) { printf("dlb: run %d: no Wi-Fi\n", run); continue; }
        }
        if (p->ps >= 0) (void)esp_wifi_set_ps((wifi_ps_type_t)p->ps);
        if (p->txp) (void)esp_wifi_set_max_tx_power((int8_t)p->txp);
        { int8_t q = 0; (void)esp_wifi_get_max_tx_power(&q); printf("dlb: run %d tx power %d (0.25 dBm)\n", run, q); }
        printf("dlb: run %d start: ps %s, power %s, rssi %d, heap %lu\n", run, ps_name(), CWL_PowerName(), rssi(), (unsigned long)esp_get_free_heap_size());
        /* bal: that many bytes of the heap taken (in 1 KiB pieces) for the run: what the download does with less heap */
        void *balp[64] = {0};
        for (int i = 0; i < p->bal / 1024 && i < 64; i++) balp[i] = malloc(1024);
        if (p->bal) printf("dlb: run %d ballast %d: heap %lu\n", run, p->bal, (unsigned long)esp_get_free_heap_size());
        /* fl=1: every byte into the idle app slot as the update does (esp_ota sequential: each 4 KiB erased as it is reached);
           fl=2: the slot erased first (max bytes, before the connection), then only written */
        _FlOn = 0; _FlMs = 0;
        if (p->fl) {
            const esp_partition_t *pt = esp_ota_get_next_update_partition(NULL);
            const uint32_t e0 = ms_now();
            if (pt && esp_ota_begin(pt, p->fl == 2 ? (size_t)(p->max ? p->max : 0x180000) : OTA_WITH_SEQUENTIAL_WRITES, &_FlH) == ESP_OK) _FlOn = 1;
            printf("dlb: run %d flash mode %d into %s: %s (%lu ms)\n", run, p->fl, pt ? pt->label : "-", _FlOn ? "begun" : "FAILED", (unsigned long)(ms_now() - e0));
        }
        uint32_t ms = 0, gap = 0, opens = 0;
        const uint32_t got = p->up ? up_run(p, run, buf, &ms, &gap) : one_run(p, run, buf, &ms, &gap, &opens);
        if (p->fl) { if (_FlOn) (void)esp_ota_abort(_FlH); _FlOn = 0; printf("dlb: run %d flash %lu ms\n", run, (unsigned long)_FlMs); }
        for (int i = 0; i < 64; i++) free(balp[i]);
        const uint32_t r = ms ? (uint32_t)((uint64_t)got * 1000u / ms) : 0;
        bps[done++] = r;
        printf("dlb: RUN %d: %lu bytes in %lu ms = %lu B/s, longest gap %lu ms, opens %lu, ps %s, power %s, rssi %d\n", run,
               (unsigned long)got, (unsigned long)ms, (unsigned long)r, (unsigned long)gap, (unsigned long)opens, ps_name(), CWL_PowerName(), rssi());
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (p->prom) { if (_PromRun == 1) { _PromRun = 0; while (_PromRun == 0) vTaskDelay(pdMS_TO_TICKS(50)); } _PromRun = 0; (void)esp_wifi_set_promiscuous(false); }
    if (p->hold) CWL_RecvHold(false);
    if (done) {
        qsort(bps, (size_t)done, sizeof(uint32_t), cmp_u32);
        uint64_t s = 0;
        for (int i = 0; i < done; i++) s += bps[i];
        printf("dlb: SUMMARY %d runs: min %lu median %lu max %lu mean %lu B/s\n", done, (unsigned long)bps[0], (unsigned long)bps[done / 2],
               (unsigned long)bps[done - 1], (unsigned long)(s / (uint64_t)done));
    }
out:
    free(buf); free(bps); free(p);
    _Busy = 0;
    vTaskDelete(NULL);
}

int NW_DlBench(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "log")) {
        esp_log_level_set(argc >= 4 ? argv[3] : "*", (esp_log_level_t)atoi(argv[2]));
        printf("dlb: log level %s for %s\n", argv[2], argc >= 4 ? argv[3] : "*");
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "stat")) {
        esp_log_level_set("*", ESP_LOG_INFO);
        printf("dlb: stat: heap %lu (min %lu, largest %lu, dma %lu)\n", (unsigned long)esp_get_free_heap_size(), (unsigned long)esp_get_minimum_free_heap_size(),
               (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), (unsigned long)heap_caps_get_free_size(MALLOC_CAP_DMA));
        printf("dlb: stat: esp_wifi_statis_dump %d\n", (int)esp_wifi_statis_dump(argc >= 3 ? (uint32_t)strtoul(argv[2], NULL, 0) : 0xFFFFFFFFu));
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_log_level_set("*", ESP_LOG_NONE);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "txp")) {
        if (argc >= 3) printf("dlb: set max tx power %s (0.25 dBm): %d\n", argv[2], (int)esp_wifi_set_max_tx_power((int8_t)atoi(argv[2])));
        int8_t q = 0;
        (void)esp_wifi_get_max_tx_power(&q);
        printf("dlb: max tx power %d (0.25 dBm) = %d.%02d dBm\n", q, q / 4, (q % 4) * 25);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "proto")) {
        const uint8_t m = !strcmp(argv[2], "b") ? WIFI_PROTOCOL_11B : !strcmp(argv[2], "bg") ? (WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G)
                        : (WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
        printf("dlb: protocol %s: %d\n", argv[2], (int)esp_wifi_set_protocol(WIFI_IF_STA, m));
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "stop")) { _Stop = 1; printf("dlb: stopping\n"); return 0; }
    if (argc < 2 || strncmp(argv[1], "http", 4)) { printf("usage: nw dlb <url> [n=10] [ps=keep|none|min|max] [rd=2048] [rng=0] [max=0] [buf=2048] [pace=0] [hold=0] [keep=0] | stop\n"); return 1; }
    if (_Busy) { printf("dlb: a bench runs already\n"); return 1; }
    _Stop = 0;
    dlb_t *p = calloc(1, sizeof *p);
    if (!p) return 1;
    snprintf(p->url, sizeof p->url, "%s", argv[1]);
    p->n = 10; p->ps = -1; p->rd = 2048; p->buf = 2048; p->to = 10000;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (!strncmp(a, "n=", 2)) p->n = atoi(a + 2);
        else if (!strncmp(a, "ps=", 3)) p->ps = !strcmp(a + 3, "none") ? WIFI_PS_NONE : !strcmp(a + 3, "min") ? WIFI_PS_MIN_MODEM : !strcmp(a + 3, "max") ? WIFI_PS_MAX_MODEM : -1;
        else if (!strncmp(a, "rd=", 3)) p->rd = atoi(a + 3);
        else if (!strncmp(a, "rng=", 4)) p->rng = atoi(a + 4);
        else if (!strncmp(a, "max=", 4)) p->max = atoi(a + 4);
        else if (!strncmp(a, "buf=", 4)) p->buf = atoi(a + 4);
        else if (!strncmp(a, "pace=", 5)) p->pace = atoi(a + 5);
        else if (!strncmp(a, "hold=", 5)) p->hold = atoi(a + 5);
        else if (!strncmp(a, "keep=", 5)) p->keep = atoi(a + 5);
        else if (!strncmp(a, "up=", 3)) p->up = atoi(a + 3);
        else if (!strncmp(a, "prom=", 5)) p->prom = atoi(a + 5);
        else if (!strncmp(a, "txp=", 4)) p->txp = atoi(a + 4);
        else if (!strncmp(a, "to=", 3)) p->to = atoi(a + 3);
        else if (!strncmp(a, "bal=", 4)) p->bal = atoi(a + 4);
        else if (!strncmp(a, "fl=", 3)) p->fl = atoi(a + 3);
    }
    if (p->n < 1 || p->n > 50) p->n = 10;
    if (p->rd < 256 || p->rd > 8192) p->rd = 2048;
    if (p->buf < 512 || p->buf > 8192) p->buf = 2048;
    printf("dlb: %d runs of %s (ps %d, rd %d, rng %d, max %d, buf %d, pace %d, hold %d, keep %d)\n", p->n, p->url, p->ps, p->rd, p->rng, p->max, p->buf, p->pace, p->hold, p->keep);
    _Busy = 1;
    if (xTaskCreatePinnedToCore(dlb_task, "dlbench", 6144, p, 4, NULL, 1) != pdPASS) { _Busy = 0; free(p); printf("dlb: no task\n"); return 1; }
    return 0;
}
#endif
