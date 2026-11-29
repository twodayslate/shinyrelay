#pragma once
#include "osd_shared.h"
typedef enum SettingKey { kSettingKey_Language = 0 } SettingKey_t;
typedef enum SettingDataType { kSettingDataType_U8 } SettingDataType_t;
typedef struct SettingValue { SettingDataType_t eType; union { uint8_t U8; uint32_t U32; }; } SettingValue_t;
OSD_Result_t Settings_Update(const SettingKey_t eKey, const uint32_t Value);
