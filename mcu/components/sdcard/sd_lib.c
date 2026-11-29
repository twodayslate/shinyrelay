/* sd_lib.c: lane sdcard1: the game library on the card.
 *
 * The games are .gb / .gbc files anywhere on the card (SDC_DEPTH_MAX folders deep; hidden folders,
 * the system's and ours are skipped). The library is an index on the card, /SHINY/LIBRARY.IDX: a
 * 128-byte header (count, the walk's fingerprint) then one 128-byte record per game sorted by the
 * name shown (the header title, else the file name). Opening the library never rescans: the OSD
 * reads records by number. A refresh (when a card is mounted, and after the unit itself adds or
 * deletes a game) walks the folders only (no file is opened) and compares the fingerprint of every
 * game's path, size and date; only a change rebuilds the index: every game's header read into
 * LIBRARY.NEW, sorted in passes of a few hundred (sdc_sort, bounded memory) into LIBRARY.TMP, which
 * then replaces LIBRARY.IDX (a cut in between: the TMP is taken at the next mount).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "ff.h"
#include "sd.h"
#include "sd_core.h"

static FIL *_Ix;                          /* the index, open while the card is (read by the OSD) */
static uint32_t _IxGen = ~0u;             /* the card generation it was opened on */
static uint32_t _Count;
static int _HaveIx;
static volatile int _BuildPct = -1;       /* a rebuild: 0..100, else -1 */
static uint32_t _Fp;                      /* the index's walk fingerprint */

static void ix_close(void)
{
    /* f_close only on the volume it was opened on: once the card has been unmounted (Sd_Lend, Sd_Unmount, a format:
       every one moves the generation) that FATFS is freed and its mutex deleted, and f_close would read the freed
       volume (1.1.13 RC on Unit 1: GET GAMES after a lent card came back, 'assert failed: xQueueSemaphoreTake' from
       ix_close <- SdLib_Count <- Sd_Lend). FatFs keeps nothing for a read-only file (FF_FS_LOCK 0), so free is all. */
    if (_Ix) { if (_IxGen == Sd_Generation() && Sd_Mounted()) (void)f_close(_Ix); free(_Ix); _Ix = NULL; }
    _HaveIx = 0; _Count = 0;
}
/* the index open (and its header read) for this card; 0 = there */
static int ix_open(void)
{
    if (!Sd_Mounted()) { ix_close(); _IxGen = Sd_Generation(); return -1; }
    if (_Ix && _IxGen == Sd_Generation()) return _HaveIx ? 0 : -1;
    ix_close();
    _IxGen = Sd_Generation();
    _Ix = malloc(sizeof *_Ix);
    if (!_Ix) return -1;
    FRESULT r = f_open(_Ix, SDC_INDEX, FA_READ);
    if (r == FR_NO_FILE && Sd_Writable() && f_rename(SDC_INDEX_TMP, SDC_INDEX) == FR_OK) {   /* a cut between unlink and rename */
        printf("sd: library: the finished index taken from LIBRARY.TMP\n");
        r = f_open(_Ix, SDC_INDEX, FA_READ);
    }
    UINT got = 0;
    uint32_t h[4];                              /* magic, version, count, fingerprint (sdc_idx_hdr_t) */
    if (r != FR_OK || f_read(_Ix, h, sizeof h, &got) != FR_OK || got != sizeof h || h[0] != SDC_IDX_MAGIC ||
        h[1] != SDC_IDX_VERSION || f_size(_Ix) < (FSIZE_t)SDC_REC_SIZE * (1u + h[2])) {
        if (r == FR_OK) (void)f_close(_Ix);
        free(_Ix); _Ix = NULL;
        return -1;
    }
    _Count = h[2]; _Fp = h[3];
    _HaveIx = 1;
    return 0;
}

