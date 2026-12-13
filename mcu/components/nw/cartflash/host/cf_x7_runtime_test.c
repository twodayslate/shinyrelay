/* Production on-device controller + FatFs, with mocked transport/flash/PSRAM.
 * The SM83 implementation has separate SameBoy tests. This tests its caller. */
#include <stddef.h>
#include "cf_x7.h"
#include "cf_rc_dev.h"
#include "cf_sha256.h"
#include "ff.h"
#include "diskio_impl.h"
#include "nvs.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include <openssl/evp.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *image;
static uint8_t *payload, sram[131072], store[262144], nv[64];
static size_t payload_size, nv_size;
static unsigned reads, writes, exits, starts, sd_calls, armed, stopped, response_id;
static uint32_t sectors, changed_lba;
static const char *mode;
static const ff_diskio_impl_t *disk;
typedef struct
{
    size_t size;
    int full;
    uint8_t data[600];
} q_t;
static q_t *q;
QueueHandle_t xQueueCreate(unsigned n, size_t s)
{
    assert(n == 1 && s <= 600);
    q = calloc(1, sizeof *q);
    assert(q);
    q->size = s;
    return q;
}
int xQueueSend(QueueHandle_t h, const void *p, unsigned t)
{
    (void)t;
    q_t *a = h;
    if (a->full)
        return 0;
    memcpy(a->data, p, a->size);
    a->full = 1;
    return 1;
}
int xQueueReceive(QueueHandle_t h, void *p, unsigned t)
{
    (void)t;
    q_t *a = h;
    if (!a->full)
        return 0;
    memcpy(p, a->data, a->size);
    a->full = 0;
    return 1;
}
void vQueueDelete(QueueHandle_t h)
{
    free(h);
    q = NULL;
}
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (void *)1; }
void vTaskDelay(unsigned n) { (void)n; }
int mbedtls_base64_encode(unsigned char *out, size_t cap, size_t *n, const unsigned char *b,
                          size_t len)
{
    if (cap < 4 * ((len + 2) / 3) + 1)
        return -1;
    *n = EVP_EncodeBlock(out, b, (int)len);
    return 0;
}
int mbedtls_base64_decode(unsigned char *out, size_t cap, size_t *n, const unsigned char *b,
                          size_t len)
{
    if (cap < len * 3 / 4)
        return -1;
    int l = EVP_DecodeBlock(out, b, (int)len);
    if (l < 0)
        return -1;
    if (len && b[len - 1] == '=')
        l--;
    if (len > 1 && b[len - 2] == '=')
        l--;
    *n = l;
    return 0;
}
esp_err_t nvs_open(const char *s, int rw, nvs_handle_t *h)
{
    (void)s;
    (void)rw;
    *h = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *p, size_t *n)
{
    (void)h;
    (void)k;
    if (!nv_size)
        return ESP_ERR_NVS_NOT_FOUND;
    if (*n < nv_size)
        return -1;
    memcpy(p, nv, nv_size);
    *n = nv_size;
    return 0;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *p, size_t n)
{
    (void)h;
    (void)k;
    assert(n <= sizeof nv);
    memcpy(nv, p, n);
    nv_size = n;
    return 0;
}
esp_err_t nvs_commit(nvs_handle_t h)
{
    (void)h;
    return 0;
}
void nvs_close(nvs_handle_t h) { (void)h; }
uint32_t cf_crc32(uint32_t c, const void *data, uint32_t n)
{
    const uint8_t *b = data;
    c = ~c;
    while (n--)
    {
        c ^= *b++;
        for (int i = 0; i < 8; i++)
            c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
    }
    return ~c;
}
static uint16_t crc16(const uint8_t *b, unsigned n)
{
    uint16_t c = 0;
    while (n--)
    {
        c ^= (uint16_t)*b++ << 8;
        for (int i = 0; i < 8; i++)
            c = (c << 1) ^ ((c & 0x8000) ? 0x1021 : 0);
    }
    return c;
}
int CfRc_PsramRead(uint32_t off, uint8_t *b, uint32_t n)
{
    assert(off >= CF_RC_ROM_BASE);
    off -= CF_RC_ROM_BASE;
    assert(off + n <= payload_size);
    memcpy(b, payload + off, n);
    return 0;
}
int CfDev_X7StoreBegin(void)
{
    assert(!starts);
    memset(store, 255, sizeof store);
    return 0;
}
int CfDev_X7StoreRead(uint32_t off, void *b, uint32_t n)
{
    assert(off + n <= sizeof store);
    memcpy(b, store + off, n);
    return 0;
}
int CfDev_X7StoreWrite(uint32_t off, const void *b, uint32_t n)
{
    assert(CfDev_X7StoreOwner() && off + n <= sizeof store);
    for (unsigned i = 0; i < n; i++)
    {
        assert((store[off + i] & ((const uint8_t *)b)[i]) == ((const uint8_t *)b)[i]);
        store[off + i] = ((const uint8_t *)b)[i];
    }
    return 0;
}
static void emit(const char *path, const uint8_t *b, unsigned n)
{
    char line[900], encoded[800];
    size_t len;
    assert(!mbedtls_base64_encode((unsigned char *)encoded, sizeof encoded, &len, b, n));
    encoded[len] = 0;
    snprintf(line, sizeof line, "CPX %u P %s %s", ++response_id, path, encoded);
    assert(X7_HostLine(line));
}
int CfDev_X7Start(void)
{
    starts++;
    stopped = 0;
    emit("ed/hello", (const uint8_t *)"hello", 5);
    return 0;
}
int CfDev_X7Stopped(void) { return stopped; }
int NW_ProbeAnswer(char *line)
{
    char *p = strchr(line, ' ');
    assert(p);
    p = strchr(p + 1, ' ');
    assert(p);
    p++;
    uint8_t b[600], r[530] = {0};
    size_t n;
    assert(!mbedtls_base64_decode(b, sizeof b, &n, (const unsigned char *)p, strlen(p)));
    free(line);
    if (n == 13)
    {
        assert(!memcmp(b, "EDXBRIDGE0001", 13));
        r[3] = 82;
        memcpy(r + 57, "GBX", 3);
        memcpy(r + 68, "KRKZ", 4);
        r[85] = r[86] = 1;
        emit("ed/x", r, 87);
        return 0;
    }
    if (n == 2)
    {
        assert(!memcmp(b, "OK", 2));
        stopped = strcmp(mode, "exit-lost") != 0;
        return 0;
    }
    assert(n >= 5);
    memcpy(r, b, 2);
    uint16_t len = 0;
    uint8_t op = b[2];
    if (op == 1)
    {
        len = 1;
        r[5] = 0x80;
    }
    else if (op == 2)
    {
        assert(n == 7);
        unsigned sector = b[5] | b[6] << 8;
        assert(sector < 256);
        memcpy(r + 5, sram + sector * 512, 512);
        if (!strcmp(mode, "backup-diff") && reads == 256)
            r[5] ^= 1;
        reads++;
        len = 512;
    }
    else if (op == 3)
    {
        assert(reads >= 512);
    }
    else if (op == 5)
    {
        assert(reads >= 512 && nv_size && ((uint32_t *)nv)[1] == 1);
        assert(!memcmp(b + 5, "BACKUPDONE1!!", 13));
        armed = 1;
    }
    else if (op == 4)
    {
        assert(reads >= 512);
        sd_calls++;
        uint8_t cmd = b[5];
        uint32_t arg = (uint32_t)b[6] << 24 | b[7] << 16 | b[8] << 8 | b[9];
        if (cmd == 0)
        {
            len = 1;
            r[5] = 1;
        }
        else if (cmd == 8)
        {
            len = 5;
            memcpy(r + 5, "\1\0\0\1\252", 5);
        }
        else if (cmd == 55 || cmd == 41)
        {
            len = 1;
        }
        else if (cmd == 58)
        {
            len = 5;
            r[6] = 0xc0;
        }
        else if (cmd == 9 || cmd == 10 || cmd == 17)
        {
            unsigned size = cmd == 17 ? 512 : 16;
            len = size + 3;
            if (cmd == 9)
            {
                r[6] = 0x40;
                unsigned c = sectors / 1024 - 1;
                r[13] = c >> 16;
                r[14] = c >> 8;
                r[15] = c;
            }
            if (cmd == 10)
                memset(r + 6, 0x37, 16);
            if (cmd == 17)
            {
                assert(arg < sectors);
                assert(!fseek(image, (long)arg * 512, SEEK_SET));
                assert(fread(r + 6, 512, 1, image) == 1);
                if (writes && !strcmp(mode, "readback-diff") && arg == changed_lba)
                    r[6] ^= 1;
            }
            uint16_t crc = crc16(r + 6, size);
            r[6 + size] = crc >> 8;
            r[7 + size] = crc;
        }
        else if (cmd == 24)
        {
            assert(armed && n == 525 && nv_size && ((uint32_t *)nv)[1] == 1 &&
                   ((uint32_t *)nv)[2] > 0 && ((uint32_t *)nv)[4] == arg);
            assert(!memcmp(store + 0x1000, sram, sizeof sram));
            assert(arg < sectors);
            assert(!fseek(image, (long)arg * 512, SEEK_SET));
            writes++;
            changed_lba = arg;
            if (!strcmp(mode, "torn"))
            {
                assert(writes == 1);
                assert(fwrite(b + 11, 213, 1, image) == 1);
                fflush(image);
                return 0;
            }
            assert(fwrite(b + 11, 512, 1, image) == 1);
            fflush(image);
            len = 2;
            r[6] = 5;
        }
        else
            assert(!"unsupported SD command");
    }
    else if (op == 255)
    {
        exits++;
        emit("ed/end", (const uint8_t *)"end", 3);
        return 0;
    }
    else
        assert(op == 0);
    r[3] = len;
    r[4] = len >> 8;
    emit("ed/x", r, len + 5);
    return 0;
}
void ff_diskio_register(BYTE p, const ff_diskio_impl_t *d)
{
    assert(p == 1);
    disk = d;
}
DSTATUS ff_disk_initialize(BYTE p) { return disk ? disk->init(p) : STA_NOINIT; }
DSTATUS ff_disk_status(BYTE p) { return disk ? disk->status(p) : STA_NOINIT; }
DRESULT ff_disk_read(BYTE p, BYTE *b, LBA_t lba, UINT n)
{
    return disk ? disk->read(p, b, lba, n) : RES_ERROR;
}
DRESULT ff_disk_write(BYTE p, const BYTE *b, LBA_t lba, UINT n)
{
    return disk ? disk->write(p, b, lba, n) : RES_ERROR;
}
DRESULT ff_disk_ioctl(BYTE p, BYTE c, void *b) { return disk ? disk->ioctl(p, c, b) : RES_ERROR; }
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
    assert(argc == 4);
    mode = argv[3];
    image = fopen(argv[1], "r+b");
    assert(image);
    fseek(image, 0, SEEK_END);
    sectors = (uint32_t)(ftell(image) / 512);
    assert(!(sectors % 1024));
    FILE *src = fopen(argv[2], "rb");
    assert(src);
    fseek(src, 0, SEEK_END);
    payload_size = (size_t)ftell(src);
    rewind(src);
    payload = malloc(payload_size);
    assert(payload && fread(payload, payload_size, 1, src) == 1);
    fclose(src);
    for (unsigned i = 0; i < sizeof sram; i++)
        sram[i] = (uint8_t)(i * 37 + (i >> 9));
    if (!strcmp(mode, "log-corrupt"))
    {
        nv_size = sizeof(uint32_t) * 9;
        memset(nv, 0xa5, nv_size);
    }
    uint8_t sha[32];
    cf_sha256_t hash;
    cf_sha256_init(&hash);
    cf_sha256_update(&hash, payload, payload_size);
    cf_sha256_final(&hash, sha);
    uint32_t crc = cf_crc32(0, payload, payload_size);
    if (!strcmp(mode, "hash-diff"))
        crc ^= 1;
    const char *err = X7_Save("Runtime test.gbc", payload_size, 0, 0, crc, sha);
    if (!strcmp(mode, "ok"))
    {
        assert(!err && writes && exits == 1 && stopped && reads == 768 && !X7_RecoveryPending());
        assert(!memcmp(store + 0x1000, sram, sizeof sram));
    }
    else if (!strcmp(mode, "log-corrupt"))
    {
        assert(err && !starts && !writes && X7_RecoveryPending());
    }
    else if (!strcmp(mode, "backup-diff") || !strcmp(mode, "hash-diff"))
    {
        assert(err && !sd_calls && !writes && exits == 1 && stopped);
    }
    else
    {
        assert(err && writes && X7_RecoveryPending());
        if (!strcmp(mode, "exit-lost"))
            assert(exits == 1 && !stopped);
        else
            assert(writes == 1 && !exits);
        assert(X7_Save("again.gbc", payload_size, 0, 0, crc, sha));
        assert(starts == 1);
    }
    printf("%s reads=%u writes=%u exits=%u pending=%d\n", err ? err : "OK", reads, writes, exits,
           X7_RecoveryPending());
    if (getenv("X7_EXPORT"))
    {
        char *args[] = {"cart", "x7", "export"};
        assert(!X7_Console(3, args));
    }
    fflush(image);
    fclose(image);
    free(payload);
    return 0;
}
