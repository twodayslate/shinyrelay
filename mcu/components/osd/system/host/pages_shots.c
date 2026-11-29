/* pages_shots.c (lane jpmenu1): SYSTEM > LANGUAGE, ONLINE, LINK CABLE and NETWORK (the room menu and its help) as the unit draws
 * them, on the Mac: the real page code over recorded LVGL calls and scripted cwl / nw state. Every scenario prints one line,
 * name TAB tabs TAB (x,y,white,text) ... , which osd_labels.py renders. L10N_LANG=ja draws it in Japanese.
 * make pages-shots renders the PNGs (make l10n-shots does it for every language). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "osd_shared.h"
#include "menu_mgr.h"
#include "l10n.h"
#include "cwl.h"
#include "cwl_online.h"
#include "nw_dev.h"
#include "../language.h"
#include "../wifi_link.h"
#include "../online.h"
#include "../network.h"
#include "../gamemode.h"
#include "gbmode_ctl.h"

/* ---- recorded LVGL */
static lv_style_t W = {1}, G = {0};
lv_style_t *OSD_GetStyleTextWhite(void) { return &W; }
lv_style_t *OSD_GetStyleTextGrey(void) { return &G; }
lv_style_t *OSD_GetStyleTextWhite_L(void) { return &W; }
lv_style_t *OSD_GetStyleTextBlack(void) { return &G; }
void OSD_ApplyLanguageFont(void) {}
static lv_obj_t *objs[96]; static int nobj;
static lv_obj_t *mk(lv_obj_t *p, int kind) { lv_obj_t *o = calloc(1, sizeof *o); o->parent = p; o->kind = kind; if (nobj < 96) objs[nobj++] = o; return o; }
lv_obj_t *lv_label_create(lv_obj_t *p) { return mk(p, 1); }
lv_obj_t *lv_img_create(lv_obj_t *p) { return mk(p, 2); }
void lv_img_set_src(lv_obj_t *o, const lv_img_dsc_t *d) { (void)o; (void)d; }
void lv_obj_align(lv_obj_t *o, int a, int x, int y) { (void)a; o->x = x; o->y = y; }
void lv_obj_set_align(lv_obj_t *o, int a) { (void)o; (void)a; }
void lv_obj_set_pos(lv_obj_t *o, int x, int y) { o->x = x; o->y = y; }
void lv_obj_move_foreground(lv_obj_t *o) { (void)o; }
void lv_obj_add_style(lv_obj_t *o, lv_style_t *s, int sel) { (void)sel; o->style = s; }
void lv_obj_remove_style(lv_obj_t *o, lv_style_t *s, int sel) { (void)s; (void)sel; o->style = NULL; }
void lv_label_set_text(lv_obj_t *o, const char *t) { snprintf(o->text, sizeof o->text, "%s", t); }
void lv_label_set_text_static(lv_obj_t *o, const char *t) { snprintf(o->text, sizeof o->text, "%s", t); }
char *lv_label_get_text(const lv_obj_t *o) { return (char *)o->text; }
void lv_obj_del(lv_obj_t *o) { for (int i = 0; i < nobj; i++) if (objs[i] == o) { objs[i] = objs[--nobj]; break; } free(o); }
void lv_label_set_long_mode(lv_obj_t *o, int m) { o->mode = m; }
void lv_obj_set_size(lv_obj_t *o, int w, int h) { (void)h; o->w = w; }
void lv_obj_set_style_text_font(lv_obj_t *o, const lv_font_t *f, int sel) { (void)sel; o->font = f; }
void lv_obj_set_style_pad_all(lv_obj_t *o, int v, int sel) { (void)o; (void)v; (void)sel; }
void lv_obj_set_style_bg_opa(lv_obj_t *o, int v, int sel) { (void)o; (void)v; (void)sel; }
void lv_obj_set_style_bg_color(lv_obj_t *o, lv_color_t c, int sel) { (void)o; (void)c; (void)sel; }
lv_color_t lv_color_black(void) { lv_color_t c = {0}; return c; }
lv_color_t lv_color_white(void) { lv_color_t c = {1}; return c; }
lv_obj_t *lv_qrcode_create(lv_obj_t *p, int s, lv_color_t d, lv_color_t l) { (void)s; (void)d; (void)l; return mk(p, 3); }
int lv_qrcode_update(lv_obj_t *q, const void *d, uint32_t n) { (void)q; (void)d; (void)n; return 0; }
void lv_qrcode_delete(lv_obj_t *q) { lv_obj_del(q); }
uint32_t lv_tick_get(void) { return 0; }
const lv_img_dsc_t img_toggle_on, img_toggle_off;
static fnOSDButtonCb_t Cap;
void MenuMgr_SetCapture(fnOSDButtonCb_t fn) { Cap = fn; }


