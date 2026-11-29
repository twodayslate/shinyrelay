#include "gbmode_ctl.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "settings.h"
#endif

enum { kRestartCooldownMs = 2500, kMaxRestarts = 2 };

typedef struct {
    GbModeTable_t T;
    GbMode_t All;
    int Logo;
    bool Have;           // a game was reported
    uint32_t Key;
    uint8_t Flag;
    uint8_t Applied;
    GbModeHooks_t H;
    int Restarts;        // for this game, since the options last agreed
    int Sent;            // the options last sent (-1: none yet), so a status message does not send them again
    int64_t LastRestartMs;
} Ctl_t;

static Ctl_t C;

#ifdef ESP_PLATFORM
static const char *TAG = "GbMode";

static bool Open(nvs_handle_t *h)
{
    return nvs_open(Settings_GetNVSNamespace(), NVS_READWRITE, h) == ESP_OK;
}
#endif

static void SaveAll(void)
{
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (!Open(&h)) return;
    (void)nvs_set_u8(h, "gm-all", (uint8_t)C.All);
    (void)nvs_set_u8(h, "gm-logo", (uint8_t)C.Logo);
    (void)nvs_commit(h);
    nvs_close(h);
#endif
}

static void SaveTable(void)
{
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (!Open(&h)) return;
    uint8_t b[kGbMode_PackSize];
    const size_t n = GbModeTable_Pack(&C.T, b);
    (void)nvs_set_blob(h, "gm-games", b, n);
    (void)nvs_commit(h);
    nvs_close(h);
#endif
}

static void SendOpts(uint8_t Opts, bool Force)
{
    if (!C.H.SendOpts || (!Force && C.Sent == Opts)) return;
    C.Sent = Opts;
    C.H.SendOpts(Opts);
}

void GbModeCtl_Init(const GbModeHooks_t *Hooks)
{
    memset(&C, 0, sizeof C);
    if (Hooks) C.H = *Hooks;
    C.Sent = -1;
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (Open(&h))
    {
        uint8_t v = 0;
        if (nvs_get_u8(h, "gm-all", &v) == ESP_OK && v < kGbMode_N) C.All = (GbMode_t)v;
        if (nvs_get_u8(h, "gm-logo", &v) == ESP_OK) C.Logo = v ? 1 : 0;
        uint8_t b[kGbMode_PackSize];
        size_t n = sizeof b;
        if (nvs_get_blob(h, "gm-games", b, &n) == ESP_OK) (void)GbModeTable_Unpack(&C.T, b, n);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "all games %d, logo %d, %d games", (int)C.All, C.Logo, C.T.N);
#endif
    SendOpts(GbModeCtl_Opts(), true);
}

GbMode_t GbModeCtl_All(void) { return C.All; }
int GbModeCtl_Logo(void) { return C.Logo; }
bool GbModeCtl_HaveGame(void) { return C.Have; }
uint8_t GbModeCtl_GameFlag(void) { return C.Flag; }
bool GbModeCtl_GameOwn(GbMode_t *Own) { return C.Have && GbModeTable_Get(&C.T, C.Key, Own); }

GbMode_t GbModeCtl_Effective(void)
{
    return GbMode_Effective(&C.T, C.Have, C.Key, C.All);
}

uint8_t GbModeCtl_Opts(void)
{
    return GbMode_Opts(GbModeCtl_Effective(), C.Logo);
}

void GbModeCtl_SetAll(GbMode_t Mode)
{
    if ((unsigned)Mode >= kGbMode_N) return;
    C.All = Mode;
    SaveAll();
}

void GbModeCtl_SetLogo(int On)
{
    C.Logo = On ? 1 : 0;
    SaveAll();
}

void GbModeCtl_SetGame(int Mode)
{
    if (!C.Have) return;
    if (Mode < 0) GbModeTable_Forget(&C.T, C.Key);
    else if (Mode < kGbMode_N) GbModeTable_Set(&C.T, C.Key, (GbMode_t)Mode);
    SaveTable();
}

bool GbModeCtl_NeedsRestart(void)
{
    return C.Have && GbMode_OnGame(GbModeCtl_Opts(), C.Applied, C.Flag) == kGbAct_Restart;
}

bool GbModeCtl_Apply(void)
{
    const uint8_t Wanted = GbModeCtl_Opts();
    SendOpts(Wanted, true);
    if (C.H.SendPalette) C.H.SendPalette();
    if (GbModeCtl_NeedsRestart() && C.H.Restart)
    {
        C.Restarts = 0;
        C.H.Restart();
        return true;
    }
    return false;
}

int GbModeCtl_Palette(int Stored, int StyleDefault, int StyleDmg1, int StyleDmg2)
{
    return GbMode_Palette(GbModeCtl_Effective(), Stored, StyleDefault, StyleDmg1, StyleDmg2, 0);
}

void GbModeCtl_OnKindChange(void)
{
    if (GbModeCtl_Effective() != kGbMode_Auto && C.H.SendPalette) C.H.SendPalette();
}

static int64_t NowMs(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time() / 1000;
#else
    return 0;
#endif
}

void GbModeCtl_OnStatus(const uint8_t *P, uint8_t Len, bool OsdOpen)
{
    if (Len < 8) return;                                   // an FPGA before 18.34 does not report the game
    const uint32_t Key = GbMode_Key(P[4], P[5], P[6]);
    const uint8_t Flag = P[7];
    C.Applied = P[3] & 3;
    if (Key == 0 && Flag == 0)                             // the boot ROM has not reported (no game yet)
    {
        return;
    }
    const bool New = !C.Have || Key != C.Key;
    C.Have = true;
    C.Key = Key;
    C.Flag = Flag;
    if (New)
    {
        C.Restarts = 0;
        if (C.H.SendPalette) C.H.SendPalette();           // the mode of this game decides its palette
    }
    const uint8_t Wanted = GbModeCtl_Opts();
    const GbAct_t Act = GbMode_OnGame(Wanted, C.Applied, Flag);
    if (Act == kGbAct_None)
    {
        C.Restarts = 0;
        return;
    }
    SendOpts(Wanted, false);
    if (Act == kGbAct_Restart && !OsdOpen && C.H.Restart && C.Restarts < kMaxRestarts &&
        NowMs() - C.LastRestartMs > kRestartCooldownMs)
    {
        C.Restarts++;
        C.LastRestartMs = NowMs();
        C.H.Restart();
    }
}
