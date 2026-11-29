#include "osd_shared.h"
#include "color.h"
#include "lvgl.h"
#include "l10n.h"
#include <stdbool.h>

LV_FONT_DECLARE(chibit_mr);
LV_FONT_DECLARE(fingfai);
LV_FONT_DECLARE(jf_dot_k14);

static lv_style_t _StyleTextWhite;
static lv_style_t _StyleTextGrey;
static lv_style_t _StyleTextBlack;
static lv_style_t _StyleTextWhite_L;
static bool _StylesReady;

// The font every text style draws in: the language's (it falls back to fingfai for the Latin letters and digits).
static const lv_font_t *TextFont(void)
{
    const lv_font_t *f = (const lv_font_t *)L10n_Font(L10n_Get());
    return f ? f : &fingfai;
}

void OSD_ApplyLanguageFont(void)
{
    if (!_StylesReady) return;   // before OSD_Common_Init the styles take the font when they are made
    lv_style_set_text_font(&_StyleTextWhite, TextFont());
    lv_style_set_text_font(&_StyleTextGrey, TextFont());
    lv_style_set_text_font(&_StyleTextBlack, TextFont());
    lv_obj_report_style_change(NULL);   // every label draws again in the new font
}

OSD_Result_t OSD_Common_Init(void)
{
    lv_style_init(&_StyleTextWhite);
    lv_style_init(&_StyleTextGrey);
    lv_style_init(&_StyleTextBlack);
    lv_style_init(&_StyleTextWhite_L);

    lv_style_set_text_color(&_StyleTextWhite, lv_color_hex(kColor_White));
    lv_style_set_text_font(&_StyleTextWhite, TextFont());

    lv_style_set_text_color(&_StyleTextGrey,lv_color_hex(kColor_Grey));
    lv_style_set_text_font(&_StyleTextGrey, TextFont());

    lv_style_set_text_color(&_StyleTextBlack,lv_color_hex(kColor_Black));
    lv_style_set_text_font(&_StyleTextBlack, TextFont());

    lv_style_set_text_color(&_StyleTextWhite_L, lv_color_hex(kColor_White));
    lv_style_set_text_font(&_StyleTextWhite_L, &jf_dot_k14);

    _StylesReady = true;
    return kOSD_Result_Ok;
}

lv_style_t* OSD_GetStyleTextWhite(void)
{
    return &_StyleTextWhite;
}

lv_style_t* OSD_GetStyleTextGrey(void)
{
    return &_StyleTextGrey;
}

lv_style_t* OSD_GetStyleTextBlack(void)
{
    return &_StyleTextBlack;
}

lv_style_t* OSD_GetStyleTextWhite_L(void)
{
    return &_StyleTextWhite_L;
}
