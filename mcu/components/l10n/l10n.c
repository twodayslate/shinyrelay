#include "l10n.h"
#include "l10n_priv.h"

#include <stdlib.h>
#include <string.h>

#ifdef L10N_HOST
#include <stdio.h>
#endif

static volatile uint8_t _Lang;   // an index of g_L10nLangs

static uint32_t Hash(const char *s)
{
    uint32_t h = 0x811C9DC5u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 0x01000193u;
    return h;
}

#ifdef L10N_HOST
static void HostInit(void)
{
    static int done;
    if (done) return;
    done = 1;
    const char *e = getenv("L10N_LANG");   // the host tools pick the language of a run: L10N_LANG=ja ./games_shots
    if (e) for (int i = 0; i < g_L10nNumLangs; i++) if (!strcmp(g_L10nLangs[i].Code, e)) _Lang = (uint8_t)i;
}
#endif

const char *L10n_Tr(const char *en)
{
#ifdef L10N_HOST
    HostInit();
#endif
    const L10nLang_t *l = &g_L10nLangs[_Lang];
    if (en == NULL || en[0] == 0 || l->Tab == NULL) return en;
    const uint32_t h = Hash(en);
    int lo = 0, hi = (int)l->N - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) >> 1;
        const uint32_t k = l->Tab[mid].Hash;
        if (k == h) return l->Tab[mid].Tr;
        if (k < h) lo = mid + 1; else hi = mid - 1;
    }
    return en;
}

int L10n_Count(void) { return g_L10nNumLangs; }
int L10n_Get(void)
{
#ifdef L10N_HOST
    HostInit();
#endif
    return _Lang;
}
void L10n_Set(int lang) { _Lang = (lang >= 0 && lang < g_L10nNumLangs) ? (uint8_t)lang : 0; }
const char *L10n_Code(int lang) { return (lang >= 0 && lang < g_L10nNumLangs) ? g_L10nLangs[lang].Code : "en"; }
const char *L10n_Name(int lang) { return (lang >= 0 && lang < g_L10nNumLangs) ? g_L10nLangs[lang].Name : "ENGLISH"; }
const struct _lv_font_t *L10n_Font(int lang) { return (lang >= 0 && lang < g_L10nNumLangs) ? g_L10nLangs[lang].Font : g_L10nLangs[0].Font; }

static size_t CharLen(const unsigned char *s)
{
    // the byte length of the UTF-8 character at s, or 0 if s is not the start of a whole one
    size_t n = s[0] < 0x80 ? 1 : (s[0] >> 5) == 6 ? 2 : (s[0] >> 4) == 14 ? 3 : (s[0] >> 3) == 30 ? 4 : 0;
    for (size_t i = 1; i < n; i++) if ((s[i] & 0xC0) != 0x80) return 0;
    return n;
}

size_t L10n_Chars(const char *s)
{
    size_t c = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p)
    {
        const size_t n = CharLen(p);
        p += n ? n : 1;
        c++;
    }
    return c;
}

size_t L10n_CopyRow(char *dst, size_t cap, const char *src, size_t max_chars)
{
    if (cap == 0) return 0;
    size_t k = 0, c = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    while (*p && c < max_chars)
    {
        size_t n = CharLen(p);
        if (n == 0) n = 1;                       // a stray byte: kept as it is (it is one cell)
        if (k + n >= cap) break;                 // a whole character or none
        memcpy(dst + k, p, n);
        k += n;
        p += n;
        c++;
    }
    dst[k] = 0;
    return k;
}

static const char *RowAt(const char *msg, int i, size_t *len)
{
    const char *p = msg;
    for (; i > 0; i--)
    {
        p = strchr(p, '|');
        if (p == NULL) { *len = 0; return NULL; }
        p++;
    }
    const char *e = strchr(p, '|');
    *len = e ? (size_t)(e - p) : strlen(p);
    return p;
}

size_t L10n_TrRow(const char *msg, int i, char *dst, size_t cap)
{
    if (cap == 0) return 0;
    dst[0] = 0;
    if (msg == NULL) return 0;
    size_t n = 0;
    const char *whole = L10n_Tr(msg);
    const char *r = RowAt(whole, i, &n);
    if (whole == msg)   // no translation of the whole message: each row on its own
    {
        char one[96];
        if (r == NULL) return 0;
        if (n >= sizeof one) n = sizeof one - 1;
        memcpy(one, r, n);
        one[n] = 0;
        const char *t = L10n_Tr(one);
        r = t;
        n = strlen(t);
    }
    if (r == NULL) return 0;
    if (n >= cap) n = cap - 1;
    while (n > 0 && ((unsigned char)r[n] & 0xC0) == 0x80) n--;   // never in the middle of a character
    memcpy(dst, r, n);
    dst[n] = 0;
    return n;
}

const char *L10n_TrNum(const char *s, char *buf, size_t cap)
{
    const char *t = L10n_Tr(s);
    if (s == NULL || t != s || cap == 0) return t;            // the whole text has a translation (or it is NULL)
    size_t e = strlen(s), k = e;
    while (k > 0 && ((s[k - 1] >= '0' && s[k - 1] <= '9') || s[k - 1] == '%')) k--;
    if (k == e || k == 0 || s[k - 1] != ' ') return s;         // no number at the end, or no word before it
    size_t h = k;
    while (h > 0 && s[h - 1] == ' ') h--;
    char word[64];
    if (h == 0 || h >= sizeof word) return s;
    memcpy(word, s, h);
    word[h] = 0;
    const char *w = L10n_Tr(word);
    if (w == word) return s;                                   // the word has no translation: the English as it is
    const size_t wl = strlen(w), nl = e - k;
    if (wl + 1 + nl + 1 > cap) return s;
    memcpy(buf, w, wl);
    buf[wl] = ' ';
    memcpy(buf + wl + 1, s + k, nl + 1);
    return buf;
}
