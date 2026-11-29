#pragma once
// The generated tables' shape (tools/gen_l10n.py writes l10n_gen.c). Not for the pages: they include l10n.h.
#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t Hash; const char *Tr; } L10nEnt_t;      // FNV-1a of the English text, sorted by it

typedef struct {
    const char *Code;                 // "en", "ja"
    const char *Name;                 // the language's own name, in its own letters ("ENGLISH", "日本語")
    const L10nEnt_t *Tab;             // NULL for English
    uint16_t N;
    const struct _lv_font_t *Font;    // the language's font (fallback: fingfai); NULL on the host
} L10nLang_t;

extern const L10nLang_t g_L10nLangs[];
extern const int g_L10nNumLangs;
