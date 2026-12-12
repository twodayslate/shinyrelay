/* Production image selection and session ownership; no USB or cartridge I/O. */
#include <assert.h>
#include <stdio.h>
#include "../cf_esp.c"

static unsigned cycles, holds, boots;
static void line(void *u, const char *s) { (void)u; (void)s; }
static void cycle(void *u) { (void)u; cycles++; }
static void hold(void *u, int n) { (void)u; holds += !!n; }
static void boot(void *u, int n) { (void)u; boots += !!n; }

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
    puts("EverDrive image selection, busy-session and mode validation passed.");
    return 0;
}
