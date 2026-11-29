#include "language.h"

#include "l10n.h"
#include "lvgl.h"
#include "osd_shared.h"
#include "esp_log.h"

#include <stdio.h>
#include <string.h>

// SYSTEM > LANGUAGE. The row in the list says LANGUAGE in every language (it is the one label that is never translated, so
// a reader of any language finds it again), and the page lists every language by its own name, in its own font:
//     >ENGLISH
//      日本語
// The picked one is white. A: the next language, B: the one before.
enum {
    kX_px = 77,
    kY_px = 46,
    kRow_px = 9,
    kNames = 6,       // rows 0..5 hold the names, row 6 the hint
};

static const char *TAG = "Language";

typedef struct {
    lv_obj_t *pName[kNames];
    lv_obj_t *pHint;
} Language_t;

static Language_t _Ctx;

static void Draw1(lv_obj_t *pScreen, lv_obj_t **pp, int row, const char *Text, bool White, const lv_font_t *Font)
{
    if (*pp == NULL)
    {
        *pp = lv_label_create(pScreen);
        lv_obj_align(*pp, LV_ALIGN_TOP_LEFT, kX_px, kY_px + kRow_px * row);
        lv_obj_add_style(*pp, White ? OSD_GetStyleTextWhite() : OSD_GetStyleTextGrey(), 0);
        if (Font != NULL) lv_obj_set_style_text_font(*pp, Font, 0);   // the name is drawn in the language's own font
    }
    const char *cur = lv_label_get_text(*pp);
    if (cur == NULL || strcmp(cur, Text) != 0) lv_label_set_text(*pp, Text);
    lv_obj_move_foreground(*pp);
}

OSD_Result_t Language_Draw(void *arg)
{
    if (arg == NULL) return kOSD_Result_Err_NullDataPtr;
    lv_obj_t *const pScreen = (lv_obj_t *)arg;

    const int cur = L10n_Get();
    const int n = L10n_Count() < kNames ? L10n_Count() : kNames;
    for (int i = 0; i < n; i++)
    {
        char t[48];
        snprintf(t, sizeof t, "%s%s", i == cur ? ">" : " ", L10n_Name(i));
        Draw1(pScreen, &_Ctx.pName[i], i, t, i == cur, (const lv_font_t *)L10n_Font(i));
    }
    Draw1(pScreen, &_Ctx.pHint, 6, TR("A:  NEXT"), true, NULL);
    return kOSD_Result_Ok;
}

OSD_Result_t Language_OnTransition(void *arg)
{
    (void)arg;
    for (int i = 0; i < kNames; i++)
    {
        if (_Ctx.pName[i] != NULL) { lv_obj_del(_Ctx.pName[i]); _Ctx.pName[i] = NULL; }
    }
    if (_Ctx.pHint != NULL) { lv_obj_del(_Ctx.pHint); _Ctx.pHint = NULL; }
    return kOSD_Result_Ok;
}

static void Pick(int lang)
{
    Language_OnTransition(NULL);
    L10n_Set(lang);
    OSD_ApplyLanguageFont();
    const OSD_Result_t r = Settings_Update(kSettingKey_Language, (uint32_t)L10n_Get());
    if (r != kOSD_Result_Ok) ESP_LOGE(TAG, "language save failed: %d", r);
}

OSD_Result_t Language_OnButton(const Button_t Button, const ButtonState_t State, void *arg)
{
    (void)arg;
    if (State != kButtonState_Pressed) return kOSD_Result_Ok;
    const int n = L10n_Count();
    if (Button == kButton_A) Pick((L10n_Get() + 1) % n);
    else if (Button == kButton_B) Pick((L10n_Get() + n - 1) % n);
    return kOSD_Result_Ok;
}

OSD_Result_t Language_ApplySetting(SettingValue_t const *const pValue)
{
    if (pValue == NULL) return kOSD_Result_Err_NullDataPtr;
    if (pValue->eType != kSettingDataType_U8) return kOSD_Result_Err_UnexpectedSettingDataType;
    L10n_Set(pValue->U8 < L10n_Count() ? pValue->U8 : 0);   // a number this build has no language for: English
    return kOSD_Result_Ok;
}
