#pragma once
// The GAME MODE controller (lane gbmode1): the settings (NVS), the game the FPGA reports, and what to send/do about it.
// The logic is in gbmode.c (host tested); this file is the state and the NVS.
#include "gbmode.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    void (*SendOpts)(uint8_t Opts);     // MCU -> FPGA boot options (command 0xF)
    void (*SendPalette)(void);          // the palette is worked out again
    void (*Restart)(void);              // reset the Game Boy (closes the menu first when it is open)
} GbModeHooks_t;

void GbModeCtl_Init(const GbModeHooks_t *Hooks);   // loads the settings; sends the options
GbMode_t GbModeCtl_All(void);
int GbModeCtl_Logo(void);
void GbModeCtl_SetAll(GbMode_t Mode);
void GbModeCtl_SetLogo(int On);

// the game the FPGA last reported
bool GbModeCtl_HaveGame(void);
uint8_t GbModeCtl_GameFlag(void);                  // its $143
bool GbModeCtl_GameOwn(GbMode_t *Own);             // true when it has an own mode
void GbModeCtl_SetGame(int Mode);                  // 0 AUTO, 1 GB, 2 GBC, -1 the mode for all games
GbMode_t GbModeCtl_Effective(void);                // for the running game

// 1 when a change needs the Game Boy restarted to show (a dual-mode game running in the other mode)
bool GbModeCtl_NeedsRestart(void);
// after the page's changes: send the options, work the palette out again, restart when needed. Returns true when it restarts.
bool GbModeCtl_Apply(void);

// status channel 8 of the FPGA (payload, length); OsdOpen: do not restart under the menu
void GbModeCtl_OnStatus(const uint8_t *Payload, uint8_t Len, bool OsdOpen);

// the running game changed kind (Game Boy <-> Game Boy Color): a mode other than AUTO decides the palette of a Game Boy game
void GbModeCtl_OnKindChange(void);

// the palette for a Game Boy game: the player's Stored one, or the mode's (StyleID numbering of style.h)
int GbModeCtl_Palette(int Stored, int StyleDefault, int StyleDmg1, int StyleDmg2);
uint8_t GbModeCtl_Opts(void);                      // what is to be sent (also for SendAll)
