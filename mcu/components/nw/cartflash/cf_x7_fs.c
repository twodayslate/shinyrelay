#include "cf_x7_fs.h"
#include "ff.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <strings.h>
#if FF_VOLUMES < 2
#error "The X7 destination requires CONFIG_FATFS_VOLUME_COUNT=2 or greater"
#endif

typedef struct meta
{
    struct meta *next;
    uint32_t lba;
    uint8_t phase, before[512], after[512];
} meta_t;
typedef struct extent
{
    struct extent *next;
    uint32_t lba, count, offset;
} extent_t;
struct cf_x7_fs
{
    cf_x7_io_t io;
    FATFS volume;
    meta_t *meta;
    extent_t *data;
    uint32_t base, fat, data_lba, fatsz, clusters, spc, nfats, root;
    uint32_t *owned, owned_n, owned_cap;
    uint32_t source_off, source_len, meta_n;
    const uint8_t *source_buf;
    uint8_t boot[512];
    uint32_t fat_cache_lba[4], fat_cache_next;
    uint8_t fat_cache[4][512];
    const char *error;
    char name[128], save[128];
    uint32_t rom_size, save_size;
    int mounted, live, failed;
};
static cf_x7_fs_t *active;
static uint32_t u32(const uint8_t *b)
{
    return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static unsigned u16(const uint8_t *b) { return b[0] | b[1] << 8; }
static int fail(cf_x7_fs_t *f, const char *why)
{
    if (!f->error)
        f->error = why;
    f->failed = 1;
    return -1;
}
static meta_t *find(cf_x7_fs_t *f, uint32_t lba)
{
    for (meta_t *m = f->meta; m; m = m->next)
        if (m->lba == lba)
            return m;
    return NULL;
}
static int raw(cf_x7_fs_t *f, uint32_t lba, uint8_t *b)
{
    return lba >= f->io.sectors || f->io.read(f->io.user, lba, b) ? fail(f, "X7 READ FAILED") : 0;
}
static int original(cf_x7_fs_t *f, uint32_t lba, uint8_t *b)
{
    meta_t *m = find(f, lba);
    if (m)
    {
        memcpy(b, m->before, 512);
        return 0;
    }
    return raw(f, lba, b);
}
int cf_x7_fs_read(uint32_t lba, uint8_t *b, unsigned n)
{
    cf_x7_fs_t *f = active;
    if (!f || f->failed || lba >= f->io.sectors || n > f->io.sectors - lba)
        return -1;
    for (unsigned i = 0; i < n; i++, b += 512, lba++)
    {
        meta_t *m = f->live ? NULL : find(f, lba);
        if (m)
        {
            memcpy(b, m->after, 512);
            continue;
        }
        extent_t *e = f->live ? NULL : f->data;
        while (e && !(lba >= e->lba && lba - e->lba < e->count))
            e = e->next;
        if (e)
        {
            if (f->io.source(f->io.user, e->offset + (lba - e->lba) * 512, b, 512))
                return fail(f, "X7 SOURCE READ FAILED");
        }
        else if (raw(f, lba, b))
            return -1;
    }
    return 0;
}
static int fat_original(cf_x7_fs_t *f, uint32_t cluster, uint32_t *value)
{
    uint8_t b[512];
    uint32_t l = f->fat + cluster / 128;
    if (cluster >= f->clusters + 2)
        return fail(f, "X7 INVALID FAT");
    for (unsigned i = 0; i < 4; i++)
        if (f->fat_cache_lba[i] == l)
        {
            *value = u32(f->fat_cache[i] + (cluster % 128) * 4) & 0x0fffffff;
            return 0;
        }
    unsigned slot = f->fat_cache_next++ % 4;
    uint8_t *a = f->fat_cache[slot];
    f->fat_cache_lba[slot] = 0;
    if (cluster >= f->clusters + 2 || original(f, l, a))
        return fail(f, "X7 INVALID FAT");
    for (uint32_t i = 1; i < f->nfats; i++)
        if (original(f, l + i * f->fatsz, b) || memcmp(a, b, 512))
            return fail(f, "X7 FAT COPIES DIFFER");
    f->fat_cache_lba[slot] = l;
    *value = u32(a + (cluster % 128) * 4) & 0x0fffffff;
    return 0;
}
int cf_x7_fs_write(uint32_t lba, const uint8_t *b, unsigned n)
{
    cf_x7_fs_t *f = active;
    if (!f || f->failed || f->live || lba >= f->io.sectors || n > f->io.sectors - lba)
        return -1;
    for (unsigned i = 0; i < n; i++, lba++, b += 512)
    {
        uint32_t entry = 1;
        uint8_t phase = lba < f->fat ? 3 : lba < f->data_lba ? 1 : 2;
        if (lba >= f->data_lba)
        {
            if (fat_original(f, (lba - f->data_lba) / f->spc + 2, &entry))
                return -1;
            if (!entry)
                phase = 0;
        }
        if (phase == 3 && lba != f->base + u16(f->boot + 48) &&
            lba != f->base + u16(f->boot + 50) + u16(f->boot + 48))
            return fail(f, "X7 BOOT WRITE REFUSED");
        meta_t *m = find(f, lba);
        /* An extent is immutable. Never schedule the same data LBA twice. */
        for (extent_t *e = f->data; e; e = e->next)
            if (lba >= e->lba && lba - e->lba < e->count)
            {
                uint8_t previous[512];
                if (f->io.source(f->io.user, e->offset + (lba - e->lba) * 512, previous, 512) ||
                    memcmp(previous, b, 512))
                    return fail(f, "X7 DATA PLAN OVERLAP");
                goto next_sector;
            }
        int tagged = 0;
        if (!m && phase == 0 && f->source_buf)
            for (uint32_t off = 0; off + 512 <= f->source_len; off += 512)
            {
                if (memcmp(b, f->source_buf + off, 512))
                    continue;
                extent_t *e = f->data;
                while (e && !(e->lba + e->count == lba &&
                              e->offset + e->count * 512 == f->source_off + off))
                    e = e->next;
                if (e)
                    e->count++;
                else
                {
                    e = calloc(1, sizeof *e);
                    if (!e)
                        return fail(f, "X7 PLAN OUT OF MEMORY");
                    e->lba = lba;
                    e->count = 1;
                    e->offset = f->source_off + off;
                    e->next = f->data;
                    f->data = e;
                }
                tagged = 1;
                break;
            }
        if (tagged)
            continue;
        if (!m)
        {
            if (f->meta_n >= 192)
                return fail(f, "X7 PLAN TOO FRAGMENTED");
            m = calloc(1, sizeof *m);
            if (!m)
                return fail(f, "X7 PLAN OUT OF MEMORY");
            m->lba = lba;
            m->phase = phase;
            if (raw(f, lba, m->before))
            {
                free(m);
                return -1;
            }
            m->next = f->meta;
            f->meta = m;
            f->meta_n++;
        }
        memcpy(m->after, b, 512);
    next_sector:;
    }
    return 0;
}
uint32_t cf_x7_fs_sectors(void) { return active ? active->io.sectors : 0; }
static int claim(cf_x7_fs_t *f, uint32_t first, uint32_t size)
{
    uint32_t count = 0;
    if (!first)
        return size ? fail(f, "X7 FILE CHAIN TRUNCATED") : 0;
    while (first < 0x0ffffff8)
    {
        if (first < 2 || first >= f->clusters + 2)
            return fail(f, "X7 INVALID FILE CHAIN");
        for (uint32_t i = 0; i < f->owned_n; i++)
            if (f->owned[i] == first)
                return fail(f, "X7 CROSS LINK OR LOOP");
        if (f->owned_n == f->owned_cap)
        {
            if (f->owned_cap >= 32768)
                return fail(f, "X7 AUDIT TOO LARGE");
            uint32_t cap = f->owned_cap ? f->owned_cap * 2 : 256;
            uint32_t *p = realloc(f->owned, cap * sizeof *p);
            if (!p)
                return fail(f, "X7 AUDIT OUT OF MEMORY");
            f->owned = p;
            f->owned_cap = cap;
        }
        f->owned[f->owned_n++] = first;
        count++;
        if (fat_original(f, first, &first))
            return -1;
    }
    return (uint64_t)count * f->spc * 512 < size ? fail(f, "X7 FILE CHAIN TRUNCATED") : 0;
}
static int audit(cf_x7_fs_t *f, const char *path, unsigned depth)
{
    if (depth > 8)
        return fail(f, "X7 DIRECTORY TOO DEEP");
    FF_DIR *d = calloc(1, sizeof *d);
    FILINFO *fi = calloc(1, sizeof *fi);
    FIL *file = calloc(1, sizeof *file);
    char *child = malloc(300);
    if (!d || !fi || !file || !child)
    {
        free(d);
        free(fi);
        free(file);
        free(child);
        return fail(f, "X7 AUDIT OUT OF MEMORY");
    }
    int rc = -1;
    if (f_opendir(d, path) != FR_OK)
    {
        fail(f, "X7 DIRECTORY READ FAILED");
        goto done;
    }
    if (claim(f, d->obj.sclust, 0))
        goto close;
    for (;;)
    {
        if (f_readdir(d, fi) != FR_OK)
        {
            fail(f, "X7 DIRECTORY READ FAILED");
            goto close;
        }
        if (!fi->fname[0])
            break;
        if (!strcmp(fi->fname, ".") || !strcmp(fi->fname, ".."))
            continue;
        if (snprintf(child, 300, "%s/%s", path, fi->fname) >= 300)
        {
            fail(f, "X7 PATH TOO LONG");
            goto close;
        }
        if (fi->fattrib & AM_DIR)
        {
            if (audit(f, child, depth + 1))
                goto close;
        }
        else
        {
            if (f_open(file, child, FA_READ) != FR_OK)
            {
                fail(f, "X7 FILE READ FAILED");
                goto close;
            }
            const int e = claim(f, file->obj.sclust, (uint32_t)file->obj.objsize);
            f_close(file);
            if (e)
                goto close;
        }
    }
    rc = 0;
close:
    f_closedir(d);
done:
    free(child);
    free(file);
    free(fi);
    free(d);
    return rc;
}
cf_x7_fs_t *cf_x7_fs_open(const cf_x7_io_t *io)
{
    if (active || !io || !io->read || !io->write || !io->source || !io->begin || !io->journal)
        return NULL;
    cf_x7_fs_t *f = calloc(1, sizeof *f);
    if (!f)
        return NULL;
    f->io = *io;
    active = f;
    uint8_t b[512], copy[512];
    if (raw(f, 0, b))
        return f;
    if (b[510] != 0x55 || b[511] != 0xaa)
    {
        fail(f, "X7 NEEDS MBR FAT32");
        return f;
    }
    unsigned parts = 0;
    uint32_t partsize = 0;
    for (unsigned i = 446; i < 510; i += 16)
        if (b[i + 4] == 0x0b || b[i + 4] == 0x0c)
        {
            parts++;
            f->base = u32(b + i + 8);
            partsize = u32(b + i + 12);
        }
    if (parts != 1 || !f->base || f->base >= io->sectors || partsize > io->sectors - f->base)
    {
        fail(f, "X7 NEEDS ONE FAT32 VOLUME");
        return f;
    }
    if (raw(f, f->base, f->boot))
        return f;
    memcpy(b, f->boot, 512);
    f->spc = b[13];
    f->nfats = b[16];
    f->fatsz = u32(b + 36);
    f->root = u32(b + 44);
    uint32_t reserved = u16(b + 14), total = u32(b + 32);
    if (u16(b + 11) != 512 || b[510] != 0x55 || b[511] != 0xaa || u16(b + 17) || u16(b + 22) ||
        u16(b + 40) || u16(b + 42) || !reserved || !f->fatsz || f->nfats != 2 || !f->spc ||
        (f->spc & (f->spc - 1)) || f->spc > 128 || !total || total > partsize ||
        (uint64_t)reserved + 2ull * f->fatsz >= total)
    {
        fail(f, "X7 UNSUPPORTED FAT32");
        return f;
    }
    f->fat = f->base + reserved;
    f->data_lba = f->fat + f->nfats * f->fatsz;
    f->clusters = (total - (f->data_lba - f->base)) / f->spc;
    if (f->clusters < 65525 || f->clusters >= 0x0ffffff5 ||
        f->clusters + 2 > (uint64_t)f->fatsz * 128 || f->root < 2 || f->root >= f->clusters + 2 ||
        !u16(b + 50) || u16(b + 50) >= reserved || !u16(b + 48) || u16(b + 48) >= reserved ||
        u16(b + 50) + u16(b + 48) >= reserved)
    {
        fail(f, "X7 INVALID FAT32 LAYOUT");
        return f;
    }
    if (raw(f, f->base + u16(b + 50), copy))
        return f;
    if (memcmp(b, copy, 71) || memcmp(b + 82, copy + 82, 430))
    {
        fail(f, "X7 BOOT COPIES DIFFER");
        return f;
    }
    uint32_t flags;
    if (fat_original(f, 1, &flags))
        return f;
    if (!(flags & 0x04000000))
    {
        fail(f, "X7 FILESYSTEM NEEDS CHECK");
        return f;
    }
    if (f_mount(&f->volume, "1:", 1) != FR_OK)
    {
        fail(f, "X7 FAT32 MOUNT FAILED");
        return f;
    }
    f->mounted = 1;
    if (f->volume.fs_type != FS_FAT32)
    {
        fail(f, "X7 REQUIRES FAT32");
        return f;
    }
    if (audit(f, "1:", 0))
        return f;
    free(f->owned);
    f->owned = NULL;
    f->owned_cap = f->owned_n = 0;
    return f;
}
static int exists(const char *path)
{
    FILINFO info;
    FRESULT r = f_stat(path, &info);
    return r == FR_NO_FILE ? 0 : r == FR_OK ? 1 : -1;
}
static int put(cf_x7_fs_t *f, const char *path, uint32_t offset, uint32_t len)
{
    FIL *file = calloc(1, sizeof *file);
    uint8_t *b = malloc(1024);
    int e = -1;
    if (!file || !b)
    {
        fail(f, "X7 PLAN OUT OF MEMORY");
        goto done;
    }
    if (f_open(file, path, FA_WRITE | FA_CREATE_NEW) != FR_OK)
    {
        fail(f, "X7 CANNOT CREATE FILE");
        goto done;
    }
    for (uint32_t off = 0; off < len;)
    {
        uint32_t n = len - off < 1024 ? len - off : 1024;
        UINT written = 0;
        if (f->io.source(f->io.user, offset + off, b, n))
        {
            fail(f, "X7 SOURCE READ FAILED");
            break;
        }
        f->source_off = offset + off;
        f->source_buf = b;
        f->source_len = n;
        if (f_write(file, b, n, &written) != FR_OK || written != n)
        {
            fail(f, "X7 FILE PLAN FAILED");
            break;
        }
        off += n;
    }
    if (f_close(file) != FR_OK)
        fail(f, "X7 FILE PLAN FAILED");
    f->source_buf = NULL;
    f->source_len = 0;
    e = f->failed ? -1 : 0;
done:
    free(b);
    free(file);
    return e;
}
int cf_x7_fs_plan(cf_x7_fs_t *f, const char *name, uint32_t rom_size, uint32_t save_size,
                  int save_only)
{
    if (!f || f->failed || f->live || f->name[0])
        return -1;
    if (!name || strlen(name) > 60 || !name[0] || name[0] == '.' || name[0] == ' ')
        return fail(f, "X7 INVALID FILE NAME");
    for (const char *p = name; *p; p++)
        if ((unsigned char)*p < 32 || (unsigned char)*p > 126 || strchr("/\\:*?\"<>|", *p))
            return fail(f, "X7 INVALID FILE NAME");
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name ||
        (save_only ? strcasecmp(dot, ".sav") && strcasecmp(dot, ".srm")
                   : strcasecmp(dot, ".gb") && strcasecmp(dot, ".gbc")))
        return fail(f, "X7 INVALID FILE TYPE");
    if (!rom_size || rom_size > 0x400000 || save_size > 131072)
        return fail(f, "X7 FILE TOO LARGE");
    char stem[64];
    snprintf(stem, sizeof stem, "%.*s", (int)(dot - name), name);
    int selected = 0;
    for (unsigned version = 0; version < 1000; version++)
    {
        char base[80];
        if (version)
            snprintf(base, sizeof base, "%s (%u)", stem, version);
        else
            snprintf(base, sizeof base, "%s", stem);
        snprintf(f->name, sizeof f->name, "1:/%s/%s%s", save_only ? "GBCSYS/SAVE" : "Games", base,
                 save_only ? ".srm" : dot);
        snprintf(f->save, sizeof f->save, "1:/GBCSYS/SAVE/%s.srm", base);
        int a = exists(f->name), b = save_size ? exists(f->save) : 0;
        if (a < 0 || b < 0)
            return fail(f, "X7 DIRECTORY NOT AVAILABLE");
        if (!a && !b)
        {
            selected = 1;
            break;
        }
    }
    if (!selected)
        return fail(f, "X7 NO FREE FILE NAME");
    f->rom_size = rom_size;
    f->save_size = save_size;
    if (put(f, f->name, 0, rom_size))
        return -1;
    if (save_size && put(f, f->save, rom_size, save_size))
        return -1;
    /* Keep the mounted dirty flag exactly as handed over, even when FatFs's
     * housekeeping wants to rewrite FAT[1]. Preserve every unrelated bit. */
    for (meta_t *m = f->meta; m; m = m->next)
        for (uint32_t i = 0; i < f->nfats; i++)
            if (m->lba == f->fat + i * f->fatsz)
                memcpy(m->after + 4, m->before + 4, 4);
    return f->failed ? -1 : 0;
}
static int verify_file(cf_x7_fs_t *f, const char *name, uint32_t offset, uint32_t len)
{
    FIL *file = calloc(1, sizeof *file);
    uint8_t *b = malloc(1024);
    int e = -1;
    if (!file || !b)
    {
        fail(f, "X7 VERIFY OUT OF MEMORY");
        goto done;
    }
    if (f_open(file, name, FA_READ) != FR_OK)
    {
        fail(f, "X7 VERIFY OPEN FAILED");
        goto done;
    }
    if (f_size(file) != len)
    {
        fail(f, "X7 FILE SIZE DIFFERS");
        goto close;
    }
    for (uint32_t off = 0; off < len;)
    {
        uint32_t n = len - off < 512 ? len - off : 512;
        UINT got = 0;
        if (f_read(file, b, n, &got) != FR_OK || got != n ||
            f->io.source(f->io.user, offset + off, b + 512, n) || memcmp(b, b + 512, n))
        {
            fail(f, "X7 FILE VERIFY FAILED");
            goto close;
        }
        off += n;
    }
    e = 0;
close:
    f_close(file);
done:
    free(b);
    free(file);
    return e;
}
int cf_x7_fs_commit(cf_x7_fs_t *f)
{
    if (!f || f->failed || !f->name[0] || f->live)
        return -1;
    uint8_t *b = malloc(1024);
    if (!b)
        return fail(f, "X7 COMMIT OUT OF MEMORY");
    uint32_t records = 0, total = 0, done = 0;
    for (meta_t *m = f->meta; m; m = m->next)
        if (memcmp(m->before, m->after, 512))
        {
            if (raw(f, m->lba, b) || memcmp(b, m->before, 512))
            {
                free(b);
                return fail(f, "X7 CARD CHANGED");
            }
            if (f->io.journal(f->io.user, records++, m->lba, m->before))
            {
                free(b);
                return fail(f, "X7 JOURNAL FAILED");
            }
            total++;
        }
    for (extent_t *e = f->data; e; e = e->next)
        total += e->count;
    if (f->io.begin(f->io.user, records))
    {
        free(b);
        return fail(f, "X7 JOURNAL COMMIT FAILED");
    }
    /* Publish data, FAT, directory, FSInfo in that order. Each callback write
     * is submitted once. A failed/uncertain write stops without rollback/reset. */
    for (extent_t *e = f->data; e; e = e->next)
        for (uint32_t i = 0; i < e->count; i++)
        {
            if (f->io.source(f->io.user, e->offset + i * 512, b, 512) ||
                f->io.write(f->io.user, e->lba + i, b) || raw(f, e->lba + i, b + 512) ||
                memcmp(b, b + 512, 512))
            {
                free(b);
                return fail(f, "X7 WRITE STOPPED");
            }
            if (f->io.progress)
                f->io.progress(f->io.user, ++done, total);
        }
    for (unsigned phase = 0; phase < 4; phase++)
        for (meta_t *m = f->meta; m; m = m->next)
            if (m->phase == phase && memcmp(m->before, m->after, 512))
            {
                if (f->io.write(f->io.user, m->lba, m->after) || raw(f, m->lba, b) ||
                    memcmp(b, m->after, 512))
                {
                    free(b);
                    return fail(f, "X7 WRITE STOPPED");
                }
                if (f->io.progress)
                    f->io.progress(f->io.user, ++done, total);
            }
    free(b);
    f->live = 1;
    f_unmount("1:");
    f->mounted = 0;
    if (f_mount(&f->volume, "1:", 1) != FR_OK)
        return fail(f, "X7 VERIFY MOUNT FAILED");
    f->mounted = 1;
    return verify_file(f, f->name, 0, f->rom_size) ||
                   (f->save_size && verify_file(f, f->save, f->rom_size, f->save_size))
               ? -1
               : 0;
}
const char *cf_x7_fs_error(const cf_x7_fs_t *f)
{
    return f ? (f->error ? f->error : "") : "X7 OUT OF MEMORY";
}
const char *cf_x7_fs_name(const cf_x7_fs_t *f) { return f ? f->name : ""; }
void cf_x7_fs_close(cf_x7_fs_t *f)
{
    if (!f)
        return;
    if (f->mounted)
        f_unmount("1:");
    while (f->meta)
    {
        meta_t *m = f->meta;
        f->meta = m->next;
        free(m);
    }
    while (f->data)
    {
        extent_t *e = f->data;
        f->data = e->next;
        free(e);
    }
    free(f->owned);
    if (active == f)
        active = NULL;
    free(f);
}
