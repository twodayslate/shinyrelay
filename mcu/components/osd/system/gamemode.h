#pragma once

#include "osd_shared.h"

// SYSTEM > GAME MODE (lane gbmode1, FPGA 18.34): Game Boy or Game Boy Color mode for a game, and the boot logo.
OSD_Result_t GameMode_Draw(void *arg);
OSD_Result_t GameMode_OnButton(const Button_t Button, const ButtonState_t State, void *arg);
OSD_Result_t GameMode_OnTransition(void *arg);
