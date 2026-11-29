/* host stub of osd_shared.h for games_shots.c */
#pragma once
#include "lvgl.h"
#include <stdint.h>
#include <stdbool.h>
typedef enum { kOSD_Result_Ok, kOSD_Result_Err_NullDataPtr, kOSD_Result_Err_UnexpectedSettingDataType } OSD_Result_t;
typedef enum { kButton_A, kButton_B, kButton_Up, kButton_Down, kButton_Left, kButton_Right, kButton_Select, kButton_Start } Button_t;
typedef enum { kButtonState_Pressed, kButtonState_Released } ButtonState_t;
typedef OSD_Result_t (*fnOSDButtonCb_t)(const Button_t, const ButtonState_t, void *);
lv_style_t *OSD_GetStyleTextWhite(void);
lv_style_t *OSD_GetStyleTextGrey(void);
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(x[0]))

typedef struct OSD_Widget { void *Node[2]; void *FocusNode[2]; void *pFocusNodeArg; OSD_Result_t (*fnDraw)(void *); OSD_Result_t (*fnOnTransition)(void *); fnOSDButtonCb_t fnOnButton; const char *Name; } OSD_Widget_t;
lv_style_t *OSD_GetStyleTextWhite_L(void);
lv_style_t *OSD_GetStyleTextBlack(void);
void OSD_ApplyLanguageFont(void);
