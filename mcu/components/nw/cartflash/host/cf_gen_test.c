/* cf_gen_test.c: lane cartbak1: cf_gen_map, the rules for reading an ordinary cartridge by its header (no flash chip).
   The mappers read (none, MBC1 up to 512 KiB, MBC3 with and without the clock, MBC5), the sizes, and every refusal:
   no game, MBC2, bigger MBC1, other mappers, ROM codes the unit does not know. */
#include <stdio.h>
#include <string.h>
#include "../cf_esp.h"

static int fails, passes;
static void check(int ok, const char *what) { if (ok) passes++; else { fails++; printf("FAIL: %s\n", what); } }
static const uint8_t k_logo[48] = {
    0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B, 0x03, 0x73, 0x00, 0x83, 0x00, 0x0C, 0x00, 0x0D,
    0x00, 0x08, 0x11, 0x1F, 0x88, 0x89, 0x00, 0x0E, 0xDC, 0xCC, 0x6E, 0xE6, 0xDD, 0xDD, 0xD9, 0x99,
    0xBB, 0xBB, 0x67, 0x63, 0x6E, 0x0E, 0xEC, 0xCC, 0xDD, 0xDC, 0x99, 0x9F, 0xBB, 0xB9, 0x33, 0x3E,
};
/* hdr80: bytes 0x100..0x14F */
static void hdr(uint8_t h[80], uint8_t type, uint8_t romsz, uint8_t ramsz)
{
    memset(h, 0, 80);
    memcpy(h + 4, k_logo, sizeof k_logo);
    memcpy(h + 0x34, "TEST", 4);
    h[0x47] = type; h[0x48] = romsz; h[0x49] = ramsz;
    uint8_t c = 0;
    for (int i = 0x34; i < 0x4D; i++) c = (uint8_t)(c - h[i] - 1);
    h[0x4D] = c;
}
static int map(uint8_t type, uint8_t romsz, uint8_t ramsz, cf_gen_t *g) { uint8_t h[80]; hdr(h, type, romsz, ramsz); return cf_gen_map(h, g); }

int main(void)
{
    cf_gen_t g;
    check(map(0x13, 4, 3, &g) == 0 && g.mbc == CP_MBC3 && g.battery && !g.rtc && g.rom == 0x80000 && g.ram == 0x8000, "MBC3+RAM+BATTERY 512 KiB, 32 KiB");
    check(map(0x10, 4, 2, &g) == 0 && g.mbc == CP_MBC3 && g.battery && g.rtc && g.ram == 0x2000, "MBC3+TIMER+RAM+BATTERY (Pokemon Gold): the clock is not read, the RAM is");
    check(map(0x0F, 3, 0, &g) == 0 && g.rtc && g.ram == 0, "MBC3+TIMER+BATTERY with no RAM");
    check(map(0x11, 3, 0, &g) == 0 && g.mbc == CP_MBC3 && !g.battery && g.ram == 0, "MBC3, nothing else");
    check(map(0x1B, 6, 3, &g) == 0 && g.mbc == CP_MBC5 && g.rom == 0x200000 && g.ram == 0x8000 && g.battery, "MBC5+RAM+BATTERY 2 MiB");
    check(map(0x19, 8, 0, &g) == 0 && g.mbc == CP_MBC5 && g.rom == 0x800000 && !g.battery, "MBC5 8 MiB reads (the unit's staging decides the rest)");
    check(map(0x1E, 5, 3, &g) == 0 && g.battery && g.ram == 0x8000, "MBC5+RUMBLE+RAM+BATTERY");
    check(map(0x03, 4, 2, &g) == 0 && g.mbc == CP_MBC1 && g.rom == 0x80000 && g.ram == 0x2000, "MBC1+RAM+BATTERY 512 KiB, 8 KiB");
    check(map(0x01, 2, 0, &g) == 0 && g.mbc == CP_MBC1 && !g.battery && g.ram == 0, "MBC1 128 KiB no RAM");
    check(map(0x01, 3, 0, &g) == 0 && g.mbc == CP_MBC1 && g.rom == 0x40000, "MBC1 at 256 KiB");
    check(map(0x00, 0, 0, &g) == 0 && g.mbc == CP_MBC_NONE && g.rom == 0x8000 && g.ram == 0, "a 32 KiB game with no mapper (Tetris)");
    check(map(0x09, 0, 2, &g) == 0 && g.mbc == CP_MBC_NONE && g.battery && g.ram == 0x2000, "ROM+RAM+BATTERY, no mapper");
    check(map(0x03, 3, 1, &g) == 0 && g.ram == 0x800, "a 2 KiB RAM");
    check(map(0x03, 4, 0, &g) == 0 && g.ram == 0, "RAM type with code 0: no RAM");
    check(map(0x01, 4, 2, &g) == 0 && g.ram == 0, "a type with no RAM does not get one from the RAM code");
    /* the refusals */
    check(map(0x06, 0, 0, &g) != 0 && strstr(g.why, "MAPPER"), "MBC2+BATTERY (4-bit RAM, banks at an odd address): refused");
    check(map(0x05, 0, 0, &g) != 0, "MBC2: refused");
    check(map(0x03, 5, 2, &g) != 0, "MBC1 at 1 MiB (bank 0x20 aliases, banking mode 1): refused");
    check(map(0x01, 6, 0, &g) != 0, "MBC1 at 2 MiB: refused");
    check(map(0x20, 5, 0, &g) != 0, "MBC6: refused");
    check(map(0x22, 5, 3, &g) != 0, "MBC7: refused");
    check(map(0xFC, 5, 0, &g) != 0, "the Pocket Camera: refused");
    check(map(0xFF, 5, 3, &g) != 0, "HuC1: refused");
    check(map(0xFE, 5, 0, &g) != 0, "HuC3: refused");
    check(map(0x0B, 5, 0, &g) != 0, "MMM01: refused");
    check(map(0x1B, 9, 3, &g) != 0 && strstr(g.why, "SIZE"), "a ROM size code the unit does not know: refused");
    check(map(0x00, 1, 0, &g) != 0, "no mapper with more than 32 KiB: refused");
    check(map(0x1B, 4, 4, &g) == 0 && g.ram == 0 && g.ram_big && g.battery, "a 128 KiB save: the game reads, the save is marked too big");
    check(map(0x1B, 4, 5, &g) == 0 && g.ram == 0 && g.ram_big, "a 64 KiB save: marked too big");
    {
        uint8_t h[80];
        hdr(h, 0x1B, 4, 3);
        h[4] ^= 0xFF;
        check(cf_gen_map(h, &g) != 0 && strstr(g.why, "NO GAME") == NULL && strstr(g.why, "NO  GAME"), "a cartridge with no logo: NO  GAME");
        hdr(h, 0x1B, 4, 3);
        h[0x4D] ^= 1;
        check(cf_gen_map(h, &g) != 0, "a header checksum that is wrong: refused");
    }
    printf("cf_gen: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