OSD_Result_t Settings_Update(const SettingKey_t k, const uint32_t v) { (void)k; (void)v; return kOSD_Result_Ok; }
static int pass, fail;
#define CHECK(c, ...) do { if (c) pass++; else { fail++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

/* ---- scripted cwl / nw state */
static CwlStatus_t st = kCwlStatus_Off; static CwlMode_t mode = kCwlMode_Auto; static bool online_wifi;
static CwlNearby_t partner; static bool havePartner; static CwlNearby_t nearby[3]; static int nNearby;
static char detail[24] = "", relayStatus[24] = "NOT  PAIRED", relayRoom[24] = "", toast[48] = "";
CwlStatus_t CWL_GetStatus(void) { return st; }
const char *CWL_StatusText(CwlStatus_t x) { switch (x) { case kCwlStatus_Off: return TRK("OFF"); case kCwlStatus_NoWifi: return TRK("NO  WI-FI  SET"); case kCwlStatus_Asleep: return TRK("STANDBY");
    case kCwlStatus_Connecting: return TRK("CONNECTING"); case kCwlStatus_Searching: return TRK("NO  PARTNER"); default: return TRK("PARTNER  FOUND"); } }
CwlMode_t CWL_GetMode(void) { return mode; }
void CWL_SetMode(CwlMode_t m) { mode = m; }
const char *CWL_ModeText(CwlMode_t m) { switch (m) { case kCwlMode_Auto: return TRK("AUTO"); case kCwlMode_Nearby: return TRK("NEARBY"); case kCwlMode_Online: return TRK("ONLINE"); default: return TRK("OFF"); } }
void CWL_GetDetailText(char *b, unsigned n) { snprintf(b, n, "%s", detail); }
int CWL_GetNearby(CwlNearby_t *o, int max) { int n = nNearby < max ? nNearby : max; for (int i = 0; i < n; i++) o[i] = nearby[i]; return n; }
bool CWL_GetPartner(CwlNearby_t *o) { if (havePartner) *o = partner; return havePartner; }
void CWL_SetPartner(const uint8_t *mac) { havePartner = mac != NULL; if (mac) for (int i = 0; i < nNearby; i++) if (!memcmp(nearby[i].Mac, mac, 6)) partner = nearby[i]; }
bool CWL_GetToast(char *b, unsigned n) { if (!toast[0]) return false; snprintf(b, n, "%s", toast); return true; }
bool CWL_IsOnline(void) { return online_wifi; }
const char *CWL_RelayStatusText(void) { return relayStatus; }
void CWL_RelayRoomText(char *b, unsigned n) { snprintf(b, n, "%s", relayRoom); }
static CwlPairState_t pair = kCwlPair_Idle; static bool paired; static CwlRoom_t room = kCwlRoom_Mine; static char joinCode[8] = "", pairErr[24] = "", pcode[16] = "KX7M2Q";
CwlPairState_t CwlOnline_PairState(void) { return pair; }
bool CwlOnline_Paired(void) { return paired; }
CwlRoom_t CwlOnline_Room(void) { return room; }
void CwlOnline_SetRoom(CwlRoom_t r, const char *c) { room = r; if (c) snprintf(joinCode, sizeof joinCode, "%s", c); }
const char *CwlOnline_JoinCode(void) { return joinCode; }
void CwlOnline_PairStart(void) { pair = kCwlPair_Starting; }
void CwlOnline_PairCancel(void) { pair = kCwlPair_Idle; }
void CwlOnline_Unpair(void) { paired = false; }
const char *CwlOnline_PairError(void) { return pairErr; }
void CwlOnline_PairCode(char *c, size_t cl, char *u, size_t ul) { snprintf(c, cl, "%s", pcode); snprintf(u, ul, "https://shinygen.ai/link?code=%s", pcode); }
bool Sl_ValidCode(const char *c) { return c && strlen(c) == 6; }
const char kSl_CodeAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static bool nwOn = true; static bool attached; static NwRoomInfo_t ri; static const char *nwStatus = "";
bool NW_IsEnabled(void) { return nwOn; }
void NW_SetEnabled(bool e) { nwOn = e; }
const char *NW_StatusText(void) { return nwStatus; }
void NW_GetDetailText(char *b, unsigned n) { snprintf(b, n, "%s", detail); }
bool NW_LinkAttached(void) { return attached; }
void NW_RoomRequest(int m, const char *a) { (void)m; (void)a; }
void NW_GetRoomInfo(NwRoomInfo_t *o) { *o = ri; }
void NW_PartyAnswer(int a) { (void)a; }

