#include <stddef.h>
#include "cf_x7.h"
#include "cf_x7_fs.h"
#include "cf_rc_dev.h"
#include "cf_esp.h"
#include "cf_sha256.h"
#include "nw_dev.h"
#include "ff.h"
#include "diskio_impl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define X7_STORE_SIZE 0x40000u
#define X7_SRAM_OFF 0x1000u
#define X7_RECORD_OFF 0x21000u
#define X7_RECORD_SIZE 520u
#define X7_LOG_MAGIC 0x314a3758u
typedef struct
{
    uint32_t magic, state, records, sram_crc, inflight;
    uint8_t cid[16];
} log_t;
typedef struct
{
    unsigned id;
    uint16_t len;
    char path[16];
    uint8_t body[530];
} message_t;
static QueueHandle_t queue;
static TaskHandle_t owner;
static volatile int running, percent, download_dest;
static const char *stage = "";
static log_t log_state;
static int log_loaded;
static uint32_t sectors;
static uint16_t seq;
static unsigned pending;
static int have_pending, uncertain, wrote, armed;
static uint32_t record_count;
static nvs_handle_t log_nvs;

static int persist(void)
{
    return nvs_set_blob(log_nvs, "journal", &log_state, sizeof log_state) || nvs_commit(log_nvs);
}
int X7_RecoveryPending(void)
{
    if (!log_loaded)
    {
        nvs_handle_t h;
        size_t n = sizeof log_state;
        memset(&log_state, 0, sizeof log_state);
        esp_err_t e = nvs_open("x7", NVS_READONLY, &h);
        if (e == ESP_OK)
        {
            e = nvs_get_blob(h, "journal", &log_state, &n);
            nvs_close(h);
            if (e == ESP_ERR_NVS_NOT_FOUND)
                memset(&log_state, 0, sizeof log_state);
            else if (e != ESP_OK || n != sizeof log_state || log_state.magic != X7_LOG_MAGIC ||
                     log_state.state > 2)
                log_state.state = 1;
        }
        else if (e != ESP_ERR_NVS_NOT_FOUND)
            log_state.state = 1;
        log_loaded = 1;
    }
    return log_state.state == 1;
}
int X7_Active(void) { return running; }
int X7_Progress(void) { return percent; }
const char *X7_Stage(void) { return stage; }
int X7_DownloadDestination(void) { return download_dest; }
void X7_SetDownloadDestination(int e)
{
    if (!running)
        download_dest = !!e;
}
int X7_Console(int argc, char **argv)
{
    if (running)
    {
        puts("x7: transfer active; wait for completion");
        return 1;
    }
    int pending_recovery = X7_RecoveryPending();
    const char *cmd = argc >= 3 ? argv[2] : "status";
    if (!strcmp(cmd, "destination") && argc == 4)
    {
        if (strcmp(argv[3], "on") && strcmp(argv[3], "off"))
            return 1;
        X7_SetDownloadDestination(!strcmp(argv[3], "on"));
        printf("x7: download destination %s\n", download_dest ? "X7 SD" : "sender");
        return 0;
    }
    if (strcmp(cmd, "status") && strcmp(cmd, "export"))
    {
        puts("usage: cart x7 status | export | destination on/off");
        return 1;
    }
    printf("x7: journal %08lx state %lu records %lu sram_crc %08lx inflight %08lx pending %d cid ",
           (unsigned long)log_state.magic, (unsigned long)log_state.state,
           (unsigned long)log_state.records, (unsigned long)log_state.sram_crc,
           (unsigned long)log_state.inflight, pending_recovery);
    for (unsigned i = 0; i < 16; i++)
        printf("%02x", log_state.cid[i]);
    puts("");
    if (!strcmp(cmd, "status"))
        return 0;
    if (!log_state.magic)
    {
        puts("x7: no stored backup");
        return 1;
    }
    uint8_t b[96];
    unsigned char encoded[132];
    uint32_t crc = 0;
    for (uint32_t off = 0; off < X7_STORE_SIZE; off += sizeof b)
    {
        uint32_t n = X7_STORE_SIZE - off < sizeof b ? X7_STORE_SIZE - off : sizeof b;
        size_t len = 0;
        if (CfDev_X7StoreRead(off, b, n) ||
            mbedtls_base64_encode(encoded, sizeof encoded, &len, b, n))
            return 1;
        encoded[len] = 0;
        crc = cf_crc32(crc, b, n);
        printf("x7: store %05lx %s\n", (unsigned long)off, encoded);
        if ((off / sizeof b) % 16 == 15)
            vTaskDelay(pdMS_TO_TICKS(10));
    }
    printf("x7: export done crc32 %08lx\n", (unsigned long)crc);
    return 0;
}
int CfDev_X7StoreOwner(void) { return running && owner == xTaskGetCurrentTaskHandle(); }
int X7_HostLine(const char *line)
{
    if (!running)
        return 0;
    message_t m = {0};
    char op;
    int used = 0;
    if (sscanf(line, "CPX %u %c %15s %n", &m.id, &op, m.path, &used) != 3)
        return 1;
    size_t n = 0;
    if (used && mbedtls_base64_decode(m.body, sizeof m.body, &n, (const unsigned char *)line + used,
                                      strlen(line + used)) == 0)
    {
        m.len = (uint16_t)n;
        if (xQueueSend(queue, &m, 0) != pdTRUE)
            puts("x7: response queue overflow; no command replay");
    }
    return 1;
}
static int receive(message_t *m)
{
    if (xQueueReceive(queue, m, pdMS_TO_TICKS(12000)) != pdTRUE)
        return -1;
    pending = m->id;
    have_pending = 1;
    return 0;
}
static int answer(const uint8_t *b, uint16_t n)
{
    if (!have_pending || uncertain)
        return -1;
    char *line = malloc(800);
    if (!line)
        return -1;
    int h = snprintf(line, 800, "%u 0 ", pending);
    size_t len = 0;
    int rc = mbedtls_base64_encode((unsigned char *)line + h, 800 - h, &len, b, n);
    if (!rc)
    {
        line[h + len] = 0;
        rc = NW_ProbeAnswer(line);
    }
    if (rc)
        free(line);
    else
        have_pending = 0;
    return rc;
}
static int rpc(uint8_t op, const uint8_t *body, uint16_t n, uint8_t *out, uint16_t expected)
{
    uint8_t frame[530];
    message_t m;
    if (n > 520)
        return -1;
    seq++;
    frame[0] = seq;
    frame[1] = seq >> 8;
    frame[2] = op;
    frame[3] = n;
    frame[4] = n >> 8;
    if (n)
        memcpy(frame + 5, body, n);
    if (answer(frame, n + 5) || receive(&m) || strcmp(m.path, "ed/x") || m.len != expected + 5 ||
        m.body[0] != (uint8_t)seq || m.body[1] != (uint8_t)(seq >> 8) || m.body[2] ||
        m.body[3] != (uint8_t)expected || m.body[4] != (uint8_t)(expected >> 8))
        return -1;
    if (expected && out)
        memcpy(out, m.body + 5, expected);
    return 0;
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
static uint8_t crc7(const uint8_t *b, unsigned n)
{
    uint8_t c = 0;
    while (n--)
    {
        uint8_t v = *b++;
        for (int i = 0; i < 8; i++)
        {
            c <<= 1;
            if ((v ^ c) & 128)
                c ^= 9;
            v <<= 1;
            c &= 127;
        }
    }
    return (c << 1) | 1;
}
static int command(uint8_t cmd, uint32_t arg, const uint8_t *payload, uint8_t *out, uint16_t len)
{
    uint8_t b[520];
    b[0] = cmd;
    b[1] = arg >> 24;
    b[2] = arg >> 16;
    b[3] = arg >> 8;
    b[4] = arg;
    uint8_t c[5] = {cmd | 0x40, b[1], b[2], b[3], b[4]};
    b[5] = crc7(c, 5);
    unsigned n = 6;
    if (payload)
    {
        memcpy(b + 6, payload, 512);
        uint16_t sum = crc16(payload, 512);
        b[518] = sum >> 8;
        b[519] = sum;
        n = 520;
    }
    return rpc(4, b, n, out, len);
}
static int read_data(uint8_t cmd, uint32_t arg, uint8_t *out, unsigned n)
{
    uint8_t b[515];
    if (n > 512 || command(cmd, arg, NULL, b, n + 3) || b[0] ||
        crc16(b + 1, n) != (uint16_t)(b[n + 1] << 8 | b[n + 2]))
        return -1;
    memcpy(out, b + 1, n);
    return 0;
}
static int read_sector(void *u, uint32_t lba, uint8_t *b)
{
    (void)u;
    return lba >= sectors || uncertain ? -1 : read_data(17, lba, b, 512);
}
static int write_sector(void *u, uint32_t lba, const uint8_t *b)
{
    (void)u;
    uint8_t r[2];
    if (uncertain || !armed || lba >= sectors)
        return -1;
    log_state.inflight = lba;
    if (persist())
        return -1;
    wrote = 1;
    if (command(24, lba, b, r, 2) || r[0] || (r[1] & 31) != 5)
    {
        uncertain = 1;
        return -1;
    }
    return 0;
}
static int source(void *u, uint32_t off, uint8_t *b, uint32_t n)
{
    (void)u;
    return CfRc_PsramRead(CF_RC_ROM_BASE + off, b, n);
}
static int journal(void *u, uint32_t index, uint32_t lba, const uint8_t *before)
{
    (void)u;
    uint32_t off = X7_RECORD_OFF + index * X7_RECORD_SIZE;
    if (off + X7_RECORD_SIZE > X7_STORE_SIZE)
        return -1;
    uint32_t head[2] = {lba, cf_crc32(0, before, 512)};
    if (CfDev_X7StoreWrite(off, head, sizeof head) || CfDev_X7StoreWrite(off + 8, before, 512))
        return -1;
    uint8_t check[512];
    uint32_t h[2];
    if (CfDev_X7StoreRead(off, h, 8) || CfDev_X7StoreRead(off + 8, check, 512) ||
        memcmp(check, before, 512) || memcmp(head, h, 8))
        return -1;
    record_count = index + 1;
    return 0;
}
static int begin(void *u, uint32_t n)
{
    (void)u;
    if (n != record_count)
        return -1;
    log_state.records = n;
    log_state.state = 1;
    log_state.inflight = 0xffffffff;
    if (persist())
        return -1;
    if (rpc(5, (const uint8_t *)"BACKUPDONE1!!", 13, NULL, 0))
        return -1;
    armed = 1;
    stage = "WRITING X7 SD CARD";
    return 0;
}
static void progress(void *u, uint32_t done, uint32_t total)
{
    (void)u;
    percent = 20 + (int)((uint64_t)done * 70 / total);
}
static DSTATUS disk_init(BYTE p)
{
    (void)p;
    return 0;
}
static DRESULT disk_read_(BYTE p, BYTE *b, uint32_t lba, UINT n)
{
    (void)p;
    return cf_x7_fs_read(lba, b, n) ? RES_ERROR : RES_OK;
}
static DRESULT disk_write_(BYTE p, const BYTE *b, uint32_t lba, UINT n)
{
    (void)p;
    return cf_x7_fs_write(lba, b, n) ? RES_ERROR : RES_OK;
}
static DRESULT disk_ioctl_(BYTE p, BYTE cmd, void *b)
{
    (void)p;
    if (cmd == CTRL_SYNC)
        return RES_OK;
    if (cmd == GET_SECTOR_COUNT)
    {
        *(DWORD *)b = cf_x7_fs_sectors();
        return RES_OK;
    }
    if (cmd == GET_BLOCK_SIZE)
    {
        *(DWORD *)b = 1;
        return RES_OK;
    }
    return RES_PARERR;
}
static const ff_diskio_impl_t disk = {disk_init, disk_init, disk_read_, disk_write_, disk_ioctl_};
static int backup(void)
{
    uint8_t b[512], check[512], q[2], reg;
    uint32_t crc = 0;
    stage = "BACKING UP X7 SAVE";
    if (rpc(1, NULL, 0, &reg, 1))
        return -1;
    for (unsigned pass = 0; pass < 2; pass++)
        for (unsigned s = 0; s < 256; s++)
        {
            q[0] = s;
            q[1] = 0;
            if (rpc(2, q, 2, b, 512))
                return -1;
            if (!pass)
            {
                if (CfDev_X7StoreWrite(X7_SRAM_OFF + s * 512, b, 512))
                    return -1;
                crc = cf_crc32(crc, b, 512);
            }
            if (CfDev_X7StoreRead(X7_SRAM_OFF + s * 512, check, 512) || memcmp(b, check, 512))
                return -1;
            percent = (pass * 256 + s) * 15 / 512;
        }
    log_state.sram_crc = crc;
    return 0;
}
static int verify_save(void)
{
    uint8_t b[512], check[512], q[2];
    stage = "CHECKING X7 SAVE";
    for (unsigned s = 0; s < 256; s++)
    {
        q[0] = s;
        q[1] = 0;
        if (rpc(2, q, 2, b, 512) || CfDev_X7StoreRead(X7_SRAM_OFF + s * 512, check, 512) ||
            memcmp(b, check, 512))
            return -1;
        percent = 95 + s * 4 / 256;
    }
    return 0;
}
static int initialize(void)
{
    uint8_t b[20];
    if (rpc(3, NULL, 0, NULL, 0))
        return -1;
    unsigned attempts = 0;
    do
    {
        if (command(0, 0, NULL, b, 1))
            return -1;
    } while (b[0] != 1 && ++attempts < 8);
    if (b[0] != 1 || command(8, 0x1aa, NULL, b, 5) || memcmp(b, "\1\0\0\1\252", 5))
        return -1;
    for (unsigned i = 0;; i++)
    {
        if (i > 200 || command(55, 0, NULL, b, 1) || b[0] > 1 || command(41, 1u << 30, NULL, b, 1))
            return -1;
        if (!b[0])
            break;
        if (b[0] != 1)
            return -1;
    }
    if (command(58, 0, NULL, b, 5) || b[0] || (b[1] & 0xc0) != 0xc0 || read_data(9, 0, b, 16) ||
        b[0] >> 6 != 1)
        return -1;
    sectors = ((((b[7] & 63) << 16) | (b[8] << 8) | b[9]) + 1) * 1024u;
    if (read_data(10, 0, log_state.cid, 16))
        return -1;
    return 0;
}
const char *X7_Save(const char *name, uint32_t rom_size, uint32_t save_size, int save_only,
                    uint32_t crc, const uint8_t sha[32])
{
    if (running)
        return "X7 IS BUSY";
    if (X7_RecoveryPending())
        return stage = "X7 RECOVERY REQUIRED";
    if (!rom_size || (uint64_t)rom_size + save_size > CF_RC_ROM_MAX)
        return stage = "X7 FILE TOO LARGE";
    if (nvs_open("x7", NVS_READWRITE, &log_nvs) != ESP_OK)
        return stage = "X7 JOURNAL UNAVAILABLE";
    queue = xQueueCreate(1, sizeof(message_t));
    if (!queue)
    {
        nvs_close(log_nvs);
        return stage = "X7 OUT OF MEMORY";
    }
    owner = xTaskGetCurrentTaskHandle();
    running = 1;
    percent = 0;
    seq = 0;
    have_pending = uncertain = wrote = armed = 0;
    record_count = 0;
    const char *error = NULL;
    cf_x7_fs_t *fs = NULL;
    int registered = 0, opened = 0;
    uint8_t *buf = malloc(1024);
    cf_sha256_t hash;
    uint8_t sum[32];
    uint32_t actual_crc = 0;
    stage = "PREPARING X7 BACKUP";
    if (!buf)
    {
        error = "X7 OUT OF MEMORY";
        goto done;
    }
    if (CfDev_X7StoreBegin())
    {
        error = "X7 BACKUP STORAGE BUSY";
        goto done;
    }
    memset(&log_state, 0, sizeof log_state);
    log_state.magic = X7_LOG_MAGIC;
    if (CfDev_X7Start())
    {
        error = "X7 BRIDGE UNAVAILABLE";
        goto done;
    }
    opened = 1;
    message_t m;
    if (receive(&m) || strcmp(m.path, "ed/hello") || answer((const uint8_t *)"EDXBRIDGE0001", 13) ||
        receive(&m) || strcmp(m.path, "ed/x") || m.len != 87 || memcmp(m.body, "\0\0\0\122\0", 5) ||
        memcmp(m.body + 5 + 52, "GBX", 3) || memcmp(m.body + 5 + 63, "KRKZ", 4) ||
        m.body[85] != 1 || m.body[86] != 1)
    {
        error = "INSERT EVERDRIVE X7";
        goto done;
    }
    if (backup() || persist())
    {
        error = "X7 SAVE BACKUP FAILED";
        goto done;
    }
    stage = "VERIFYING RECEIVED FILE";
    cf_sha256_init(&hash);
    for (uint32_t off = 0; off < rom_size + save_size;)
    {
        uint32_t n = rom_size + save_size - off;
        if (n > 1024)
            n = 1024;
        if (source(NULL, off, buf, n))
        {
            error = "RECEIVED FILE READ FAILED";
            goto done;
        }
        actual_crc = cf_crc32(actual_crc, buf, n);
        cf_sha256_update(&hash, buf, n);
        off += n;
        if (!(off & 0xffff) && rpc(0, NULL, 0, NULL, 0))
        {
            error = "X7 BRIDGE LOST";
            goto done;
        }
    }
    cf_sha256_final(&hash, sum);
    if (actual_crc != crc || (sha && memcmp(sum, sha, 32)))
    {
        error = "RECEIVED FILE HASH DIFFERS";
        goto done;
    }
    if (initialize())
    {
        error = "X7 SD INITIALIZATION FAILED";
        goto done;
    }
    stage = "CHECKING X7 FILESYSTEM";
    ff_diskio_register(1, &disk);
    registered = 1;
    const cf_x7_io_t io = {NULL,   sectors, read_sector, write_sector,
                           source, journal, begin,       progress};
    fs = cf_x7_fs_open(&io);
    if (!fs || *cf_x7_fs_error(fs))
    {
        error = cf_x7_fs_error(fs);
        goto done;
    }
    if (cf_x7_fs_plan(fs, name, rom_size, save_size, save_only) || cf_x7_fs_commit(fs))
    {
        error = cf_x7_fs_error(fs);
        goto done;
    }
    if (verify_save())
    {
        error = "X7 SRAM CHANGED - STOP";
        goto done;
    }
done:
    /* Error strings in the filesystem module are static, retained after close. */
    cf_x7_fs_close(fs);
    if (registered)
        ff_diskio_unregister(1);
    if (opened && !uncertain && (!error || !wrote) && have_pending)
    {
        seq++;
        uint8_t end[5] = {seq, seq >> 8, 255, 0, 0};
        message_t m;
        int exit_error = answer(end, 5) || receive(&m) || strcmp(m.path, "ed/end") ||
                         answer((const uint8_t *)"OK", 2);
        for (unsigned i = 0; !exit_error && !CfDev_X7Stopped() && i < 200; i++)
            vTaskDelay(pdMS_TO_TICKS(10));
        if (exit_error || !CfDev_X7Stopped())
        {
            if (!error)
                error = "X7 EXIT UNCONFIRMED";
        }
    }
    else if (opened && (uncertain || wrote) && error)
    {
        /* Keep the cartridge bridge stopped. Neither exit nor rollback is sent. */
        puts("x7: stopped; durable SRAM/sector journal retained; no reset or replay");
    }
    if (!error)
    {
        log_state.state = 2;
        log_state.inflight = 0xffffffff;
        if (persist())
        {
            log_state.state = 1;
            error = "X7 COMPLETION RECORD FAILED";
        }
        else
        {
            percent = 100;
            stage = "SAVED TO EVERDRIVE X7";
        }
    }
    free(buf);
    running = 0;
    owner = NULL;
    vQueueDelete(queue);
    queue = NULL;
    nvs_close(log_nvs);
    if (error)
        stage = error;
    return error;
}
