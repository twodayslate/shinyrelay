/* Actual production FAT32 planner + firmware FatFs, with faultable disk I/O. */
#include "cf_x7_fs.h"
#include "ff.h"
#include "diskio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
static FILE *image;
static uint8_t *payload;
static uint32_t sectors, payload_size, writes, records;
static int cut = -1;
static struct
{
    uint32_t lba;
    uint8_t before[512];
} journal[192];
static int read_(void *u, uint32_t lba, uint8_t *b)
{
    (void)u;
    return lba >= sectors || fseek(image, (long)lba * 512, SEEK_SET) ||
           fread(b, 512, 1, image) != 1;
}
static int write_(void *u, uint32_t lba, const uint8_t *b)
{
    (void)u;
    assert(records);
    if ((int)writes == cut)
    {
        assert(!fseek(image, (long)lba * 512, SEEK_SET));
        assert(fwrite(b, 213, 1, image) == 1);
        fflush(image);
        writes++;
        return -1;
    }
    writes++;
    return fseek(image, (long)lba * 512, SEEK_SET) || fwrite(b, 512, 1, image) != 1;
}
static int source_(void *u, uint32_t off, uint8_t *b, uint32_t n)
{
    (void)u;
    if (off > payload_size || n > payload_size - off)
        return -1;
    memcpy(b, payload + off, n);
    return 0;
}
static int journal_(void *u, uint32_t i, uint32_t lba, const uint8_t *b)
{
    (void)u;
    assert(i < 192);
    journal[i].lba = lba;
    memcpy(journal[i].before, b, 512);
    return 0;
}
static int begin_(void *u, uint32_t n)
{
    (void)u;
    assert(writes == 0);
    records = n;
    return 0;
}
DSTATUS ff_disk_initialize(BYTE p) { return p == 1 ? 0 : STA_NOINIT; }
DSTATUS ff_disk_status(BYTE p) { return p == 1 ? 0 : STA_NOINIT; }
DRESULT ff_disk_read(BYTE p, BYTE *b, LBA_t lba, UINT n)
{
    return p == 1 && !cf_x7_fs_read(lba, b, n) ? RES_OK : RES_ERROR;
}
DRESULT ff_disk_write(BYTE p, const BYTE *b, LBA_t lba, UINT n)
{
    return p == 1 && !cf_x7_fs_write(lba, b, n) ? RES_OK : RES_ERROR;
}
DRESULT ff_disk_ioctl(BYTE p, BYTE c, void *b)
{
    if (p != 1)
        return RES_PARERR;
    if (c == CTRL_SYNC)
        return RES_OK;
    if (c == GET_SECTOR_COUNT)
    {
        *(LBA_t *)b = sectors;
        return RES_OK;
    }
    if (c == GET_BLOCK_SIZE)
    {
        *(DWORD *)b = 1;
        return RES_OK;
    }
    return RES_PARERR;
}
void *ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void *p) { free(p); }
int ff_mutex_create(int v)
{
    (void)v;
    return 1;
}
void ff_mutex_delete(int v) { (void)v; }
int ff_mutex_take(int v)
{
    (void)v;
    return 1;
}
void ff_mutex_give(int v) { (void)v; }
const PARTITION VolToPart[2] = {{0, 0}, {1, 0}};
int main(int argc, char **argv)
{
    assert(argc >= 5);
    image = fopen(argv[1], "r+b");
    assert(image);
    fseek(image, 0, SEEK_END);
    sectors = (uint32_t)(ftell(image) / 512);
    FILE *src = fopen(argv[2], "rb");
    assert(src);
    fseek(src, 0, SEEK_END);
    payload_size = (uint32_t)ftell(src);
    rewind(src);
    payload = malloc(payload_size);
    assert(payload && fread(payload, payload_size, 1, src) == 1);
    fclose(src);
    uint32_t save = (uint32_t)strtoul(argv[4], NULL, 0);
    if (argc > 5)
        cut = atoi(argv[5]);
    cf_x7_io_t io = {NULL, sectors, read_, write_, source_, journal_, begin_, NULL};
    cf_x7_fs_t *fs = cf_x7_fs_open(&io);
    assert(writes == 0);
    int rc = *cf_x7_fs_error(fs)
                 ? -1
                 : cf_x7_fs_plan(fs, argv[3], payload_size - save, save, argc > 6 && atoi(argv[6]));
    assert(writes == 0);
    if (!rc)
        rc = cf_x7_fs_commit(fs);
    printf("%s\n%s\nwrites=%u records=%u\n", cf_x7_fs_error(fs), cf_x7_fs_name(fs), writes,
           records);
    if (rc && cut >= 0 && records)
    {
        for (uint32_t i = records; i > 0; i--)
        {
            fseek(image, (long)journal[i - 1].lba * 512, SEEK_SET);
            assert(fwrite(journal[i - 1].before, 512, 1, image) == 1);
        }
    }
    cf_x7_fs_close(fs);
    fflush(image);
    fclose(image);
    free(payload);
    return rc ? 1 : 0;
}