/* ---- the output: every label of the screen, its place and colour */
static int cmpo(const void *a, const void *b) { const lv_obj_t *x = *(lv_obj_t *const *)a, *y = *(lv_obj_t *const *)b; return x->y != y->y ? x->y - y->y : x->x - y->x; }
static void shot(const char *name, const char *tabs)
{
    lv_obj_t *l[96]; int n = 0;
    for (int i = 0; i < nobj; i++) if (objs[i]->kind == 1 && objs[i]->text[0]) l[n++] = objs[i];
    qsort(l, (size_t)n, sizeof l[0], cmpo);
    printf("%s\t%s", name, tabs);
    for (int i = 0; i < n; i++) printf("\t%d,%d,%d,%s", l[i]->x, l[i]->y, l[i]->style == &W, l[i]->text);
    printf("\n");
}
/* ---- GAME MODE (gbmode_ctl.h) scripted */
static bool gmHave; static uint8_t gmFlag = 0x80; static bool gmOwn; static GbMode_t gmOwnMode = (GbMode_t)0, gmAll = (GbMode_t)0; static int gmLogo;
bool GbModeCtl_HaveGame(void) { return gmHave; }
uint8_t GbModeCtl_GameFlag(void) { return gmFlag; }
bool GbModeCtl_GameOwn(GbMode_t *o) { if (gmOwn) *o = gmOwnMode; return gmOwn; }
GbMode_t GbModeCtl_All(void) { return gmAll; }
int GbModeCtl_Logo(void) { return gmLogo; }
void GbModeCtl_SetAll(GbMode_t m) { gmAll = m; }
void GbModeCtl_SetLogo(int on) { gmLogo = on; }
void GbModeCtl_SetGame(int m) { gmOwn = m >= 0; if (m >= 0) gmOwnMode = (GbMode_t)m; }
bool GbModeCtl_Apply(void) { return false; }
static lv_obj_t screen;
#define DRAW(f) f(&screen)
static void press(OSD_Result_t (*f)(Button_t, ButtonState_t, void *), Button_t b) { (void)f(b, kButtonState_Pressed, NULL); (void)f(b, kButtonState_Released, NULL); }
static void cap(Button_t b) { if (Cap) (void)Cap(b, kButtonState_Pressed, NULL); }

