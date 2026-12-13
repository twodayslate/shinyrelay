#include "download.h"
#include "l10n.h"
#include "share.h"

#include "nw_dev.h"
#if CONFIG_NW_CARTFLASH
#include "cartflash/cf_x7.h"
#else
static int X7_DownloadDestination(void) { return 0; }
static void X7_SetDownloadDestination(int enabled) { (void)enabled; }
#endif
#include "osd_shared.h"
#include "lvgl.h"

#if CONFIG_NW_AIRDROP
#include "airdrop/receiver.h"
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// SYSTEM > DOWNLOAD (lane wifirecv1): "Send to my Chromatic" in an explicit receive mode.
// One action, RECEIVE GAME (A): the link stops, the unit asks the server for a short code and
// shows it; the sender types it on shinyrelay.com; the game is written to the cart. B cancels
// any time before the write starts. The install machine (nw/cartflash/cf_install.c) owns what
// the page shows (NW_CartView) and takes its buttons (NW_CartButton); this file only draws.
// Same layout as SYSTEM > NETWORK's rows (x 77, y 46, 9 px a row, seven rows).
enum {
    kTextLen = 24,
    kTextBytes = L10N_ROW_BYTES(kTextLen),   // jpmenu1: buffers hold kTextLen CHARACTERS of up to 3 bytes (the cut is L10n_CopyRow)
    kX_px = 77,
    kY_px = 46,
    kRow_px = 9,
    kRows = 7,
};

// No text cache of its own (static RAM is short: the TLS gate): the label's own text is compared.
typedef struct {
    lv_obj_t *pLabel[kRows];
    uint8_t White;      // bit i: row i is drawn white
    uint8_t Styled;     // bit i: row i has its style
    uint8_t ShareWhy;   // m110s: B: FROM A CHROMATIC did not start (kShare_*): said until a button
#if CONFIG_NW_AIRDROP
    uint8_t AirDropChoice;
    bool AirDropLocal;
#endif
} Download_t;

static Download_t _Ctx;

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
    L10n_CopyRow(t, sizeof t, Text, kTextLen - 1);   // at most kTextLen - 1 CHARACTERS, as every OSD row (a character is never cut)
    const char *cur = lv_label_get_text(_Ctx.pLabel[i]);
    if (cur == NULL || strcmp(cur, t) != 0) lv_label_set_text(_Ctx.pLabel[i], t);
}

static void Rows(lv_obj_t *pScreen, const char *const R[kRows], const bool W[kRows])
{
    for (int i = 0; i < kRows; i++) Line(pScreen, i, W[i], R[i] ? R[i] : "");
}

