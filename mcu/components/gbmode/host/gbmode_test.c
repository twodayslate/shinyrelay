// Mac test of the GAME MODE logic (lane gbmode1). make test
#include "../gbmode.c"
#include <stdio.h>

static int Fails, Checks;
#define CHECK(c, m) do { Checks++; if (!(c)) { Fails++; printf("FAIL: %s (line %d)\n", m, __LINE__); } } while (0)

enum { kDef = 0, kDmg1 = 13, kDmg2 = 14, kRed = 5 };

int main(void)
{
    GbModeTable_t T = {0};
    // options
    CHECK(GbMode_Opts(kGbMode_Auto, 0) == 0, "auto no logo");
    CHECK(GbMode_Opts(kGbMode_Gbc, 0) == 0, "gbc is what the cart does: no option");
    CHECK(GbMode_Opts(kGbMode_Gb, 0) == kGbOpt_Gb, "gb");
    CHECK(GbMode_Opts(kGbMode_Gb, 1) == (kGbOpt_Gb | kGbOpt_Logo), "gb + logo");
    CHECK(GbMode_Opts(kGbMode_Auto, 1) == kGbOpt_Logo, "logo alone");
    // per game over all games
    CHECK(GbMode_Effective(&T, 1, 0x112233, kGbMode_Gbc) == kGbMode_Gbc, "no entry: all games");
    GbModeTable_Set(&T, 0x112233, kGbMode_Gb);
    CHECK(GbMode_Effective(&T, 1, 0x112233, kGbMode_Gbc) == kGbMode_Gb, "own mode wins");
    CHECK(GbMode_Effective(&T, 0, 0x112233, kGbMode_Gbc) == kGbMode_Gbc, "no key: all games");
    CHECK(GbMode_Effective(&T, 1, 0x445566, kGbMode_Gbc) == kGbMode_Gbc, "other game: all games");
    GbModeTable_Set(&T, 0x112233, kGbMode_Auto);   // AUTO is an own mode too
    CHECK(GbMode_Effective(&T, 1, 0x112233, kGbMode_Gb) == kGbMode_Auto && T.N == 1, "update in place");
    GbModeTable_Forget(&T, 0x112233);
    CHECK(T.N == 0 && GbMode_Effective(&T, 1, 0x112233, kGbMode_Gb) == kGbMode_Gb, "forget");
    // newest first, the oldest goes
    for (uint32_t k = 1; k <= 20; k++) GbModeTable_Set(&T, k, kGbMode_Gb);
    CHECK(T.N == kGbMode_Slots && T.Key[0] == 20 && T.Key[15] == 5, "16 newest kept");
    CHECK(!GbModeTable_Get(&T, 4, NULL) && GbModeTable_Get(&T, 5, NULL), "oldest forgotten");
    GbModeTable_Set(&T, 5, kGbMode_Gbc);
    CHECK(T.Key[0] == 5 && T.N == kGbMode_Slots, "touched game moves to front");
    // pack / unpack
    uint8_t buf[kGbMode_PackSize];
    CHECK(GbModeTable_Pack(&T, buf) == kGbMode_PackSize, "pack size");
    GbModeTable_t U;
    CHECK(GbModeTable_Unpack(&U, buf, sizeof buf) == 0 && U.N == T.N && U.Key[0] == 5 && U.Mode[0] == kGbMode_Gbc && U.Key[15] == T.Key[15], "round trip");
    buf[4] = 9;
    CHECK(GbModeTable_Unpack(&U, buf, sizeof buf) == -1 && U.N == 0, "bad mode refused");
    buf[0] = 99;
    CHECK(GbModeTable_Unpack(&U, buf, sizeof buf) == -1, "bad count refused");
    CHECK(GbModeTable_Unpack(&U, buf, 3) == -1, "short refused");
    // keys
    CHECK(GbMode_Key(0xAB, 0xCD, 0xEF) == 0xABCDEF, "key");
    // palettes of a Game Boy game
    CHECK(GbMode_Palette(kGbMode_Auto, kDef, kDef, kDmg1, kDmg2, 0) == kDef, "auto keeps default");
    CHECK(GbMode_Palette(kGbMode_Auto, kDmg2, kDef, kDmg1, kDmg2, 0) == kDmg2, "auto keeps dmg2");
    CHECK(GbMode_Palette(kGbMode_Gb, kDef, kDef, kDmg1, kDmg2, 0) == kDmg1, "gb: default -> DMG1");
    CHECK(GbMode_Palette(kGbMode_Gb, kRed, kDef, kDmg1, kDmg2, 0) == kRed, "gb: the player's palette stays");
    CHECK(GbMode_Palette(kGbMode_Gb, kDef, kDef, kDmg1, kDmg2, 1) == kDef, "hotkey palette wins");
    CHECK(GbMode_Palette(kGbMode_Gbc, kDmg1, kDef, kDmg1, kDmg2, 0) == kDef, "gbc: DMG1 -> colorization");
    CHECK(GbMode_Palette(kGbMode_Gbc, kDmg2, kDef, kDmg1, kDmg2, 0) == kDef, "gbc: DMG2 -> colorization");
    CHECK(GbMode_Palette(kGbMode_Gbc, kRed, kDef, kDmg1, kDmg2, 0) == kRed, "gbc: a colour palette stays");
    // kinds
    CHECK(GbMode_Kind(0x00) == kGbKind_Gb && GbMode_Kind(0x80) == kGbKind_Both && GbMode_Kind(0xC0) == kGbKind_Color, "kinds");
    // what to do when the FPGA reports a game
    CHECK(GbMode_OnGame(0, 0, 0x80) == kGbAct_None, "same: nothing");
    CHECK(GbMode_OnGame(kGbOpt_Gb, 0, 0x80) == kGbAct_Restart, "dual-mode booted in colour, GB wanted: restart");
    CHECK(GbMode_OnGame(0, kGbOpt_Gb, 0x80) == kGbAct_Restart, "dual-mode booted in GB, colour wanted: restart");
    CHECK(GbMode_OnGame(kGbOpt_Gb, 0, 0x00) == kGbAct_Resend, "Game Boy game: no restart (a palette)");
    CHECK(GbMode_OnGame(kGbOpt_Gb, 0, 0xC0) == kGbAct_Resend, "colour only game: no restart");
    CHECK(GbMode_OnGame(kGbOpt_Logo, 0, 0x80) == kGbAct_Resend, "logo alone: next start");
    CHECK(GbMode_OnGame(kGbOpt_Logo | kGbOpt_Gb, kGbOpt_Gb, 0x80) == kGbAct_Resend, "logo differs, mode same");
    printf("gbmode: %d checks, %d failed\n", Checks, Fails);
    return Fails ? 1 : 0;
}