/* (the OSD's calls: never blocked behind a rebuild; -2 = busy, try again) */
int SdLib_Count(void)
{
    if (!Sd_TryLock(30)) return -2;
    const int r = ix_open() == 0 ? (int)_Count : -1;
    Sd_Unlock();
    return r;
}
int SdLib_Building(void) { return _BuildPct; }
int SdLib_Get(uint32_t i, sdc_rec_t *rec)
{
    if (!Sd_TryLock(30)) return -2;
    int r = -1;
    UINT got = 0;
    if (ix_open() == 0 && i < _Count && f_lseek(_Ix, (FSIZE_t)SDC_REC_SIZE * (1u + i)) == FR_OK &&
        f_read(_Ix, rec, sizeof *rec, &got) == FR_OK && got == sizeof *rec) {
        rec->title[SDC_NAME_LEN - 1] = 0; rec->path[SDC_PATH_MAX - 1] = 0;
        r = 0;
    }
    Sd_Unlock();
    return r;
}
/* the record of a path (-1 none) */
int SdLib_Find(const char *path)
{
    Sd_Lock();
    const int n = ix_open() == 0 ? (int)_Count : 0;
    sdc_rec_t r;
    int at = -1;
    for (int i = 0; i < n && at < 0; i++) if (SdLib_Get((uint32_t)i, &r) == 0 && !strcmp(r.path, path)) at = i;
    Sd_Unlock();
    return at;
}

/* ---- the walk: every game file, depth first, folders in directory order */
typedef struct {
    char path[260];
    FF_DIR dir[SDC_DEPTH_MAX + 1];
    uint16_t plen[SDC_DEPTH_MAX + 1];
    FILINFO fi;
} walk_t;
typedef int (*walk_fn)(void *u, const char *path, const FILINFO *fi);
static int walk(walk_t *w, walk_fn fn, void *u, uint32_t *too_long)
{
    int d = 0;
    snprintf(w->path, sizeof w->path, "/");
    w->plen[0] = 0;
    if (f_opendir(&w->dir[0], "/") != FR_OK) return -1;
    int r = 0;
    while (d >= 0) {
        const FRESULT fr = f_readdir(&w->dir[d], &w->fi);
        if (fr != FR_OK) { r = -1; break; }
        if (!w->fi.fname[0]) {                               /* this folder is done */
            (void)f_closedir(&w->dir[d]);
            d--;
            if (d >= 0) w->path[w->plen[d]] = 0;
            continue;
        }
        if (w->fi.fattrib & (AM_HID | AM_SYS)) continue;
        const size_t base = w->plen[d];
        const size_t nl = strlen(w->fi.fname);
        if (w->fi.fattrib & AM_DIR) {
            if (d >= SDC_DEPTH_MAX || sdc_skip_dir(w->fi.fname) || base + 1 + nl + 1 >= sizeof w->path) continue;
            w->path[base] = '/';
            memcpy(w->path + base + 1, w->fi.fname, nl + 1);
            if (f_opendir(&w->dir[d + 1], w->path) != FR_OK) { w->path[base] = 0; continue; }
            d++;
            w->plen[d] = (uint16_t)(base + 1 + nl);
            continue;
        }
        if (!sdc_is_game_name(w->fi.fname)) continue;
        if (base + 1 + nl + 1 > SDC_PATH_MAX) { if (too_long) (*too_long)++; continue; }
        w->path[base] = '/';
        memcpy(w->path + base + 1, w->fi.fname, nl + 1);
        r = fn(u, w->path, &w->fi);
        w->path[base] = 0;
        if (r) break;
    }
    while (d >= 0) (void)f_closedir(&w->dir[d--]);
    return r;
}

