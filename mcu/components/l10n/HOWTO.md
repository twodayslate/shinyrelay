# Menu languages (components/l10n)

Every text the unit draws goes through one string table. The English text is the id, a language is one file of translations, and a
text that has no translation shows in English (never blank, never a crash).

```
components/l10n/
  l10n.h / l10n.c         TR("..."), TRK("..."), L10n_Get/Set, L10n_CopyRow, L10n_TrRow
  l10n_priv.h             the shape of the generated tables
  lang/ja.tsv             Japanese: ENGLISH ID <TAB> JAPANESE   (header: #lang #id #name #font)
  lang/strings_en.txt     the English master: every id the source uses (written by tools/scan_strings.py --write)
  lang/extra_ids.txt      ids the code builds at run time (a whole "ROW1|ROW2" message)
  fonts/misaki_gothic.bdf the Japanese font (free software, see MISAKI_README_AND_LICENSE.txt)
  tools/gen_l10n.py       build-time generator: string tables + the font subset (only the characters the strings use)
  tools/check_l10n.py     the host tests (master in sync, coverage, printf conversions, glyphs, every label fits its slot)
  host/                   l10n_test.c (the C side) and the Makefile that runs both
```

## Add a string (a label, a row of a page, a toast)

1. In the C source write the English text with `TR("...")`:
   `Line(pScreen, 2, kRow_px * 2, false, TR("NEW  LABEL"));` or `snprintf(b, n, TR("%d  SONGS"), n);`
   A tab's list label is the item's `.Name = "..."` in `osd/osd_default.c` (it is the id; TabList_Draw translates it).
   * In a `static const` table, or text that a lower layer (cwl, nw, sdcard) produces and a page draws, write `TRK("...")`
     (the same literal, not translated yet) and call `TR(x)` where it is drawn.
   * A "ROW1|ROW2" message from a lower layer: the page calls `L10n_TrRow(msg, i, buf, n)` (the whole message first, else each row).
   * A text that does not need translating (a URL, a name, a number format) needs no TR.
   * Page rows are `kTextLen` CHARACTERS (24), kept in buffers of `L10N_ROW_BYTES(kTextLen)` bytes; copy a row with
     `L10n_CopyRow(dst, sizeof dst, src, kTextLen - 1)`, never `strncpy` (a Japanese character is 3 bytes).
2. `python3 components/l10n/tools/scan_strings.py --write` adds the id to `lang/strings_en.txt` (the test fails until you do).
3. Add the translation to every language file (`lang/ja.tsv`: `NEW  LABEL<TAB>...`), or leave it out: the unit shows English.
   `=` as the translation keeps the English on purpose (a name, an address).
4. `make -C components/l10n/host test` and `make -C components/osd/system/host test` (the second draws every host page in every
   language as PNGs under `shots_l10n/<lang>/` and fails on a row that does not fit).

Rules: ids keep their double spaces (the OSD font's space is one pixel wide; the id is the literal). Never reuse an id for a
different meaning; a changed English text is a new id (the old translation becomes an orphan and the test says so). A `%`
conversion in a translation must match the English one in order and kind (the test checks). No em dashes, no emoji.

Merging lanes: ids are the English text, so two branches that add labels never collide; a new label with no translation falls back
to English until its line is added. Re-run `scan_strings.py --write` after a merge and commit `strings_en.txt` with the result.

## Add a language (Spanish, French, German, Portuguese, Italian ...)

1. `lang/es.tsv` with the header `#lang es`, `#id 2` (the number stored in NVS: 1, 2, 3 ... without gaps, never reused),
   `#name ESPAÑOL` (the language's own name, shown on SYSTEM > LANGUAGE) and `#font fonts/<file>.bdf`; then one line per id.
2. Characters outside ASCII need a glyph: the generator cuts them from the language's BDF (`#font`) and embeds only those. For the
   Latin languages that is a small BDF in the style of fingfai (the 5 px upper-case font): the accented capitals and the marks the
   strings use (`ÁÉÍÓÚÜÑ ¿ ¡ ÀÂÇÈÊËÎÏÔÙÛŒ ÄÖß ÃÕ ...`), about 40 glyphs, 5 bytes each. The generator fails the build, naming the
   character, when a string uses one the BDF does not have; plain ASCII needs nothing.
3. Texts are wider or narrower than English: `check_l10n.py` measures every label of every language at its slot (page row 71 px,
   a tab's list 50 px, wrapped boxes) and fails on the first that does not fit; the host renders show the whole pages.
4. Nothing else: the build finds the file, the language appears on SYSTEM > LANGUAGE (A / B cycle through them), and the choice is
   kept in NVS (`language`, 0 = English).

Out of scope (not drawn by the MCU's LVGL, so not translated): the tab header pictures (STATUS, DISPLAY, CONTROLS, PALETTE,
COLOR TEMP, SYSTEM) and the pictures with words in them (menu_*.c, img_*.c), the OSD's boot logo, anything the FPGA draws, the console
commands and logs (always English), game titles and names, the keyboard's keys on SYSTEM > WI-FI (SPC, DEL, OK).

## Fonts

`osd_shared.c` sets the three text styles to `L10n_Font(language)`; a language's font is an `lv_font_t` of its own characters with
`fallback = fingfai`, so Latin letters, digits and symbols keep their 5 px look and a game's name or a network name draws exactly as in
English. `SYSTEM > LANGUAGE` shows every language by its own name, each in its own font.
