/* cf_fwdone_test.c: cf_fwdone.c (lane fwdone1: the unit reports a completed update by itself) against a mock device
 * API and a mock NVS record. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cf_fwdone.h"

static int ok_n, bad_n;
static void check(int c, const char *what) { if (c) ok_n++; else { bad_n++; printf("  FAIL %s\n", what); } }

static int codes[64], n_codes, code_i;     /* the answers, in order (the last repeats) */
static int api_busy, pending, delay_left, registered = 1, n_regs, n_calls, wifi = 2, busy_ret, n_forget;
static char bodies[16][256];
static uint32_t call_at[64];
static int have_nvs; static cf_fwd_rec_t nvs; static int n_saves;
static uint32_t T;

static int f_api_start(void *u, const char *path, const char *body, char *out, int cap)
{
    (void)u;
    if (api_busy) return 0;
    if (!strcmp(path, "/link_device/register")) { n_regs++; registered = 1; snprintf(out, cap, "{}"); pending = 200; delay_left = 2; return 1; }
    if (strcmp(path, "/link_device/fw/done")) { printf("  unexpected path %s\n", path); bad_n++; return 0; }
    if (n_calls < 16) snprintf(bodies[n_calls], sizeof bodies[0], "%s", body);
    if (n_calls < 64) call_at[n_calls] = T;
    n_calls++;
    pending = codes[code_i < n_codes ? code_i : n_codes - 1]; code_i++;
    snprintf(out, cap, "{\"ok\":true}");
    delay_left = 2;
    return 1;
}
static int f_api_result(void *u) { (void)u; if (!pending) return 0; if (delay_left-- > 0) return 0; const int c = pending; pending = 0; return c; }
static int f_registered(void *u) { (void)u; return registered; }
static void f_reg_forget(void *u) { (void)u; registered = 0; n_forget++; }
static int f_wifi(void *u) { (void)u; return wifi; }
static int f_busy(void *u) { (void)u; return busy_ret; }
static int f_load(void *u, cf_fwd_rec_t *r) { (void)u; if (!have_nvs) return -1; *r = nvs; return 0; }
static void f_save(void *u, const cf_fwd_rec_t *r) { (void)u; n_saves++; if (r) { nvs = *r; have_nvs = 1; } else { memset(&nvs, 0, sizeof nvs); have_nvs = 0; } }
static void f_log(void *u, const char *m) { (void)u; if (getenv("V")) printf("    %s\n", m); }
static const cf_fwd_host_t H = { NULL, f_api_start, f_api_result, f_registered, f_reg_forget, f_wifi, f_busy, f_load, f_save, f_log };

static cf_fwdone_t C;
static void run(uint32_t ms) { for (uint32_t e = 0; e < ms; e += 100) { T += 100; cf_fwdone_tick(&C, T); } }
static void answers(int n, ...) { (void)n; }
static void set_codes(const int *c, int n) { memcpy(codes, c, sizeof(int) * (size_t)n); n_codes = n; code_i = 0; }
static void boot(void) { cf_fwdone_init(&C, &H, T); }   /* a start: the machine again, the NVS record as it was */
static void reset(void)
{
    api_busy = pending = 0; registered = 1; n_regs = n_calls = 0; wifi = 2; busy_ret = 0; n_forget = 0;
    have_nvs = 0; memset(&nvs, 0, sizeof nvs); n_saves = 0; memset(bodies, 0, sizeof bodies);
    static const int ok200[] = { 200 }; set_codes(ok200, 1);
    T = 1000;
    boot();
}
static int has(int i, const char *s) { return i < 16 && strstr(bodies[i], s) != NULL; }

static cf_fwd_from_t from_rec(const char *fv, const char *ff, const char *tv, const char *tf, int parts, uint32_t addr)
{
    cf_fwd_from_t f; memset(&f, 0, sizeof f);
    f.v = CF_FWD_V; f.parts = (uint8_t)parts; f.from_addr = addr;
    snprintf(f.from, sizeof f.from, "%s", fv); snprintf(f.from_fpga, sizeof f.from_fpga, "%s", ff);
    snprintf(f.to, sizeof f.to, "%s", tv); snprintf(f.to_fpga, sizeof f.to_fpga, "%s", tf);
    return f;
}

