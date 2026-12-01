/* Exercise the production DevDay planner with the FPGA responses modeled in memory. */
#include <assert.h>
#include <stdbool.h>
#include "../cf_esp.c"

enum { RomSize = 0x400000, Sector = 0x10000 };
static uint8_t rom[RomSize], flash[RomSize];
static const uint8_t devday_id[] = {0x9D, 0x9D, 0x7E, 0x7E};
static bool qualified, lose_source, fail_marker, fail_journal, header_written;
static unsigned source_reads, marker_writes;
static uint32_t marker_sector;

static int power_ok(void *user) { (void)user; return 1; }
static int is_qualified(void *user) { (void)user; return qualified; }

static int record_test(void *user)
{
    (void)user;
    assert(marker_writes == 1 && all_ff(flash + marker_sector, Sector));
    qualified = true;
    return 0;
}

static int journal(void *user, const cf_journal_t *entry)
{
    (void)user;
    return fail_journal && entry->phase == CF_PH_WRITE ? -1 : 0;
}

static int source(void *user, uint32_t offset, uint16_t size, uint8_t *out)
{
    (void)user;
    assert(size && size <= 1024 && offset + size <= RomSize);
    if (lose_source) return -1;
    if (!(source_reads++ % 2)) return 0;
    memcpy(out, rom + offset, size);
    return 1;
}

static void make_header(uint8_t *image, uint8_t size_code)
{
    uint8_t *h = image + 0x100;
    memset(h, 0, 80);
    memcpy(h + 4, k_logo, sizeof k_logo);
    h[0x47] = 0x19;
    h[0x48] = size_code;
    for (int i = 0x34; i <= 0x4c; i++) h[0x4d] -= h[i] + 1;
    assert(cf_header_ok(h));
}

static void start(cf_esp_t *cart, const cf_job_t *job, const uint8_t id[4], bool locked)
{
    const cf_host_t host = {
        .power_ok = power_ok, .chunk = source, .jr_save = journal,
        .devday_tested = is_qualified, .devday_record_test = record_test,
    };
    cf_esp_init(cart, &host);
    cart->now = 100;
    marker_writes = 0;
    header_written = false;
    assert(cf_esp_arm(cart, job) == 0);
    uint8_t hello[82] = {1, CF_HF_ENGINE};
    memcpy(hello + 2, flash + 0x100, 80);
    on_hello(cart, hello, sizeof hello);
    uint8_t answer[CF_ID_RESULT] = {0};
    memcpy(answer, id, 4);
    answer[4] = locked;
    answer[144] = 1;
    on_id(cart, CF_R_OK, answer, sizeof answer);
}

static void cfi(cf_esp_t *cart, unsigned stride, uint8_t algorithm, unsigned sectors, unsigned units)
{
    uint8_t answer[CF_ID_RESULT] = {0};
    answer[144] = 1;
    uint8_t *bytes = answer + 16;
    bytes[0x10 * stride] = 'Q';
    bytes[0x11 * stride] = 'R';
    bytes[0x12 * stride] = 'Y';
    bytes[0x13 * stride] = algorithm;
    bytes[0x27 * stride] = 22;
    bytes[0x2c * stride] = 1;
    bytes[0x2d * stride] = sectors - 1;
    bytes[0x2f * stride] = units & 255;
    bytes[0x30 * stride] = units >> 8;
    on_id(cart, CF_R_OK, answer, sizeof answer);
}

static uint8_t encode_hud(cf_esp_t *cart)
{
    uint8_t packet[CF_ANS_DATA + CF_PROG_CHUNK];
    assert(encode(cart, packet, sizeof packet) >= CF_ANS_DATA);
    return packet[CF_ANS_HDR + 15];
}

