/* Production image selection and session ownership; no USB or cartridge I/O. */
#include <assert.h>
#include <stdio.h>
#include "../cf_esp.c"

static unsigned cycles, holds, boots;
static void line(void *u, const char *s) { (void)u; (void)s; }
static void cycle(void *u) { (void)u; cycles++; }
static void hold(void *u, int n) { (void)u; holds += !!n; }
static void boot(void *u, int n) { (void)u; boots += !!n; }

static uint8_t response[NW_RX_SIZE];
static unsigned received, posted;
static void receive(void *user, const uint8_t *p, int n)
{
    (void)user;
    assert(n >= 4 && p[1] == 17);
    if (p[0] == NW_R_RXDATA) {
        const unsigned off = p[2] | p[3] << 8;
        assert(off == received && off + n - 4 <= sizeof response);
        memcpy(response + off, p + 4, n - 4);
        received += n - 4;
    } else {
        assert(p[0] == NW_R_RXPOST && (unsigned)(p[2] | p[3] << 8) == received);
        posted++;
    }
}

static void check_proxy_sector_response(void)
{
    cf_esp_t c;
    const cf_host_t h = {0};
    cf_esp_init(&c, &h);
    c.pbuf = malloc(CF_PB_TOTAL);
    assert(c.pbuf);
    nw_esp_t e;
    const nw_esp_config_t cfg = {0};
    const nw_backend_t backend = {0};
    nw_esp_init(&e, &cfg, &backend, receive, NULL);
    uint8_t body[525];
    char encoded[704], args[740];
    for (unsigned pattern = 0; pattern < 3; pattern++) {
        for (unsigned i = 0; i < sizeof body; i++)
            body[i] = pattern == 0 ? 0 : pattern == 1 ? 0xff : (uint8_t)(i * 71 + 37);
        b64_enc(body, sizeof body, encoded);
        snprintf(args, sizeof args, "17 0 %s", encoded);
        e.state = NW_ESP_CALLING; e.id = 17;
        c.probe_pending = 1; c.probe_id = 17; c.probe_esp = &e;
        received = posted = 0;
        assert(cf_esp_host_answer(&c, args) == 0);
        assert(!c.probe_pending && received == NW_RESP_HDR + sizeof body && posted == 1);
        assert(!memcmp(response + NW_RESP_HDR, body, sizeof body));
        // A late console reply must be refused, not silently "completed".
        e.state = NW_ESP_IDLE; c.probe_pending = 1;
        assert(cf_esp_host_answer(&c, args) == -1);
        assert(c.probe_pending && posted == 1);
    }
    free(c.pbuf);
}

int main(void)
{
    for (int mode = 0; mode < 4; mode++) {
        cf_esp_t c;
        cf_host_t h = {.host_line=line, .cart_cycle=cycle, .overlay_hold=hold, .boot_select=boot};
        cf_esp_init(&c, &h);
        assert(cf_esp_arm_probe(&c, mode) == 0);
        assert(c.probe_armed && c.probe_flashid == mode);
        uint32_t n;
        const uint8_t *image = probe_image(&c, &n);
        assert(n > 4 && n <= 0xe00 && !memcmp(image, "SGWX", 4));
        if (mode == 2) assert(image == cf_everdrive_ro_bin && n == sizeof cf_everdrive_ro_bin);
        if (mode == 3) assert(image == cf_everdrive_rw_bin && n == sizeof cf_everdrive_rw_bin);
        assert(cf_esp_arm_probe(&c, mode) == CF_D_ABORTED);
        free(c.pbuf);
    }
    assert(cycles == 4 && holds == 4 && boots == 4);
    cf_esp_t c;
    cf_host_t h = {.host_line=line, .cart_cycle=cycle};
    cf_esp_init(&c, &h);
    assert(cf_esp_arm_probe(&c, -1) == CF_D_ABORTED);
    assert(cf_esp_arm_probe(&c, 4) == CF_D_ABORTED);
    c.armed = 1;
    assert(cf_esp_arm_probe(&c, 2) == CF_D_ABORTED);
    assert(cycles == 4 && !c.pbuf);
    check_proxy_sector_response();
    puts("EverDrive image selection, busy-session and mode validation passed.");
    return 0;
}
