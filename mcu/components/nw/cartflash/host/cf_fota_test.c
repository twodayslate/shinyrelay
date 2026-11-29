/* cf_fota_test.c: cf_fota.c (the FPGA boot flash's update layout "rf": headers, recovery design, one full design,
 * the game area) against a model of the 4 MiB NOR (a program only clears bits, an erase sets a 64 KiB block to FF)
 * and of the GW5A's boot scan as measured on units 1 and 2 (fpgacomp1/NOTES.md): it scans up from 0 for a sync
 * (A5 C3; A5 CB is taken too) in the first 2 KiB, reads the header after it and boots its target if that holds a
 * whole image; there is no fallback after a complete sync. An update is cut at every header byte (and at bit
 * states inside it), at every erase, and at sampled bytes of the design; after each cut the chip must boot the old
 * design or the recovery design, and a second run (as the firmware does at the next power-on) must finish it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cf_fota.h"

#define FL (4u << 20)
static uint8_t fl[FL];
static int cut_after = -1, n_ops;     /* the power goes at this op (-1: never); every byte program / erase is one */
static uint8_t cut_mask;              /* the bits of a cut byte that did clear */
static int cut_hit;
static int ok_n, bad_n;
static void check(int c, const char *what) { if (c) ok_n++; else { bad_n++; printf("  FAIL %s\n", what); } }

static uint8_t img_old[0x60000], img_new[0x5A000], img_rec[0x50000], img_big[0x70000];
static uint32_t crc_big;
static uint32_t crc_old, crc_new, crc_rec;

static int cut_now(void) { if (cut_hit) return 1; if (cut_after >= 0 && n_ops == cut_after) { cut_hit = 1; return 2; } n_ops++; return 0; }
static int m_fcrc(void *u, uint32_t a, uint32_t n, uint32_t *crc, int *ff)
{
    (void)u;
    if (cut_hit || a + n > FL) return -1;
    *crc = cf_fota_crc32(0, fl + a, n);
    *ff = 1;
    for (uint32_t i = 0; i < n; i++) if (fl[a + i] != 0xFF) { *ff = 0; break; }
    return 0;
}
static int prog_bytes(uint32_t a, const uint8_t *b, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (b[i] == 0xFF) continue;
        const int c = cut_now();
        if (c == 1) return -1;
        if (c == 2) { const uint8_t clear = (uint8_t)(fl[a + i] & ~b[i]); fl[a + i] &= (uint8_t)~(clear & cut_mask); return -1; }
        fl[a + i] &= b[i];
    }
    return 0;
}
static int m_hdr(void *u, uint32_t a, const uint8_t *b, uint32_t n) { (void)u; if (a + n > CF_FOTA_REC_HDR) return -9; return prog_bytes(a, b, n); }
static int n_erase_ops;
static int m_erase(void *u, uint32_t a, uint32_t len)
{
    (void)u;
    if (a < CF_FOTA_GAME_BASE || (len != 0x1000 && len != 0x10000) || (a & (len - 1))) return -9;
    n_erase_ops++;
    const int c = cut_now();
    if (c == 1) return -1;
    if (c == 2) { memset(fl + a, 0xFF, len / 2); fl[a + len / 2 + 7] = 0x5A; return -1; }   /* half done, garbage */
    memset(fl + a, 0xFF, len);
    return 0;
}
static int m_read(void *u, uint32_t a, uint8_t *b, uint32_t n) { (void)u; if (cut_hit || a + n > FL) return -1; memcpy(b, fl + a, n); return 0; }
static int m_prog(void *u, uint32_t a, const uint8_t *b, uint32_t n) { (void)u; if (a < CF_FOTA_GAME_BASE || a + n > FL) return -9; return prog_bytes(a, b, n); }
static const cf_fota_host_t H = { NULL, m_fcrc, m_hdr, m_erase, m_prog, m_read };
static const uint8_t *src_img; static uint32_t src_bad_at = 0xFFFFFFFFu;
static int m_src(void *u, uint32_t o, uint8_t *b, uint32_t n)
{
    (void)u;
    memcpy(b, src_img + o, n);
    if (src_bad_at >= o && src_bad_at < o + n) b[src_bad_at - o] ^= 1;
    return 0;
}