static void run(cf_esp_t *cart)
{
    bool writing_within_sector = false, finishing = false, verifying_header = false;
    uint8_t verify_percent = 0;
    for (unsigned i = 0; i < 20000 && cart->ph != CF_PH_DONE; i++) {
        const uint8_t hud = encode_hud(cart);
        assert(hud >= CF_HUD_CHECK && hud <= CF_HUD_ERASE);
        if (cart->sp == SP_BLOCKS && cart->s_blk == 1 && cart->step < 2)
            assert(hud == CF_HUD_WRITE); /* a blank check is not a write */
        if (cart->sp == SP_BLOCKS && cart->s_blk == 1 && hud > CF_HUD_WRITE)
            writing_within_sector = true;
        if (hud >= CF_HUD_VERIFY && hud < CF_HUD_COMPLETE) {
            const uint8_t next = hud - CF_HUD_VERIFY;
            assert(next >= verify_percent && next < 100);
            if (cart->sp == SP_HASH0) assert(next == 0);
            if (cart->sp == SP_BLK0CHK) verifying_header = true;
            verify_percent = next;
        }
        finishing |= hud == CF_HUD_FINISH;
        const uint32_t off = (uint32_t)cart->last.bank * BANK + cart->last.addr - 0x4000u;
        const uint16_t size = cart->last.len;
        const uint8_t *response = NULL;
        uint16_t response_size = 0;
        uint8_t result = CF_R_OK;
        switch (cart->last.cmd) {
        case CF_C_WAIT:
            break;
        case CF_C_ERASE:
            assert(!header_written && off <= RomSize - Sector && off % Sector == 0);
            assert(qualified || (marker_writes == 1 && off == marker_sector));
            memset(flash + off, 0xff, Sector);
            break;
        case CF_C_BLANK:
            assert(off + size <= RomSize);
            if (!all_ff(flash + off, size)) result = CF_R_MISMATCH;
            break;
        case CF_C_PROGRAM:
            assert(!header_written && off + size <= RomSize && all_ff(flash + off, size));
            if (cart->last.src == 4) {
                assert(!qualified && size == 1 && off >= Sector && all_ff(flash + off, Sector));
                marker_sector = off;
                marker_writes++;
                if (!fail_marker) flash[off] = st_pattern(0);
            } else {
                assert(qualified && cart->last.src == 8);
                memcpy(flash + off, cart->sbuf, size);
                header_written = off == 0;
            }
            break;
        case CF_C_READ:
            assert(off + size <= RomSize);
            response = flash + off;
            response_size = size;
            break;
        default:
            assert(!"unexpected cart command");
        }
        stream_result(cart, result, response, response_size);
    }
    assert(cart->ph == CF_PH_DONE);
    if (cart->st.result == CF_D_OK) {
        if (cart->s_nblk > 1) assert(writing_within_sector);
        assert(finishing && verifying_header);
        assert(verify_percent == (cart->j.strm_size - 1024u) * 100u / cart->j.strm_size);
        assert(encode_hud(cart) == CF_HUD_COMPLETE);
    } else {
        assert(encode_hud(cart) == CF_HUD_STOPPED);
    }
}

static void check_writer_load(cf_esp_t *cart)
{
    /* CF_LOAD may return the display marker in a later chunk. */
    const uint8_t offset[] = { CF_WRITER_HUD_OFFSET, 0 };
    uint8_t byte;
    uint16_t loaded;
    uint32_t total;
    assert(cf_esp_op(cart, NW_OP_CF_LOAD, offset, sizeof offset, &byte, 1, &loaded, &total) == NW_S_OK);
    assert(loaded == 1 && total == sizeof cf_writer_bin);
    const uint8_t art[] = { CF_WRITER_HUD_ART_OFFSET & 0xff, CF_WRITER_HUD_ART_OFFSET >> 8 };
#ifdef CF_CART_CLINIC_ART
    assert(byte == CF_WRITER_HUD_BRANDED);
    uint8_t artwork[CF_WRITER_HUD_ART_SIZE];
    assert(cf_esp_op(cart, NW_OP_CF_LOAD, art, sizeof art, &byte, 1, &loaded, &total) == NW_S_TOO_LARGE);
    assert(cf_esp_op(cart, NW_OP_CF_LOAD, art, sizeof art, artwork, sizeof artwork, &loaded, &total) == NW_S_OK);
    assert(loaded == sizeof artwork && total == loaded && !memcmp(artwork, cf_cart_clinic_art, loaded));
#else
    assert(byte == CF_HUD_CHECK);
    assert(cf_esp_op(cart, NW_OP_CF_LOAD, art, sizeof art, &byte, 1, &loaded, &total) == NW_S_BAD_REQUEST);
#endif
    cart->opt.strm_src = 2;
    assert(cf_esp_op(cart, NW_OP_CF_LOAD, offset, sizeof offset, &byte, 1, &loaded, &total) == NW_S_OK);
    assert(loaded == 1 && total == sizeof cf_writer_bin && byte == CF_HUD_HIDDEN);
#ifdef CF_CART_CLINIC_ART
    assert(cf_esp_op(cart, NW_OP_CF_LOAD, art, sizeof art, &byte, 1, &loaded, &total) == NW_S_DENIED);
#endif
    assert(encode_hud(cart) == CF_HUD_HIDDEN);
    cart->opt.strm_src = CF_SRC_AIRDROP;
}

