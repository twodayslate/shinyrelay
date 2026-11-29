/* l10n_test.c: the string table's C side on the Mac (make -C components/l10n/host test).
 *   - English is the id itself: TR(x) == x, for every id of the master (the file lang/strings_en.txt, read here) and for a string
 *     that is not an id at all
 *   - Japanese: every id of the master that has a translation returns it (and a different string than the id unless kept),
 *     an id that has none (or is unknown) returns the English text: never NULL, never empty
 *   - L10n_CopyRow never cuts a UTF-8 character; L10n_TrRow translates a whole message, else row by row
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "l10n.h"

static int pass, fail;
#define CHECK(c, ...) do { if (c) pass++; else { fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void unesc(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) { s++; *o++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s; }
        else *o++ = *s;
    }
    *o = 0;
}

static int valid_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int n = *p < 0x80 ? 1 : (*p >> 5) == 6 ? 2 : (*p >> 4) == 14 ? 3 : (*p >> 3) == 30 ? 4 : 0;
        if (!n) return 0;
        for (int i = 1; i < n; i++) if ((p[i] & 0xC0) != 0x80) return 0;
        p += n;
    }
    return 1;
}

int main(int argc, char **argv)
{
    const char *master = argc > 1 ? argv[1] : "../lang/strings_en.txt";
    FILE *f = fopen(master, "r");
    if (!f) { printf("cannot open %s\n", master); return 2; }
    char line[1024];
    int ids = 0, ja_changed = 0, ja_same = 0;
    CHECK(L10n_Count() >= 2, "languages built in: %d", L10n_Count());
    CHECK(!strcmp(L10n_Code(0), "en") && !strcmp(L10n_Code(1), "ja"), "codes %s %s", L10n_Code(0), L10n_Code(1));
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' && line[1] == '#') continue;
        line[strcspn(line, "\n")] = 0;
        if (!line[0]) continue;
        unesc(line);
        ids++;
        L10n_Set(0);
        const char *e = L10n_Tr(line);
        CHECK(e != NULL && !strcmp(e, line), "english |%s| -> |%s|", line, e ? e : "(null)");
        L10n_Set(1);
        const char *j = L10n_Tr(line);
        CHECK(j != NULL && j[0] != 0, "japanese of |%s| is empty", line);
        CHECK(j && valid_utf8(j), "japanese of |%s| is not UTF-8", line);
        if (j && strcmp(j, line)) ja_changed++; else ja_same++;
    }
    fclose(f);
    CHECK(ids > 500, "master has %d ids", ids);
    printf("l10n_test: %d ids, japanese differs on %d, kept on %d\n", ids, ja_changed, ja_same);

    /* an id that does not exist falls back to its own text, in every language; a bad language number is English */
    L10n_Set(1);
    const char *u = "NO  SUCH  ID  AT  ALL";
    CHECK(L10n_Tr(u) == u, "unknown id must return the same pointer");
    CHECK(L10n_Tr("") != NULL && L10n_Tr(NULL) == NULL, "empty and NULL");
    L10n_Set(99);
    CHECK(L10n_Get() == 0, "language 99 is English");
    L10n_Set(-1);
    CHECK(L10n_Get() == 0, "language -1 is English");

    /* rows are characters */
    char b[32];
    L10n_Set(1);
    const char *s = "ゲームをあそぶ";                    /* 7 characters, 21 bytes */
    CHECK(L10n_Chars(s) == 7, "chars %zu", L10n_Chars(s));
    size_t n = L10n_CopyRow(b, sizeof b, s, 5);
    CHECK(n == 15, "five characters: %zu bytes |%s|", n, b);
    n = L10n_CopyRow(b, 11, s, 99);                      /* room for 3 characters (9 bytes) + NUL: the 4th (bytes 9..11) would not fit */
    CHECK(n == 9 && valid_utf8(b), "cap 11 -> %zu bytes valid=%d", n, valid_utf8(b));
    n = L10n_CopyRow(b, 10, "AB\xe3\x82\xb2", 99);       /* AB + one kana = 5 bytes */
    CHECK(n == 5 && valid_utf8(b), "mixed %zu", n);
    n = L10n_CopyRow(b, 4, "\xe3\x82\xb2\xe3\x83", 99);   /* a cut character at the end is dropped, whole ones stay */
    CHECK(n == 3 && valid_utf8(b), "cut at the end %zu", n);

    /* TrRow: the whole message first, row by row when it has no translation as a whole */
    L10n_Set(1);
    n = L10n_TrRow("NOT  BACKED  UP|NO  CART  IN  THE  SLOT", 1, b, sizeof b);
    CHECK(n > 0 && !strcmp(b, L10n_Tr("NOT  BACKED  UP|NO  CART  IN  THE  SLOT") + strlen("バックアップ失敗|")), "row 1 of a whole message |%s|", b);
    n = L10n_TrRow("NOT  KEPT|TRY  AGAIN", 1, b, sizeof b);   /* no such whole message: each row alone */
    CHECK(n > 0 && !strcmp(b, L10n_Tr("TRY  AGAIN")), "row-wise |%s|", b);
    n = L10n_TrRow("A|B", 2, b, sizeof b);
    CHECK(n == 0 && b[0] == 0, "no row 2");
    L10n_Set(0);
    n = L10n_TrRow("TRY  AGAIN|NOW", 1, b, sizeof b);
    CHECK(!strcmp(b, "NOW"), "english row |%s|", b);

    // L10n_TrNum: a word + a number a lower layer made ("SENDING  42%", cf_dev.c bk_note)
    char nb[64];
    const char *sn = "SENDING  42%";
    CHECK(L10n_TrNum(sn, nb, sizeof nb) == sn, "english keeps |%s|", sn);
    L10n_Set(1);
    const char *r = L10n_TrNum(sn, nb, sizeof nb);
    char want[64];
    snprintf(want, sizeof want, "%s 42%%", L10n_Tr("SENDING"));
    CHECK(!strcmp(r, want), "word + number |%s| want |%s|", r, want);
    CHECK(L10n_TrNum("STARTING", nb, sizeof nb) == L10n_Tr("STARTING"), "a whole id is translated whole");
    CHECK(!strcmp(L10n_TrNum("42%", nb, sizeof nb), "42%"), "a number alone stays");
    CHECK(!strcmp(L10n_TrNum("ZZQX  42%", nb, sizeof nb), "ZZQX  42%"), "an unknown word keeps the English");
    CHECK(!strcmp(L10n_TrNum(sn, nb, 8), sn), "a buffer too small keeps the English");
    L10n_Set(0);

    printf("l10n_test: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