/* the chip at power-on: 'O' old full, 'N' new full, 'R' recovery, 0 nothing starts */
static int chip_boot(void)
{
    for (uint32_t i = 0; i + 20 <= CF_FOTA_HDR_AREA + 2; i++) {
        if (fl[i] != 0xA5 || (fl[i + 1] != 0xC3 && fl[i + 1] != 0xCB)) continue;
        const uint8_t *b = fl + i + 2;
        const uint16_t c = (uint16_t)(b[16] | b[17] << 8);
        if (c != cf_fota_crc16(b, 16)) return 0;
        const uint32_t t = (uint32_t)b[12] << 24 | (uint32_t)b[13] << 16 | (uint32_t)b[14] << 8 | b[15];
        if (t == CF_FOTA_REC_BASE) return cf_fota_crc32(0, fl + t, sizeof img_rec) == crc_rec ? 'R' : 0;
        if (t + sizeof img_old <= FL && cf_fota_crc32(0, fl + t, sizeof img_old) == crc_old) return 'O';
        if (t + sizeof img_new <= FL && cf_fota_crc32(0, fl + t, sizeof img_new) == crc_new) return 'N';
        if (t + sizeof img_big <= FL && cf_fota_crc32(0, fl + t, sizeof img_big) == crc_big) return 'B';
        return 0;
    }
    return 0;
}

/* the USB install's layout: recovery header + design, the old full design + its header at 0x780 */
static void usb_layout(void)
{
    memset(fl, 0xFF, FL);
    uint8_t h[64];
    cf_fota_header(h, CF_FOTA_REC_BASE); memcpy(fl + CF_FOTA_REC_HDR, h, 64);
    memcpy(fl + CF_FOTA_REC_BASE, img_rec, sizeof img_rec);
    cf_fota_header(h, cf_fota_full_base(sizeof img_old)); memcpy(fl + CF_FOTA_FULL_TOP, h, 64);
    memcpy(fl + cf_fota_full_base(sizeof img_old), img_old, sizeof img_old);
}
static int resume_flag;
static int install(const uint8_t *img, uint32_t size, uint32_t crc) { src_img = img; static uint8_t b4[4096]; return cf_fota_install(&H, m_src, NULL, size, crc, resume_flag, NULL, NULL, b4); }