int main(void)
{
    cf_esp_t cart;
    cf_job_t job = {
        .job = CF_JOB_STREAM, .strm_src = CF_SRC_AIRDROP, .strm_have_sha = 1,
        .strm_size = RomSize, .strm_chunk = 1024, .strm_id = "fixture", .strm_title = "TEST"
    };
    for (size_t i = 0; i < RomSize; i++) rom[i] = (uint8_t)(i ^ (i >> 10) ^ (i >> 21));
    make_header(rom, 7);
    cf_sha256_t hash;
    cf_sha256_init(&hash);
    cf_sha256_update(&hash, rom, RomSize);
    cf_sha256_final(&hash, job.strm_sha);
    job.strm_crc32 = cf_crc32(0, rom, RomSize);
    assert(!cf_chip_devday()->verified);

    memset(flash, 0xff, sizeof flash);
    memset(flash, 0x33, 0x8000);
    make_header(flash, 0);
    const uint8_t different_chip[4] = {0xBF, 0xC9};
    start(&cart, &job, different_chip, false);
    check_writer_load(&cart);
    assert(cart.j.result == CF_D_WRONG_CHIP && !cart.n_erase);
    start(&cart, &job, devday_id, true);
    assert(cart.j.result == CF_D_LOCKED && !cart.n_erase);
    start(&cart, &job, devday_id, false);
    cfi(&cart, 1, 2, 128, 128);
    assert(cart.j.result == CF_D_WRONG_CHIP && !cart.n_erase);
    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 1, 64, 256);
    assert(cart.j.result == CF_D_WRONG_CHIP && !cart.n_erase);

    lose_source = true;
    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_GONE && !cart.n_erase && !marker_writes);
    lose_source = false;

    make_header(flash, 7);
    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_DEVDAY_NO_SPARE && !cart.n_erase && !marker_writes);

    make_header(flash, 0);
    flash[RomSize - 1] = 0x11; /* Search past a sector with data outside the advertised ROM. */
    fail_marker = true;
    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_DEVDAY_TEST && !qualified && !cart.n_erase);
    assert(marker_writes == 1 && marker_sector == RomSize - 2 * Sector);
    assert(flash[0] == 0x33 && flash[RomSize - 1] == 0x11);
    fail_marker = false;

    fail_journal = true;
    start(&cart, &job, devday_id, false);
    cfi(&cart, 1, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_ABORTED && qualified && cart.n_erase == 1);
    assert(flash[0] == 0x33 && flash[RomSize - 1] == 0x11);
    fail_journal = false;

    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_OK && cart.n_erase == 64 && !marker_writes && header_written);
    assert(cart.n_program_bytes == RomSize && !memcmp(flash, rom, RomSize));

    qualified = false;
    memset(flash + Sector, 0xff, RomSize - Sector);
    make_header(flash, 0);
    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_OK && qualified && cart.n_erase == 65 && header_written);
    assert(cart.n_program_bytes == RomSize + 1 && !memcmp(flash, rom, RomSize));

    job.strm_size = 0x8000;
    make_header(rom, 0);
    cf_sha256_init(&hash);
    cf_sha256_update(&hash, rom, job.strm_size);
    cf_sha256_final(&hash, job.strm_sha);
    job.strm_crc32 = cf_crc32(0, rom, job.strm_size);
    start(&cart, &job, devday_id, false);
    cfi(&cart, 2, 2, 64, 256);
    run(&cart);
    assert(cart.j.result == CF_D_OK && !memcmp(flash, rom, job.strm_size));
    assert(all_ff(flash + job.strm_size, RomSize - job.strm_size));

    puts("DevDay tests passed: flash guards, journal, and 32 KiB/4 MiB writes with byte-based readback progress.");
}
