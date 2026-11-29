#include "gamemode.h"

#include "gbmode_ctl.h"
#include "l10n.h"
#include "menu_mgr.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// SYSTEM > GAME MODE (lane gbmode1, FPGA 18.34): how a game runs.
//   AUTO  what the cartridge asks for      GB   original Game Boy      GBC  Game Boy Color
// THIS: the running game's own mode (SAME = the one for all games), ALL: every game that has none, LOGO: the Game Boy
// boot logo when a game starts. A: CHANGE, then UP / DOWN: the row, LEFT / RIGHT: its value, A: apply, B: back (the
// D-pad is captured while changing). A game that can run in both modes starts again when its mode changes.
// Same layout as SYSTEM > CLOCK (x 77, y 46, 9 px a row, seven rows).
enum {
    kTextLen = 24,
    kTextBytes = L10N_ROW_BYTES(kTextLen),   // jpmenu1: a row is kTextLen CHARACTERS of up to 3 bytes
    kX_px = 77,
    kY_px = 46,
    kRow_px = 9,
    kRows = 7,
    kThis = 0,
    kAll = 1,
    kLogo = 2,
    kFields = 3,
};

typedef struct {
    lv_obj_t *pLabel[kRows];
    uint8_t White;
    uint8_t Styled;
    bool Editing;
    int Sel;
    int V[kFields];      // THIS: -1 SAME, 0..2; ALL: 0..2; LOGO: 0..1
} GameMode_t_;

static GameMode_t_ _Ctx;

static const char *const kModeName[3] = { TRK("AUTO"), TRK("GB"), TRK("GBC") };

static void Load(void)
{
    GbMode_t Own;
    _Ctx.V[kThis] = GbModeCtl_GameOwn(&Own) ? (int)Own : -1;
    _Ctx.V[kAll] = (int)GbModeCtl_All();
    _Ctx.V[kLogo] = GbModeCtl_Logo();
}

static OSD_Result_t OnCapture(const Button_t Button, const ButtonState_t State, void *arg);

static void SetEditing(bool On)
{
    _Ctx.Editing = On;
    MenuMgr_SetCapture(On ? OnCapture : NULL);
}

static int First(void)
{
    return GbModeCtl_HaveGame() ? kThis : kAll;
}

static void Step(int Dir)
{
    int *v = &_Ctx.V[_Ctx.Sel];
    const int lo = _Ctx.Sel == kThis ? -1 : 0;
    const int hi = _Ctx.Sel == kLogo ? 1 : 2;
    *v += Dir;
    if (*v > hi) *v = lo;
    if (*v < lo) *v = hi;
}

static void Commit(void)
{
    GbModeCtl_SetAll((GbMode_t)_Ctx.V[kAll]);
    GbModeCtl_SetLogo(_Ctx.V[kLogo]);
    if (GbModeCtl_HaveGame()) GbModeCtl_SetGame(_Ctx.V[kThis]);
    (void)GbModeCtl_Apply();
    SetEditing(false);
}

static OSD_Result_t OnCapture(const Button_t Button, const ButtonState_t State, void *arg)
{
    (void)arg;
    if (State != kButtonState_Pressed) return kOSD_Result_Ok;
    switch (Button)
    {
    case kButton_Up: _Ctx.Sel = _Ctx.Sel > First() ? _Ctx.Sel - 1 : kFields - 1; break;
    case kButton_Down: _Ctx.Sel = _Ctx.Sel < kFields - 1 ? _Ctx.Sel + 1 : First(); break;
    case kButton_Left: Step(-1); break;
    case kButton_Right: Step(1); break;
    case kButton_A: Commit(); break;
    case kButton_B: SetEditing(false); break;
    default: break;
    }
    return kOSD_Result_Ok;
}

