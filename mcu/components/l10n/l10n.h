#pragma once
// Menu languages (lane jpmenu1). Every text the unit draws goes through here; HOWTO.md says how to add a string or a language.
//
//   TR("SILENT MODE")     the text in the language that is set; the English literal itself is the id, and an id with no
//                         translation shows the English (never blank, never a crash)
//   TRK("SILENT MODE")    the same literal, marked as an id and NOT translated yet: for tables a compiler wants constant
//                         (static arrays), and for text a lower layer produces and a page draws; the page then calls TR(x)
//
// Texts are UTF-8. A page row is cut at a number of CHARACTERS (L10n_CopyRow), never in the middle of one.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct _lv_font_t;

#define TR(s)  L10n_Tr(s)
#define TRK(s) (s)

const char *L10n_Tr(const char *en);          // en: the English text (any string; non-literals work, they cost a hash)

int  L10n_Count(void);                        // languages built in (English is 0)
int  L10n_Get(void);                          // the language in use
void L10n_Set(int lang);                      // out of range: English
const char *L10n_Code(int lang);              // "en", "ja"
const char *L10n_Name(int lang);              // the language's own name: "ENGLISH", "日本語"
const struct _lv_font_t *L10n_Font(int lang); // the font that draws that language (fingfai when it needs no more)

// Copy src to dst (cap bytes) keeping at most max_chars characters and never a part of a UTF-8 character.
size_t L10n_CopyRow(char *dst, size_t cap, const char *src, size_t max_chars);
size_t L10n_Chars(const char *s);             // characters (not bytes) in s

// Row i of a "ROW1|ROW2|ROW3" message a lower layer made (install results, job notes, server reasons) into dst, translated:
// the whole message first (its translation has the '|' of its own rows), else each row alone. Returns the length (0: no row i).
size_t L10n_TrRow(const char *msg, int i, char *dst, size_t cap);

// A note a lower layer made as WORD + a number at the end ("SENDING  42%"): the whole text translated if it has a translation,
// else the word translated and the number put back after one space ("送信中 42%", built in buf), else s as it is.
const char *L10n_TrNum(const char *s, char *buf, size_t cap);

// A row buffer big enough for max_chars characters of any language (3 bytes a character, the longest UTF-8 the fonts hold).
#define L10N_ROW_BYTES(max_chars) ((max_chars) * 3 + 1)

#ifdef __cplusplus
}
#endif