int main(void)
{
    const char *T_SYS = "FIRMWARE,PLAYER  #,*LINK  CABLE,ONLINE,WI-FI";
    /* LANGUAGE: every language by its own name */
    const int L0 = L10n_Get();   /* the language of this run (L10N_LANG): the pages below are drawn in it */
    DRAW(Language_Draw); shot("p01_language", "CUSTOM,*LANGUAGE,SERIAL  #"); Language_OnTransition(NULL);
    SettingValue_t sv = { kSettingDataType_U8, { 1 } };
    Language_ApplySetting(&sv);
    DRAW(Language_Draw); shot("p02_language_second", "CUSTOM,*LANGUAGE,SERIAL  #"); Language_OnTransition(NULL);
    sv.U8 = 0; Language_ApplySetting(&sv);
    CHECK(L10n_Get() == 0, "apply 0");
    sv.U8 = 77; Language_ApplySetting(&sv);
    CHECK(L10n_Get() == 0, "an unknown language number gives English");
    L10n_Set(L0);
    /* LINK CABLE */
    st = kCwlStatus_Partner; mode = kCwlMode_Auto; havePartner = true; strcpy(partner.Name, "PIKA"); snprintf(detail, sizeof detail, "PIKA");
    DRAW(WifiLink_Draw); shot("p10_link_partner", T_SYS); WifiLink_OnTransition(NULL);
    st = kCwlStatus_Asleep; snprintf(detail, sizeof detail, "WAKES  ON  LINK"); havePartner = false;
    DRAW(WifiLink_Draw); shot("p11_link_asleep", T_SYS); WifiLink_OnTransition(NULL);
    st = kCwlStatus_NoWifi; DRAW(WifiLink_Draw); shot("p12_link_no_wifi", T_SYS); WifiLink_OnTransition(NULL);
    st = kCwlStatus_Searching; mode = kCwlMode_Nearby; snprintf(detail, sizeof detail, "192.168.1.20"); DRAW(WifiLink_Draw); shot("p13_link_searching", T_SYS); WifiLink_OnTransition(NULL);
    nNearby = 2; strcpy(nearby[0].Name, "PIKA"); nearby[0].Mac[0] = 1; strcpy(nearby[1].Name, "BULBA"); nearby[1].Mac[0] = 2;
    press(WifiLink_OnButton, kButton_A); DRAW(WifiLink_Draw); shot("p14_link_edit_mode", T_SYS);
    press((void *)Cap, kButton_Down); DRAW(WifiLink_Draw); shot("p15_link_edit_partner", T_SYS);
    cap(kButton_B); WifiLink_OnTransition(NULL);
    /* ONLINE */
    paired = false; pair = kCwlPair_Idle; DRAW(Online_Draw); shot("p20_online_unpaired", T_SYS); Online_OnTransition(NULL);
    pair = kCwlPair_Starting; DRAW(Online_Draw); shot("p21_online_getting_code", T_SYS); Online_OnTransition(NULL);
    online_wifi = false; DRAW(Online_Draw); online_wifi = true;
    pair = kCwlPair_Waiting; DRAW(Online_Draw); shot("p22_online_code", T_SYS); Online_OnTransition(NULL);
    pair = kCwlPair_Failed; snprintf(pairErr, sizeof pairErr, "CODE  EXPIRED"); DRAW(Online_Draw); shot("p23_online_failed", T_SYS); Online_OnTransition(NULL);
    pair = kCwlPair_Done; paired = true; snprintf(relayStatus, sizeof relayStatus, "PARTNER  RELAY"); snprintf(relayRoom, sizeof relayRoom, "ROOM %s %ums", "ABCD", 38u);
    mode = kCwlMode_Auto; DRAW(Online_Draw); shot("p24_online_paired", T_SYS);
    Online_OnTransition(NULL);
    press(Online_OnButton, kButton_A); DRAW(Online_Draw); shot("p25_online_edit_room", T_SYS);
    cap(kButton_Down); DRAW(Online_Draw); shot("p26_online_edit_code", T_SYS);
    cap(kButton_Down); DRAW(Online_Draw); shot("p27_online_edit_unpair", T_SYS);
    cap(kButton_A); DRAW(Online_Draw); shot("p28_online_unpair_again", T_SYS);
    cap(kButton_B); Online_OnTransition(NULL);
    /* NETWORK: the switch, then the room menu of a game, its help and the public-match question */
    nwOn = true; nwStatus = TRK("READY"); snprintf(detail, sizeof detail, "%s", ""); attached = false;
    DRAW(Network_Draw); shot("p30_network_ready", T_SYS); Network_OnTransition(NULL);
    nwStatus = TRK("GAME  ONLINE"); snprintf(detail, sizeof detail, "SHINY  KART"); DRAW(Network_Draw); shot("p31_network_game_online", T_SYS); Network_OnTransition(NULL);
    attached = true; memset(&ri, 0, sizeof ri); ri.Attached = true; paired = true;
    DRAW(Network_Draw); shot("p32_room_none", T_SYS); Network_OnTransition(NULL);
    ri.InRoom = true; ri.Host = true; ri.Players = 1; ri.MaxPeers = 2; strcpy(ri.Code, "7QK2MD");
    DRAW(Network_Draw); shot("p33_room_hosting", T_SYS); Network_OnTransition(NULL);
    ri.Host = false; ri.Players = 2; DRAW(Network_Draw); shot("p34_room_in_room", T_SYS); Network_OnTransition(NULL);
    memset(&ri, 0, sizeof ri); ri.Attached = true; ri.State = 4; strcpy(ri.Ended, "no_room"); DRAW(Network_Draw); shot("p35_room_no_such_code", T_SYS); Network_OnTransition(NULL);
    strcpy(ri.Ended, "room_full"); DRAW(Network_Draw); shot("p36_room_full", T_SYS); Network_OnTransition(NULL);
    memset(&ri, 0, sizeof ri); ri.Attached = true; ri.AskBusy = true; DRAW(Network_Draw); shot("p37_room_saving", T_SYS); Network_OnTransition(NULL);
    memset(&ri, 0, sizeof ri); ri.Attached = true; ri.AskConsent = true; DRAW(Network_Draw); shot("p38_public_match", T_SYS); Network_OnTransition(NULL);
    memset(&ri, 0, sizeof ri); ri.Attached = true; DRAW(Network_Draw); press(Network_OnButton, kButton_A); DRAW(Network_Draw); shot("p39_room_menu", T_SYS);
    cap(kButton_Down); cap(kButton_A); DRAW(Network_Draw); shot("p40_room_join_code", T_SYS); cap(kButton_B); Network_OnTransition(NULL);
    memset(&ri, 0, sizeof ri); ri.Attached = true; DRAW(Network_Draw);
    press(Network_OnButton, kButton_B);   /* B: how to play online */
    for (int i = 0; i < 6; i++) { char nm[40]; snprintf(nm, sizeof nm, "p5%d_help_page_%d", i, i + 1); DRAW(Network_Draw); shot(nm, T_SYS); cap(kButton_A); }
    Network_OnTransition(NULL);
    /* GAME MODE */
    const char *T_GM = "WI-FI,CLOCK,*GAME  MODE,NETWORK,GAMES";
    gmHave = false; DRAW(GameMode_Draw); shot("p60_gamemode_no_game", T_GM); GameMode_OnTransition(NULL);
    gmHave = true; gmFlag = 0x80; DRAW(GameMode_Draw); shot("p61_gamemode_both", T_GM); GameMode_OnTransition(NULL);
    press(GameMode_OnButton, kButton_A); DRAW(GameMode_Draw); shot("p62_gamemode_edit_this", T_GM);
    cap(kButton_Right); DRAW(GameMode_Draw); shot("p63_gamemode_edit_gb", T_GM);
    cap(kButton_Down); cap(kButton_Down); DRAW(GameMode_Draw); shot("p64_gamemode_edit_logo", T_GM);
    cap(kButton_B); GameMode_OnTransition(NULL);
    gmFlag = 0xC0; gmOwn = false; DRAW(GameMode_Draw); shot("p65_gamemode_gbc_only", T_GM); GameMode_OnTransition(NULL);
    gmFlag = 0x00; DRAW(GameMode_Draw); shot("p66_gamemode_gb_game", T_GM); GameMode_OnTransition(NULL);
    fprintf(stderr, "pages_shots: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