int main(void)
{
    (void)answers;
    cf_fwd_rec_t r; cf_fwd_from_t f; char b[256];

    printf("a start that is not an update sends nothing\n"); reset();
    run(3u * 3600u * 1000u);
    check(n_calls == 0 && n_regs == 0 && !cf_fwdone_pending(&C) && n_saves == 0, "no record: no call in 3 hours, nothing written");

    printf("an app update confirmed: one report, from and to, once Wi-Fi is up, never again after a 2xx\n"); reset();
    f = from_rec("1.1.13", "18.36", "1.1.14", "", CF_FWD_APP, 0x10000);
    cf_fwd_confirmed(&f, "", "1.1.14", "18.36", 0x1a2b3c4du, &r);
    check(r.result == CF_FWD_OK && r.parts == CF_FWD_APP && !strcmp(r.from, "1.1.13") && !strcmp(r.from_fpga, "18.36") && !strcmp(r.ver, "1.1.14") && !strcmp(r.fpga, "18.36"), "the record");
    check(!cf_fwd_from_left(&f), "dfrom done with (app only)");
    wifi = 0;
    cf_fwdone_queue(&C, &r);
    check(have_nvs && nvs.id == 0x1a2b3c4du, "kept in NVS at once");
    run(10u * 60u * 1000u);
    check(n_calls == 0 && C.tries == 0, "no Wi-Fi network saved: no call, no try counted (10 min)");
    wifi = 1; run(3000);
    check(n_calls == 1 && has(0, "\"id\":\"1a2b3c4d\"") && has(0, "\"result\":\"ok\"") && has(0, "\"part\":\"app\"") && has(0, "\"version\":\"1.1.14\"") &&
          has(0, "\"fpga\":\"18.36\"") && has(0, "\"from\":\"1.1.13\"") && has(0, "\"from_fpga\":\"18.36\"") && !has(0, "failed"), "a network saved, the radio asleep: the call goes (it wakes the radio)");
    check(!have_nvs && !cf_fwdone_pending(&C) && C.n_sent == 1, "200: the record erased");
    run(6u * 3600u * 1000u); boot(); run(3600u * 1000u);
    check(n_calls == 1, "never sent again (6 h, then a start, 1 h)");
    printf("    body: %s\n", bodies[0]);

    printf("not through: again with backoff, the same id; then 2xx stops it\n"); reset();
    { static const int c[] = { -1, 503, 429, 404, 502, 204 }; set_codes(c, 6); }
    cf_fwd_confirmed(NULL, "1.1.13", "1.1.14", "18.36", 0x55aa55aau, &r);
    cf_fwdone_queue(&C, &r);
    run(2u * 3600u * 1000u);
    check(n_calls == 6 && !have_nvs && C.n_sent == 1, "-1, 503, 429, 404, 502, then 204: 6 calls, sent");
    {
        int same = 1; for (int i = 0; i < 6; i++) same &= has(i, "\"id\":\"55aa55aa\"");
        check(same, "every try the same id (a redelivery is the same report)");
        const uint32_t g1 = call_at[1] - call_at[0], g2 = call_at[2] - call_at[1], g3 = call_at[3] - call_at[2], g4 = call_at[4] - call_at[3];
        check(g1 >= 15000 && g1 < 16000 && g2 >= 30000 && g2 < 31000 && g3 >= 60000 && g3 < 61000 && g4 >= 120000 && g4 < 121000, "backoff 15 s, 30 s, 60 s, 120 s");
        if (!(g1 >= 15000 && g1 < 16000)) printf("    gaps %u %u %u %u\n", g1, g2, g3, g4);
    }

    printf("never through on this start: parked; the next start goes on\n"); reset();
    { static const int c[] = { 503 }; set_codes(c, 1); }
    cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 7, &r);
    cf_fwdone_queue(&C, &r);
    run(24u * 3600u * 1000u);
    check(n_calls == CF_FWD_TRIES && C.st == FD_PARKED && have_nvs, "12 tries, then nothing more this start; the record kept");
    {
        uint32_t maxgap = 0; for (int i = 1; i < CF_FWD_TRIES; i++) if (call_at[i] - call_at[i - 1] > maxgap) maxgap = call_at[i] - call_at[i - 1];
        check(maxgap <= CF_FWD_BACKOFF_MAX + 1000u && maxgap >= CF_FWD_BACKOFF_MAX, "the backoff stops at 30 min");
    }
    { static const int c[] = { 200 }; set_codes(c, 1); }
    boot(); run(10000);
    check(n_calls == CF_FWD_TRIES + 1 && !have_nvs && has(12 < 16 ? 12 : 0, "\"version\":\"1.1.14\""), "the next start: sent from the NVS record");

    printf("401: the registration token goes, a new one, sent\n"); reset();
    { static const int c[] = { 401, 200 }; set_codes(c, 2); }
    cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 8, &r); cf_fwdone_queue(&C, &r);
    run(10000);
    check(n_forget == 1 && n_regs == 1 && n_calls == 2 && !have_nvs, "401, register, 200");
    reset(); registered = 0;
    cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 9, &r); cf_fwdone_queue(&C, &r);
    run(10000);
    check(n_regs == 1 && n_calls == 1 && !have_nvs, "no registration: registers first");
    reset();
    { static const int c[] = { 401, 401, 200 }; set_codes(c, 3); }
    cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 10, &r); cf_fwdone_queue(&C, &r);
    run(10000);
    check(n_forget == 1 && n_calls == 2 && C.st == FD_WAIT, "a second 401: no second re-register, backoff");
    run(60000); check(n_calls == 3 && !have_nvs, "then through");

    printf("400: the server never takes it: dropped\n"); reset();
    { static const int c[] = { 400 }; set_codes(c, 1); }
    cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 11, &r); cf_fwdone_queue(&C, &r);
    run(3600u * 1000u);
    check(n_calls == 1 && !have_nvs && C.n_dropped == 1, "one call, dropped");

    printf("something else holds the device API: it waits\n"); reset();
    busy_ret = 1; cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 12, &r); cf_fwdone_queue(&C, &r);
    run(120000); check(n_calls == 0, "busy: no call");
    busy_ret = 0; run(2000); check(n_calls == 1, "free: sent");
    reset(); api_busy = 1; cf_fwd_confirmed(NULL, "", "1.1.14", "18.36", 13, &r); cf_fwdone_queue(&C, &r);
    run(120000); check(n_calls == 0 && C.tries == 0, "the call slot taken: no try counted");
    api_busy = 0; run(2000); check(n_calls == 1 && !have_nvs, "then sent");

    printf("rollback: the old app reports rolled_back with the version that failed\n"); reset();
    f = from_rec("1.1.14", "18.36", "1.1.15", "", CF_FWD_APP, 0x210000);
    cf_fwd_rolled_back(&f, 0x210000, "1.1.14", "18.36", 0xdeadbeefu, &r);
    check(r.result == CF_FWD_ROLLED_BACK && !strcmp(r.failed, "1.1.15") && !strcmp(r.ver, "1.1.14") && !strcmp(r.from, "1.1.14") && !cf_fwd_from_left(&f), "the record");
    cf_fwdone_queue(&C, &r); run(10000);
    check(n_calls == 1 && has(0, "\"result\":\"rolled_back\"") && has(0, "\"failed\":\"1.1.15\"") && has(0, "\"version\":\"1.1.14\"") && !have_nvs, "sent");
    printf("    body: %s\n", bodies[0]);
    f = from_rec("1.1.14", "18.36", "1.1.15", "", CF_FWD_APP, 0x10000);
    cf_fwd_rolled_back(&f, 0x210000, "1.1.14", "18.36", 1, &r);
    check(!strcmp(r.failed, "unknown"), "a dfrom of another slot: the failed version unknown");
    cf_fwd_rolled_back(NULL, 0x210000, "1.1.14", "18.36", 1, &r);
    check(!strcmp(r.failed, "unknown") && r.result == CF_FWD_ROLLED_BACK, "no dfrom: unknown");
    f = from_rec("1.1.14", "18.36", "1.1.15", "18.37", CF_FWD_APP | CF_FWD_FPGA, 0x210000);
    cf_fwd_rolled_back(&f, 0x210000, "1.1.14", "18.36", 1, &r);
    check(cf_fwd_from_left(&f) && f.parts == CF_FWD_FPGA, "app + FPGA rolled back: the FPGA part stays to report when it runs");

    printf("from a release that kept no dfrom\n");
    cf_fwd_confirmed(NULL, "1.1.13", "1.1.14-dev", "18.36", 1, &r);
    check(!strcmp(r.from, "1.1.13") && !strcmp(r.from_fpga, "unknown"), "its rollback record's version, FPGA unknown");
    cf_fwd_confirmed(NULL, "", "1.1.14-dev", "18.36", 1, &r);
    check(!strcmp(r.from, "unknown") && !strcmp(r.from_fpga, "unknown"), "nothing kept: from unknown");
    cf_fwd_confirmed(NULL, "1.1;13", "1.1.14", "18.36", 1, &r);
    check(!strcmp(r.from, "unknown"), "a version with other characters: unknown");
    { cf_fwd_from_t old; memset(&old, 0, sizeof old); old.v = 9; snprintf(old.from, sizeof old.from, "x");
      cf_fwd_confirmed(&old, "1.1.13", "1.1.14", "18.36", 1, &r); check(!strcmp(r.from, "1.1.13"), "a dfrom of another layout is not read"); }

    printf("FPGA-only update: a report with part fpga when it runs\n"); reset();
    f = from_rec("1.1.14", "18.36", "", "18.37", CF_FWD_FPGA, 0x10000);
    cf_fwd_fpga_runs(&f, "1.1.14", "18.37", 0x77, &r);
    check(r.parts == CF_FWD_FPGA && !strcmp(r.from_fpga, "18.36") && !strcmp(r.fpga, "18.37") && !strcmp(r.from, "1.1.14") && !cf_fwd_from_left(&f), "the record");
    cf_fwdone_queue(&C, &r); run(10000);
    check(n_calls == 1 && has(0, "\"part\":\"fpga\"") && has(0, "\"from_fpga\":\"18.36\"") && has(0, "\"fpga\":\"18.37\""), "sent");
    cf_fwd_fpga_runs(NULL, "1.1.14", "18.37", 1, &r); check(!strcmp(r.from_fpga, "unknown"), "no dfrom: from_fpga unknown");

    printf("app + FPGA\n");
    f = from_rec("1.1.13", "18.36", "1.1.14", "18.37", CF_FWD_APP | CF_FWD_FPGA, 0x10000);
    cf_fwd_confirmed(&f, "", "1.1.14", "18.36", 1, &r);
    check(r.parts == CF_FWD_APP && cf_fwd_from_left(&f) && f.parts == CF_FWD_FPGA, "the confirm (the FPGA waits for the power-on): app now, the FPGA later");
    cf_fwd_fpga_runs(&f, "1.1.14", "18.37", 2, &r);
    check(r.parts == CF_FWD_FPGA && !strcmp(r.from_fpga, "18.36") && !cf_fwd_from_left(&f), "the power-on: the FPGA's report");
    f = from_rec("1.1.13", "18.36", "1.1.14", "18.37", CF_FWD_APP | CF_FWD_FPGA, 0x10000);
    cf_fwd_confirmed(&f, "", "1.1.14", "18.37", 1, &r);
    check(r.parts == (CF_FWD_APP | CF_FWD_FPGA) && !cf_fwd_from_left(&f) && cf_fwd_body(&r, b, sizeof b) > 0 && strstr(b, "\"part\":\"app+fpga\""), "the FPGA runs already at the confirm: one report");

    printf("a second report while the first waits: one report\n"); reset();
    wifi = 0;
    f = from_rec("1.1.13", "18.36", "1.1.14", "18.37", CF_FWD_APP | CF_FWD_FPGA, 0x10000);
    cf_fwd_confirmed(&f, "", "1.1.14", "18.36", 0x100, &r); cf_fwdone_queue(&C, &r);
    run(60000); boot();
    cf_fwd_fpga_runs(&f, "1.1.14", "18.37", 0x200, &r); cf_fwdone_queue(&C, &r);
    wifi = 2; run(10000);
    check(n_calls == 1 && has(0, "\"part\":\"app+fpga\"") && has(0, "\"from\":\"1.1.13\"") && has(0, "\"from_fpga\":\"18.36\"") && has(0, "\"fpga\":\"18.37\"") && has(0, "\"id\":\"00000200\""), "merged: earliest from, latest now, new id");
    printf("    body: %s\n", bodies[0]);

    printf("a report queued while a call is on its way\n"); reset();
    cf_fwd_confirmed(NULL, "1.1.13", "1.1.14", "18.36", 0x300, &r); cf_fwdone_queue(&C, &r);
    run(5100); check(C.st == FD_CALL && n_calls == 1, "on its way");
    cf_fwd_fpga_runs(NULL, "1.1.14", "18.37", 0x301, &r); cf_fwdone_queue(&C, &r);
    run(10000);
    check(n_calls == 2 && has(1, "\"id\":\"00000301\"") && has(1, "\"part\":\"fpga\"") && !has(1, "\"from\":\"1.1.13\"") && !have_nvs, "the first went through: the second alone after it");
    reset(); { static const int c[] = { 503, 200 }; set_codes(c, 2); }
    cf_fwd_confirmed(NULL, "1.1.13", "1.1.14", "18.36", 0x400, &r); cf_fwdone_queue(&C, &r);
    run(5100); cf_fwd_fpga_runs(NULL, "1.1.14", "18.37", 0x401, &r); cf_fwdone_queue(&C, &r);
    run(60000);
    check(n_calls == 2 && has(1, "\"id\":\"00000401\"") && has(1, "\"part\":\"app+fpga\"") && has(1, "\"from\":\"1.1.13\"") && !have_nvs, "the first did not: one merged report");

    printf("the body\n");
    cf_fwd_rolled_back(NULL, 0, "1.1.14-cfw.ab12cd", "18.36", 0xffffffffu, &r);
    { const int n = cf_fwd_body(&r, b, sizeof b); check(n > 0 && n < 240, "fits the device call's 256-byte body"); printf("    %d bytes: %s\n", n, b); }
    check(cf_fwd_body(&r, b, 40) == -1, "too small: -1");

    printf("cf_fwdone_test: %d ok, %d failed\n", ok_n, bad_n);
    return bad_n ? 1 : 0;
}
