#pragma once

#include "osd_shared.h"
#include "settings.h"

// SYSTEM > LANGUAGE (lane jpmenu1): the menu's language. A or B changes it at once and it is kept in NVS.
OSD_Result_t Language_Draw(void *arg);
OSD_Result_t Language_OnButton(const Button_t Button, const ButtonState_t State, void *arg);
OSD_Result_t Language_OnTransition(void *arg);
OSD_Result_t Language_ApplySetting(SettingValue_t const *const pValue);
