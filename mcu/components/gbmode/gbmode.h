#pragma once
// GAME MODE (lane gbmode1, FPGA 18.34): how a game runs, Game Boy or Game Boy Color, and the boot logo. Portable C, no
// ESP-IDF: the Mac test host/gbmode_test.c includes gbmode.c.
//
//   AUTO  what the cartridge asks for (today's behaviour)
//   GB    original Game Boy: a Game Boy game keeps the green DMG look (palette DMG1 unless the player picked another
//         palette); a game that can run in both modes ($143 = $80) is run in Game Boy mode (the boot ROM sees a cart
//         without the colour flag)
//   GBC   Game Boy Color: a Game Boy game gets the colorization palettes (palette DEFAULT, or a colour one the player
//         picked; never DMG1/DMG2); a dual-mode game runs in colour mode (as AUTO does)
// A cart that only runs in colour ($143 bit 6) cannot run in Game Boy mode and ignores GB.
//
// One mode for all games, and an own mode per game (up to 16 games, newest first, the oldest forgotten). A game is known
// by 3 header bytes the FPGA reports: the header checksum ($14D) and the global checksum ($14E, $14F).
#include <stddef.h>
#include <stdint.h>

typedef enum { kGbMode_Auto = 0, kGbMode_Gb = 1, kGbMode_Gbc = 2, kGbMode_N } GbMode_t;

enum {
    kGbOpt_Gb   = 1,   // FPGA boot option bit 0: play a dual-mode game in Game Boy mode
    kGbOpt_Logo = 2,   // bit 1: the boot logo
    kGbMode_Slots = 16,
    kGbMode_PackSize = 1 + kGbMode_Slots * 4,
};

typedef struct {
    uint32_t Key[kGbMode_Slots];     // 24 bit game key
    uint8_t Mode[kGbMode_Slots];
    uint8_t N;
} GbModeTable_t;

// the key from the status bytes (b4 $14D, b5 $14E, b6 $14F)
uint32_t GbMode_Key(uint8_t b4, uint8_t b5, uint8_t b6);

// the FPGA boot options for a mode and the logo setting
uint8_t GbMode_Opts(GbMode_t Effective, int Logo);

// the mode a game runs with: its own, else the one for all games
GbMode_t GbMode_Effective(const GbModeTable_t *T, int HaveKey, uint32_t Key, GbMode_t All);

// 1 when the game has an own mode (it is then in *Own)
int GbModeTable_Get(const GbModeTable_t *T, uint32_t Key, GbMode_t *Own);
void GbModeTable_Set(GbModeTable_t *T, uint32_t Key, GbMode_t Mode);   // newest first
void GbModeTable_Forget(GbModeTable_t *T, uint32_t Key);               // back to the mode for all games

// the palette a Game Boy (not colour) game is shown with: Stored is the player's palette (StyleID numbering)
int GbMode_Palette(GbMode_t Effective, int Stored, int StyleDefault, int StyleDmg1, int StyleDmg2, int Hotkey);

// what to do when the FPGA reports a game (flag = $143)
typedef enum { kGbAct_None, kGbAct_Resend, kGbAct_Restart } GbAct_t;
// Wanted/Applied: boot options. A restart is only for a dual-mode game booted in the other mode than wanted; a change
// of the logo option alone is sent and waits for the next start.
GbAct_t GbMode_OnGame(uint8_t Wanted, uint8_t Applied, uint8_t Flag143);

// storage
size_t GbModeTable_Pack(const GbModeTable_t *T, uint8_t *Out);          // kGbMode_PackSize bytes
int GbModeTable_Unpack(GbModeTable_t *T, const uint8_t *In, size_t Len);   // 0 ok, -1 bad (T emptied)

// the kind of game from $143, for the page
typedef enum { kGbKind_Gb, kGbKind_Both, kGbKind_Color } GbKind_t;
GbKind_t GbMode_Kind(uint8_t Flag143);