static void Line(lv_obj_t *pScreen, int i, bool White, const char *Text)
{
    const uint8_t bit = (uint8_t)(1u << i);
    if (_Ctx.pLabel[i] == NULL)
    {
        _Ctx.pLabel[i] = lv_label_create(pScreen);
        lv_obj_align(_Ctx.pLabel[i], LV_ALIGN_TOP_LEFT, kX_px, kY_px + kRow_px * i);
        _Ctx.Styled &= (uint8_t)~bit;
        lv_obj_move_foreground(_Ctx.pLabel[i]);
    }
    if (!(_Ctx.Styled & bit) || !(_Ctx.White & bit) != !White)
    {
        if (_Ctx.Styled & bit) lv_obj_remove_style(_Ctx.pLabel[i], (_Ctx.White & bit) ? OSD_GetStyleTextWhite() : OSD_GetStyleTextGrey(), 0);
        lv_obj_add_style(_Ctx.pLabel[i], White ? OSD_GetStyleTextWhite() : OSD_GetStyleTextGrey(), 0);
        _Ctx.Styled |= bit;
        _Ctx.White = White ? (uint8_t)(_Ctx.White | bit) : (uint8_t)(_Ctx.White & ~bit);
    }
    char t[kTextBytes];
    L10n_CopyRow(t, sizeof t, Text, kTextLen - 1);   // at most kTextLen - 1 CHARACTERS (never half of one)
    const char *cur = lv_label_get_text(_Ctx.pLabel[i]);
    if (cur == NULL || strcmp(cur, t) != 0) lv_label_set_text(_Ctx.pLabel[i], t);
}

static void Value(char *Out, const char *Name, int Field, int V, bool On)
{
    const char *v = Field == kLogo ? (V ? TR("ON") : TR("OFF")) : (V < 0 ? TR("SAME") : TR(kModeName[V]));
    snprintf(Out, kTextBytes, On ? "%s  <  %s  >" : "%s  %s", TR(Name), v);
}

OSD_Result_t GameMode_Draw(void *arg)
{
    if (arg == NULL) return kOSD_Result_Err_NullDataPtr;
    lv_obj_t *const pScreen = (lv_obj_t *const)arg;
    char R[kRows][kTextBytes] = { "" };
    bool W[kRows] = { false };
    const bool Have = GbModeCtl_HaveGame();
    int Kind = Have ? (int)GbMode_Kind(GbModeCtl_GameFlag()) : -1;

    snprintf(R[0], kTextBytes, "%s", TR("GAME  MODE"));
    W[0] = true;
    snprintf(R[1], kTextBytes, "%s", Kind < 0 ? TR("NO  GAME  YET") : Kind == kGbKind_Gb ? TR("A  GB  GAME") : Kind == kGbKind_Both ? TR("A  GB  AND  GBC  GAME") : TR("A  GBC  GAME"));
    if (!_Ctx.Editing) Load();
    if (Have) Value(R[2], TRK("THIS:"), kThis, _Ctx.V[kThis], _Ctx.Editing && _Ctx.Sel == kThis);
    Value(R[3], TRK("ALL:"), kAll, _Ctx.V[kAll], _Ctx.Editing && _Ctx.Sel == kAll);
    Value(R[4], TRK("LOGO:"), kLogo, _Ctx.V[kLogo], _Ctx.Editing && _Ctx.Sel == kLogo);
    W[2] = Have && (!_Ctx.Editing || _Ctx.Sel == kThis);
    W[3] = !_Ctx.Editing || _Ctx.Sel == kAll;
    W[4] = !_Ctx.Editing || _Ctx.Sel == kLogo;
    if (_Ctx.Editing)
    {
        if (Kind == kGbKind_Both) snprintf(R[5], kTextBytes, "%s", TR("MAY  START  AGAIN"));
        else if (Kind == kGbKind_Color) snprintf(R[5], kTextBytes, "%s", TR("GBC  ONLY"));
        snprintf(R[6], kTextBytes, "%s", TR("A:  OK    B:  BACK"));
        W[6] = true;
    }
    else
    {
        snprintf(R[6], kTextBytes, "%s", TR("A:  CHANGE"));
        W[6] = true;
    }
    for (int i = 0; i < kRows; i++) Line(pScreen, i, W[i], R[i]);
    return kOSD_Result_Ok;
}

OSD_Result_t GameMode_OnButton(const Button_t Button, const ButtonState_t State, void *arg)
{
    (void)arg;
    if (State == kButtonState_Pressed && Button == kButton_A && !_Ctx.Editing)
    {
        Load();
        _Ctx.Sel = First();
        SetEditing(true);
    }
    return kOSD_Result_Ok;
}

OSD_Result_t GameMode_OnTransition(void *arg)
{
    (void)arg;
    if (_Ctx.Editing) SetEditing(false);
    for (int i = 0; i < kRows; i++)
    {
        if (_Ctx.pLabel[i] != NULL)
        {
            lv_obj_del(_Ctx.pLabel[i]);
            _Ctx.pLabel[i] = NULL;
        }
    }
    _Ctx.Styled = 0;
    return kOSD_Result_Ok;
}