OSD_Result_t Download_Draw(void *arg)
{
    if (arg == NULL) return kOSD_Result_Err_NullDataPtr;
    lv_obj_t *const pScreen = (lv_obj_t *const)arg;
    {
        // lane share1: a share with another Chromatic (started here or on GAMES / PLAY) shows here while it runs
        ShareRows_t sr;
        if (Share_Rows(&sr)) { for (int i = 0; i < kRows; i++) Line(pScreen, i, (sr.White >> i) & 1u, sr.T[i]); return kOSD_Result_Ok; }
    }
    NwCartView_t v;
    NW_CartView(&v);
    if (_Ctx.ShareWhy && v.Kind == kNwCv_Menu)
    {
        // m110s: before, a receive that could not start did nothing at all
        const bool mem = _Ctx.ShareWhy == kShare_NoMemory;
        const char *R[kRows] = { TR("NOT  STARTED"), mem ? TR("NOT  ENOUGH  MEMORY") : TR("SOMETHING  ELSE  IS"), mem ? TR("TURN  IT  OFF  AND  ON") : TR("RUNNING:  WAIT"), "", "", TR("A:  OK"), "" };
        const bool W[kRows] = { true, false, false, false, false, true, false };
        Rows(pScreen, R, W);
        return kOSD_Result_Ok;
    }
    char a[kTextBytes], b[kTextBytes];
    // two rows of why: "ROW1|ROW2"
    char r1[kTextBytes] = "", r2[kTextBytes] = "";
    // the note is "ROW1|ROW2" from the install machine, in English: translated whole, else row by row
    (void)L10n_TrRow(v.Note, 0, r1, sizeof r1);
    (void)L10n_TrRow(v.Note, 1, r2, sizeof r2);
    switch (v.Kind)
    {
    case kNwCv_Getting:
    {
        const char *R[kRows] = { TR(v.Title), "", TR("THE  LINK  PAUSES"), TR("UNTIL  IT  IS  DONE"), "", "", TR("B:  CANCEL") };
        const bool W[kRows] = { true, false, false, false, false, false, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Code:
    {
        // the code, its letters apart: easy to read off the small panel
        int n = 0;
        for (int i = 0; v.Code[i] && n < kTextLen - 4; i++)
        {
            if (i) { a[n++] = ' '; a[n++] = ' '; }
            a[n++] = v.Code[i];
        }
        a[n] = '\0';
        if (v.Mins) snprintf(b, sizeof b, TR("%u  MIN  LEFT"), v.Mins);
        else snprintf(b, sizeof b, "%s", TR("A  GAME  CAME"));
        // 1.0.3: the server's 429 (its rate limits): the code stays, the unit asks again later
        const char *R[kRows] = { TR("YOUR  CODE"), a, TR("TYPE  IT  AT"), "SHINYRELAY.COM", v.Note[0] ? TR(v.Note) : TR("WAITING  FOR  A  GAME"), b, TR("B:  CANCEL") };
        const bool W[kRows] = { false, true, false, false, false, false, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Expired:
    {
        const char *R[kRows] = { TR("CODE  EXPIRED"), TR("NO  GAME  CAME"), "", "", "", TR("A:  NEW  CODE"), TR("B:  BACK") };
        const bool W[kRows] = { true, false, false, false, false, true, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Fail:
    {
        const char *R[kRows] = { r1, r2, "", "", "", TR("A:  TRY  AGAIN"), TR("B:  BACK") };
        const bool W[kRows] = { true, false, false, false, false, true, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Arrived:
    {
        const char *R[kRows] = { TR("GAME  ARRIVED"), v.Title, TR("GETTING  READY"), "", "", "", TR("B:  CANCEL") };
        const bool W[kRows] = { true, false, false, false, false, false, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Battery:
    {
        // it installs by itself once there is power (the charger); 1.0.5 (owner 2026-10-19): or A, INSTALL ANYWAY
        const char *R[kRows] = { TR("BATTERY  LOW"), v.Title, TR("CHARGE  IT  TO"), TR("INSTALL"), "", TR("A:  INSTALL  ANYWAY"), TR("B:  CANCEL") };
        const bool W[kRows] = { true, false, false, false, false, true, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Installing:
    {
        if (v.Backup)
        {
            // 1.0.6: the cart is read, then sent to the website (B stops it; nothing is written to the cart)
            char nb[48];   // jareview1: the note may be "SENDING  42%": the word translated, the number kept
            const char *R[kRows] = { TR("BACKING  UP"), v.Title, L10n_TrNum(v.Note, nb, sizeof nb), TR("KEEP  IT  ON  AND"), TR("NEAR  WI-FI"), "", TR("B:  STOP") };
            const bool W[kRows] = { true, false, true, false, false, false, true };
            Rows(pScreen, R, W);
            break;
        }
        // no buttons: the menu may be closed any time
        // 1.0.5: after INSTALL ANYWAY the one warning: the battery is low, keep it on
        const char *R[kRows] = { TR("INSTALLING"), v.Title, TR(v.Note), v.Anyway ? TR("LOW  BATTERY:  KEEP") : TR("KEEP  IT  ON  AND"),
                                 v.Anyway ? TR("IT  ON  NEAR  WI-FI") : TR("NEAR  WI-FI"), "", "" };
        const bool W[kRows] = { true, false, true, false, false, false, false };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Result:
    {
        // INSTALLED, or NOT INSTALLED + two rows of why
        // cartspeed2: A starts receive mode again (a second game right after the first), B closes
        const char *R[kRows] = { TR(v.Title), r1, r2, "", "", TR("A:  NEXT  GAME"), TR("B:  DONE") };   // (lane m110u: the result says where it went)
        const bool W[kRows] = { true, false, false, false, false, true, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Unfinished:
    {
        // an install that was cut off: the cart has no first block until it is finished
        const char *R[kRows] = { TR("INSTALL  NOT"), TR("FINISHED"), v.Title, v.Note[0] ? TR(v.Note) : TR("CART  WILL  NOT"), v.Note[0] ? "" : TR("START  UNTIL  DONE"),
                                 TR("A:  RESUME"), TR("B:  CANCEL") };
        const bool W[kRows] = { true, true, false, false, false, true, true };
        Rows(pScreen, R, W);
        break;
    }
    case kNwCv_Menu:
    default:
    {
        // lane share1: B receives from another Chromatic nearby (its SHARE), no website
        const bool sh = Share_Available();
        const bool x7 = X7_DownloadDestination();
        const char *R[kRows] = { TR("RECEIVE  A  GAME"), TR("SEND  ONE  FROM"), "SHINYRELAY.COM", x7 ? "EVERDRIVE X7 SD CARD" : "SENDER'S DESTINATION", "LEFT/RIGHT: DESTINATION",
                                 TR("A:  RECEIVE  GAME"), sh ? TR("B:  FROM A CHROMATIC") : "" };
        const bool W[kRows] = { true, false, false, false, false, true, true };
        Rows(pScreen, R, W);
        break;
    }
    }
    return kOSD_Result_Ok;
}

OSD_Result_t Download_OnButton(const Button_t Button, const ButtonState_t State, void *arg)
{
    (void)arg;
    if (State != kButtonState_Pressed) return kOSD_Result_Ok;
    if (_Ctx.ShareWhy) { if (Button == kButton_A || Button == kButton_B) _Ctx.ShareWhy = 0; return kOSD_Result_Ok; }
    if (Button == kButton_Left || Button == kButton_Right) {
        NwCartView_t v; NW_CartView(&v);
        if (v.Kind == kNwCv_Menu) X7_SetDownloadDestination(!X7_DownloadDestination());
        return kOSD_Result_Ok;
    }
    if (Button == kButton_B && Share_Available())
    {
        NwCartView_t v;
        NW_CartView(&v);
        if (v.Kind == kNwCv_Menu) { _Ctx.ShareWhy = (uint8_t)Share_RecvStart(NULL); return kOSD_Result_Ok; }
    }
    if (Button == kButton_A) NW_CartButton(1);
    else if (Button == kButton_B) NW_CartButton(0);
    return kOSD_Result_Ok;
}

static void ClearRows(void)
{
    for (int i = 0; i < kRows; i++)
    {
        if (_Ctx.pLabel[i] != NULL)
        {
            lv_obj_del(_Ctx.pLabel[i]);
            _Ctx.pLabel[i] = NULL;
        }
    }
    _Ctx.Styled = 0;
}

OSD_Result_t Download_OnTransition(void *arg)
{
    (void)arg;
    Share_HostLeft();                   // lane share1
    _Ctx.ShareWhy = 0;
    ClearRows();
    return kOSD_Result_Ok;
}

#if CONFIG_NW_AIRDROP
static bool AirDropCanStart(AirDropState state)
{
    return state == AirDropIdle || state == AirDropComplete || state == AirDropFailed || state == AirDropSaveFailed;
}

OSD_Result_t AirDrop_Draw(void *arg)
{
    if (arg == NULL) return kOSD_Result_Err_NullDataPtr;
    const AirDropState state = NwAirDrop_State();
    static const char *const message[] = {
        [AirDropIdle] = "RECEIVE  A  GB/GBC  ROM",
        [AirDropStarting] = "STARTING...",
        [AirDropListening] = "SEND  TO  CHROMATIC",
        [AirDropPending] = "ACCEPT  THIS  ROM?",
        [AirDropReceiving] = "RECEIVING...",
        [AirDropSaving] = "FINISHING  TRANSFER...",
        [AirDropComplete] = "TRANSFER  COMPLETE",
        [AirDropFailed] = "TRANSFER  FAILED",
        [AirDropSaveFailed] = "COULD  NOT  SAVE",
        [AirDropApproved] = "WAITING  FOR  ROM",
        [AirDropConfirmCartridge] = "OVERWRITE  CARTRIDGE?",
        [AirDropWritingCartridge] = "WRITING  CARTRIDGE...",
        [AirDropUnpackingCartridge] = "UNPACKING  ROM...",
        [AirDropCanceling] = "CANCELING...",
    };
    static const char *const choices[AirDropDestinationCount] = {
        [AirDropAuto] = "AUTO",
        [AirDropDevice] = "ON  CHROMATIC",
        [AirDropSdCard] = "SD  CARD",
        [AirDropPlayNow] = "PLAY  NOW",
        [AirDropCartridge] = "CARTRIDGE",
        [AirDropEverDrive] = "EVERDRIVE X7 SD CARD",
    };
    const bool x7Saving = state == AirDropSaving && NwAirDrop_Destination() == AirDropEverDrive;
    const bool writing = state == AirDropWritingCartridge || x7Saving;
    const bool canStart = AirDropCanStart(state);
    if (state == AirDropSaveFailed && NwAirDrop_Destination() == AirDropCartridge)
        _Ctx.AirDropChoice = AirDropCartridge;
    const AirDropDestination choice = canStart ? (AirDropDestination)_Ctx.AirDropChoice : NwAirDrop_Destination();
    const bool local = canStart ? _Ctx.AirDropLocal : NwAirDrop_Local();
    const bool checkingRom = state == AirDropSaving && choice == AirDropCartridge;
    const unsigned failedKiB = state == AirDropFailed ? NwAirDrop_ReceivedBytes() / 1024 : 0;
    const char *detail = NULL;
    char progress[kTextLen];
    if (state == AirDropListening) detail = local ? NwAirDrop_LocalAddress() : "FROM  THE  SHARE  SHEET";
    else if (state == AirDropApproved) detail = "APPROVED  ON  CHROMATIC";
    else if (state == AirDropSaving && choice == AirDropEverDrive) {
        snprintf(progress, sizeof progress, "%d%%", NwAirDrop_Progress());
        detail = X7_Stage();
    }
    else if (state == AirDropReceiving || state == AirDropWritingCartridge || state == AirDropUnpackingCartridge || checkingRom) {
        const int percent = NwAirDrop_Progress();
        if (percent >= 0) {
            snprintf(progress, sizeof progress, "%d%%", percent);
            detail = progress;
        } else if (state == AirDropReceiving) {
            snprintf(progress, sizeof progress, "%u  KiB  RECEIVED", NwAirDrop_ReceivedBytes() / 1024);
            detail = progress;
        }
    }
    else if (state == AirDropConfirmCartridge) detail = NwAirDrop_CartridgeTitle();
    else if (state == AirDropComplete || state == AirDropFailed || state == AirDropSaveFailed)
        detail = NwAirDrop_ResultText();
    else if (state == AirDropIdle && choice == AirDropAuto) detail = "CHROMATIC, THEN SD";
    if (failedKiB) snprintf(progress, sizeof progress, "%u  KiB  RECEIVED", failedKiB);
    const bool showCode = local && state == AirDropListening;
    const char *R[kRows] = { local ? "LOCAL  WI-FI" : "AIRDROP", checkingRom ? "VERIFYING  ROM..." : message[state],
        detail, x7Saving ? progress : writing ? "DO  NOT  TURN  OFF" : failedKiB ? progress : showCode ? NwAirDrop_LocalCode() : choices[choice],
        writing ? "KEEP  CARTRIDGE  IN" : failedKiB ? choices[choice] : state == AirDropConfirmCartridge ? "REPLACES  THE  GAME" : canStart ? "LEFT/RIGHT:  MODE" : NULL,
        state == AirDropFailed ? "A:  TRY  AGAIN" : canStart ? "A:  LISTEN" : state == AirDropPending ? "A:  ACCEPT" : state == AirDropConfirmCartridge ? "A:  OVERWRITE" : NULL,
        canStart ? "B:  CHANGE  DESTINATION" : state == AirDropCanceling || state == AirDropWritingCartridge ||
                                              (state == AirDropSaving && !checkingRom) ? NULL : "B:  CANCEL" };
    const bool W[kRows] = { true, false, false, false, false, true, true };
    Rows(arg, R, W);
    return kOSD_Result_Ok;
}

OSD_Result_t AirDrop_OnButton(Button_t Button, ButtonState_t State, void *arg)
{
    (void)arg;
    if (State != kButtonState_Pressed) return kOSD_Result_Ok;
    const AirDropState state = NwAirDrop_State();
    if (Button == kButton_A)
    {
        if (state == AirDropPending) NwAirDrop_Approve();
        else if (state == AirDropConfirmCartridge) NwAirDrop_ConfirmCartridge();
        else if (AirDropCanStart(state)) NwAirDrop_Start((AirDropDestination)_Ctx.AirDropChoice, _Ctx.AirDropLocal);
    }
    else if (Button == kButton_B)
    {
        if (AirDropCanStart(state)) {
            const unsigned next = (_Ctx.AirDropChoice + 1) % AirDropDestinationCount;
            _Ctx.AirDropChoice = next == AirDropCartridge && !NwAirDrop_CartridgeSupported() ? AirDropEverDrive : next;
        }
        NwAirDrop_Cancel();
    }
    else if (AirDropCanStart(state) && (Button == kButton_Left || Button == kButton_Right))
    {
        _Ctx.AirDropLocal = !_Ctx.AirDropLocal;
        NwAirDrop_Cancel();
    }
    return kOSD_Result_Ok;
}

OSD_Result_t AirDrop_OnTransition(void *arg)
{
    (void)arg;
    NwAirDrop_MenuClosed();
    ClearRows();
    return kOSD_Result_Ok;
}
#endif