typedef struct { uint32_t fp, n; FIL *out; uint8_t *hb; uint32_t skipped, done, total; } build_t;
static int fp_fn(void *u, const char *path, const FILINFO *fi)
{
    build_t *b = u;
    b->fp = sdc_fp_add(b->fp, path, (uint32_t)fi->fsize, (uint32_t)fi->fdate << 16 | fi->ftime);
    b->n++;
    return b->n > SDC_MAX_GAMES ? 1 : 0;
}
static int rec_fn(void *u, const char *path, const FILINFO *fi)
{
    build_t *b = u;
    FIL f;
    UINT got = 0;
    sdc_hdr_t h;
    memset(&h, 0, sizeof h);
    int ok = -1;
    if (f_open(&f, path, FA_READ) == FR_OK) {
        if (f_read(&f, b->hb, 0x150, &got) == FR_OK && got == 0x150) ok = sdc_hdr_parse(b->hb, (uint32_t)fi->fsize, &h) == 0 ? 0 : 1;
        (void)f_close(&f);
    }
    if (ok < 0) { b->skipped++; return 0; }               /* (not readable, or shorter than a header) */
    sdc_rec_t r;
    sdc_rec_make(&r, path, (uint32_t)fi->fsize, (uint32_t)fi->fdate << 16 | fi->ftime, &h, ok);
    UINT w = 0;
    if (f_write(b->out, &r, sizeof r, &w) != FR_OK || w != sizeof r) return -1;
    b->n++;
    b->done++;
    if (b->total) _BuildPct = (int)(10u + (uint64_t)b->done * 70u / b->total);
    return b->n >= SDC_MAX_GAMES ? 1 : 0;
}

/* the sort's reads: LIBRARY.NEW in order, a few KiB at a time */
typedef struct { FIL *in, *out; uint8_t *buf; uint32_t at, have, n; } sort_t;
#define SORT_BUF 2048u
static int sort_get(void *u, uint32_t i, char t[17])
{
    sort_t *s = u;
    if (i < s->at || i >= s->at + s->have) {
        UINT got = 0;
        s->at = i;
        const uint32_t want = (s->n - i) * SDC_REC_SIZE < SORT_BUF ? (s->n - i) * SDC_REC_SIZE : SORT_BUF;
        if (f_lseek(s->in, (FSIZE_t)i * SDC_REC_SIZE) != FR_OK || f_read(s->in, s->buf, want, &got) != FR_OK || got < SDC_REC_SIZE) return -1;
        s->have = got / SDC_REC_SIZE;
    }
    memcpy(t, s->buf + (i - s->at) * SDC_REC_SIZE, 17);
    t[16] = 0;
    return 0;
}
static int sort_emit(void *u, uint32_t i)
{
    sort_t *s = u;
    sdc_rec_t r;
    UINT got = 0, w = 0;
    const FSIZE_t keep = f_tell(s->in);
    if (f_lseek(s->in, (FSIZE_t)i * SDC_REC_SIZE) != FR_OK || f_read(s->in, &r, sizeof r, &got) != FR_OK || got != sizeof r) return -1;
    (void)f_lseek(s->in, keep);
    s->have = 0;                                          /* (the read moved the window; the next get reads again) */
    return f_write(s->out, &r, sizeof r, &w) == FR_OK && w == sizeof r ? 0 : -1;
}