int main(void)
{
    srand(7);
    for (size_t i = 0; i < sizeof img_old; i++) img_old[i] = (uint8_t)rand();
    for (size_t i = 0; i < sizeof img_new; i++) img_new[i] = (uint8_t)rand();
    for (size_t i = 0; i < sizeof img_rec; i++) img_rec[i] = (uint8_t)rand();
    crc_old = cf_fota_crc32(0, img_old, sizeof img_old); crc_new = cf_fota_crc32(0, img_new, sizeof img_new);
    crc_rec = cf_fota_crc32(0, img_rec, sizeof img_rec);
    for (size_t i = 0; i < sizeof img_big; i++) img_big[i] = (uint8_t)rand();
    crc_big = cf_fota_crc32(0, img_big, sizeof img_big);

    printf("header bytes\n");
    {
        uint8_t h[64];
        cf_fota_header(h, cf_fota_full_base(768531));
        static const uint8_t want[20] = { 0xA5, 0xC3, 0x06, 0, 0, 0, 0, 0x01, 0x28, 0x1B, 0x6E, 0x80, 0, 0, 0x00, 0x34, 0x40, 0x00 };
        check(cf_fota_full_base(768531) == 0x344000 && cf_fota_full_base(0xC0000) == 0x340000, "a full design's place: the top, 4 KiB aligned");
        check(!memcmp(h + 34, want, 18), "header body -> 0x344000");
        check(h[52] | h[53] << 8 ? cf_fota_crc16(h + 36, 16) == (uint16_t)(h[52] | h[53] << 8) : 0, "header crc16");
    }
    printf("layouts\n");
    {
        cf_fota_layout_t L; uint32_t gb = 0, gs = 0;
        memset(fl, 0xFF, FL);
        check(!cf_fota_scan(&H, &L) && L.kind == CF_FL_LEGACY, "blank flash: legacy");
        check(cf_fota_game_region(&L, &gb, &gs) != 0, "legacy: no game area");
        usb_layout();
        check(!cf_fota_scan(&H, &L) && L.kind == CF_FL_RF && L.live_at == 0x780 && L.next_at == 0x740 && L.used == 1 && L.free == 30, "usb layout: rf, live 0x780, 30 free");
        check(chip_boot() == 'O', "usb layout boots the full design");
        check(L.full_base == cf_fota_full_base(sizeof img_old), "the full design's place from its header");
        check(!cf_fota_game_region(&L, &gb, &gs) && gb == 0x05C000 && gb + gs == L.full_base, "game area 0x05C000 up to the full design");
        check(CF_FOTA_REC_BASE + CF_FOTA_REC_MAX == CF_FOTA_GAME_BASE, "the recovery design's place ends where the game area starts");
        memcpy(fl, fl + 0x780, 64); memset(fl + 0x780, 0xFF, 64);     /* a stock-like flash: something at 0, no recovery */
        memset(fl + CF_FOTA_REC_HDR, 0xFF, 64);
        check(!cf_fota_scan(&H, &L) && L.kind == CF_FL_LEGACY, "no recovery header: legacy");
    }
    printf("image check\n");
    {
        uint8_t f[64], l[64];
        memset(f, 0xFF, 64); memset(f + 24, 0xDE, 4);
        static const uint8_t sid[10] = { 0xA5, 0xC3, 0x06, 0, 0, 0, 0, 0x01, 0x28, 0x1B };
        memcpy(f + 34, sid, 10);
        memset(l, 0xFF, 64); static const uint8_t uc[8] = { 0x0A, 0, 0, 0, 0x13, 0x37, 0xD0, 0x0D }; memcpy(l + 10, uc, 8);
        check(cf_fota_image_ok(f, l, 768531) == 0, "a compressed 18.31 image passes");
        check(cf_fota_image_ok(f, l, 0x0D0001) != 0, "bigger than the slot: refused");
        check(cf_fota_image_ok(f, l, 0x1000) != 0, "too small: refused");
        f[41] = 0x00; check(cf_fota_image_ok(f, l, 768531) != 0, "another chip's ID: refused"); f[41] = 0x01;
        l[14] = 0; check(cf_fota_image_ok(f, l, 768531) != 0, "not this project's user code: refused");
    }
    printf("a whole update\n");
    {
        cf_fota_layout_t L;
        usb_layout();
        check(install(img_new, sizeof img_new, crc_new) == 0, "install ok");
        check(chip_boot() == 'N', "the new design boots");
        check(!cf_fota_scan(&H, &L) && L.kind == CF_FL_RF && L.live_at == 0x740 && L.used == 2 && L.free == 29, "header 0x740 live, 29 free");
        check(install(img_new, sizeof img_new, crc_new) == 0 && !cf_fota_scan(&H, &L) && L.used == 2, "again: nothing written (it is live)");
        check(install(img_old, sizeof img_old, crc_old + 1) == CF_FOTA_E_SRC && chip_boot() == 'N', "a staged copy that does not match: nothing touched");
        src_bad_at = 0x1234;
        check(install(img_old, sizeof img_old, crc_old) == CF_FOTA_E_SRC && chip_boot() == 'N', "a bit flipped in the staged copy: nothing touched");
        src_bad_at = 0xFFFFFFFFu;
        check(install(img_old, 0x0D0000 + 1, crc_old) == CF_FOTA_E_SIZE, "bigger than CF_FOTA_FULL_MAX");
        /* a bigger design: its new place must be blank game area */
        {
            cf_fota_layout_t L0; (void)cf_fota_scan(&H, &L0);
            const uint32_t nb = cf_fota_full_base(sizeof img_big);
            fl[nb + 5] = 0x42;                                   /* a game's byte where the bigger design would go */
            check(install(img_big, sizeof img_big, crc_big) == CF_FOTA_E_GAMES && chip_boot() == 'N', "a bigger design over a game: refused, nothing touched");
            fl[nb + 5] = 0xFF;
            check(install(img_big, sizeof img_big, crc_big) == 0 && chip_boot() == 'B', "over blank game area: installed");
            check(!cf_fota_scan(&H, &L) && L.full_base == nb, "the game area ends at the bigger design now");
            check(install(img_new, sizeof img_new, crc_new) == 0 && chip_boot() == 'N', "and a smaller one again");
        }
        int n = 2, e = 0;
        while (!e) { e = install((n & 1) ? img_new : img_old, (n & 1) ? sizeof img_new : sizeof img_old, (n & 1) ? crc_new : crc_old); if (!e) n++; }
        { cf_fota_layout_t Lf; (void)cf_fota_scan(&H, &Lf); check(e == CF_FOTA_E_FULL && Lf.used == 31, "31 headers used: the next update is refused (USB)"); }
        check(chip_boot() == ((n & 1) ? 'O' : 'N') || chip_boot() == 'O' || chip_boot() == 'N', "and the last one still boots");
        check(!cf_fota_scan(&H, &L) && L.kind == CF_FL_RF_FULL && L.free == 0 && L.live_at == 0, "area full, live at 0x000");
    }
    printf("power cuts\n");
    {
        /* how many ops a whole run takes */
        usb_layout(); cut_after = -1; n_ops = 0; cut_hit = 0;
        (void)install(img_new, sizeof img_new, crc_new);
        const int total = n_ops;
        printf("  %d ops in one update\n", total);
        int runs = 0, bad_boot = 0, not_done = 0, states_r = 0, states_o = 0;
        for (int k = 0; k < total; k++) {
            /* every op of the headers and the erases; every 997th byte of the design + its first and last 64 */
            const int design_from = 40, design_to = total - 140;
            if (k > design_from + 64 && k < design_to - 64 && (k % 997)) continue;
            const int masks = (k < design_from || k > design_to) ? 5 : 1;
            for (int m = 0; m < masks; m++) {
                usb_layout();
                cut_after = k; cut_mask = (uint8_t)(m == 0 ? 0xFF : m == 1 ? 0x0F : m == 2 ? 0xF0 : m == 3 ? 0x55 : 0x00);
                n_ops = 0; cut_hit = 0;
                (void)install(img_new, sizeof img_new, crc_new);
                cut_after = -1; cut_hit = 0;
                const int b = chip_boot();
                if (b == 0) { bad_boot++; if (bad_boot < 5) printf("  cut at op %d mask %02x: NOTHING boots\n", k, cut_mask); }
                if (b == 'R') states_r++;
                if (b == 'O') states_o++;
                /* the next power-on: the firmware finishes the job */
                if (install(img_new, sizeof img_new, crc_new) != 0 || chip_boot() != 'N') not_done++;
                runs++;
            }
        }
        printf("  %d cuts: %d boot the old design, %d the recovery design\n", runs, states_o, states_r);
        check(bad_boot == 0, "every cut boots the old or the recovery design");
        check(not_done == 0, "every cut is finished by the next run");
        check(states_r > 0 && states_o > 0, "both outcomes seen");
    }
    printf("power cuts, a bigger design (it moves into blank game area; the next start resumes)\n");
    {
        usb_layout(); cut_after = -1; n_ops = 0; cut_hit = 0; resume_flag = 0;
        (void)install(img_big, sizeof img_big, crc_big);
        const int total = n_ops;
        int runs = 0, bad = 0;
        for (int k = 0; k < total; k += (k < 60 || k > total - 160) ? 1 : 1499) {
            usb_layout(); cut_after = k; n_ops = 0; cut_hit = 0; cut_mask = 0x33;
            (void)install(img_big, sizeof img_big, crc_big);
            cut_after = -1; cut_hit = 0;
            const int b = chip_boot();
            if (b != 'O' && b != 'R' && b != 'B') bad++;
            resume_flag = 1;
            if (install(img_big, sizeof img_big, crc_big) != 0 || chip_boot() != 'B') bad++;
            resume_flag = 0;
            runs++;
        }
        printf("  %d cuts\n", runs);
        check(bad == 0, "bigger design: every cut bootable, every one finished by a resume");
    }
    printf("a cut while finishing (two cuts in a row)\n");
    {
        int bad = 0, runs = 0;
        for (int k1 = 0; k1 < 120; k1 += 7) for (int k2 = 0; k2 < 300; k2 += 13) {
            usb_layout();
            cut_after = k1; n_ops = 0; cut_hit = 0; cut_mask = 0x3C; (void)install(img_new, sizeof img_new, crc_new);
            cut_after = k2; n_ops = 0; cut_hit = 0; (void)install(img_new, sizeof img_new, crc_new);
            cut_after = -1; cut_hit = 0;
            if (chip_boot() == 0) bad++;
            if (install(img_new, sizeof img_new, crc_new) != 0 || chip_boot() != 'N') bad++;
            runs++;
        }
        printf("  %d double cuts\n", runs);
        check(bad == 0, "double cuts: always bootable, always finished");
    }
    printf("guards\n");
    {
        uint8_t b[64]; memset(b, 0, 64);
        check(m_hdr(NULL, CF_FOTA_REC_HDR, b, 64) != 0, "(model) the recovery header place is out of the header op's reach");
    }
    printf("\ncf_fota_test: %d ok, %d failed\n", ok_n, bad_n);
    return bad_n ? 1 : 0;
}