static int rebuild(uint32_t fp, uint32_t total)
{
    const int64_t t0 = esp_timer_get_time();
    int rc = -1;
    build_t b = { .fp = fp, .total = total };
    sort_t s = { 0 };
    walk_t *w = malloc(sizeof *w);
    FIL *in = malloc(sizeof *in), *out = malloc(sizeof *out);
    b.hb = heap_caps_malloc(SORT_BUF, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    uint32_t too_long = 0, passes = 0;
    if (!w || !in || !out || !b.hb) goto done;
    _BuildPct = 10;
    if (f_open(out, SDC_UNSORTED, FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK) goto done;
    b.out = out;
    const int wr = walk(w, rec_fn, &b, &too_long);
    free(w); w = NULL;
    if (wr < 0 || f_close(out) != FR_OK) goto done;
    /* sort: LIBRARY.NEW -> LIBRARY.TMP (the header first, then the records in order) */
    if (f_open(in, SDC_UNSORTED, FA_READ) != FR_OK) goto done;
    if (f_open(out, SDC_INDEX_TMP, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) { (void)f_close(in); goto done; }
    sdc_idx_hdr_t h;
    memset(&h, 0, sizeof h);
    h.magic = 0; h.version = SDC_IDX_VERSION; h.count = b.n; h.fingerprint = fp; h.too_long = too_long; h.skipped = b.skipped;
    UINT wn = 0;
    int ok = f_write(out, &h, sizeof h, &wn) == FR_OK && wn == sizeof h;
    _BuildPct = 85;
    /* the sort's work: as many keys as the heap gives (at least 32, at most 512) */
    uint32_t cap = (esp_get_free_heap_size() > 30000u ? (esp_get_free_heap_size() - 24000u) : 640u) / sizeof(sdc_key_t);
    if (cap > 512) cap = 512;
    if (cap < 32) cap = 32;
    sdc_key_t *work = NULL;
    while (!work && cap >= 32) { work = malloc(cap * sizeof *work); if (!work) cap /= 2; }
    s.in = in; s.out = out; s.buf = b.hb; s.n = b.n; s.at = 0; s.have = 0;
    if (ok && work) ok = sdc_sort(b.n, sort_get, sort_emit, &s, work, cap, &passes) == 0;
    else ok = 0;
    free(work);
    h.magic = SDC_IDX_MAGIC;
    h.built_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    if (ok) ok = f_lseek(out, 0) == FR_OK && f_write(out, &h, sizeof h, &wn) == FR_OK && wn == sizeof h;   /* the magic last: a cut leaves no index that looks whole */
    if (f_close(out) != FR_OK) ok = 0;
    (void)f_close(in);
    if (!ok) goto done;
    ix_close();
    (void)f_unlink(SDC_INDEX);
    if (f_rename(SDC_INDEX_TMP, SDC_INDEX) != FR_OK) goto done;
    (void)f_unlink(SDC_UNSORTED);
    rc = 0;
    printf("sd: library: %lu games indexed in %lu ms (%lu sort passes of %lu; %lu not readable, %lu with too long a path)\n", (unsigned long)b.n,
           (unsigned long)h.built_ms, (unsigned long)passes, (unsigned long)cap, (unsigned long)b.skipped, (unsigned long)too_long);
done:
    free(w); free(in); free(out); heap_caps_free(b.hb);
    _BuildPct = -1;
    _IxGen = ~0u;
    return rc;
}

/* the library up to date with the card (the walk; a rebuild only when it changed). 0 = an index, 1 = rebuilt */
int SdLib_Refresh(int force)
{
    Sd_Lock();
    if (!Sd_Mounted()) { Sd_Unlock(); return -1; }
    const int64_t t0 = esp_timer_get_time();
    walk_t *w = malloc(sizeof *w);
    if (!w) { Sd_Unlock(); return -2; }
    build_t b = { .fp = sdc_fp_start() };
    uint32_t too_long = 0;
    _BuildPct = 0;
    const int wr = walk(w, fp_fn, &b, &too_long);
    free(w);
    const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    if (wr < 0) { _BuildPct = -1; Sd_Unlock(); printf("sd: library: the card cannot be read\n"); (void)Sd_Present(); return -3; }
    const int have = ix_open() == 0;
    if (have && !force && _Fp == b.fp) {
        printf("sd: library: %lu games, unchanged (walk %lu ms)\n", (unsigned long)_Count, (unsigned long)ms);
        _BuildPct = -1;
        Sd_Unlock();
        return 0;
    }
    if (!Sd_Writable()) {                                 /* a read-only card keeps the index it has (or none) */
        printf("sd: library: the card changed but is read only: %s\n", have ? "the old index is used" : "no index");
        _BuildPct = -1;
        Sd_Unlock();
        return have ? 0 : -4;
    }
    printf("sd: library: %lu game files (walk %lu ms): %s\n", (unsigned long)b.n, (unsigned long)ms, have ? "changed, indexing again" : "indexing");
    const int r = rebuild(b.fp, b.n);
    Sd_Unlock();
    return r == 0 ? 1 : -5;
}
void SdLib_Forget(void) { Sd_Lock(); ix_close(); _IxGen = ~0u; Sd_Unlock(); }
