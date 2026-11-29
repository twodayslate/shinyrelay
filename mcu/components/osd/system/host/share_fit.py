"""share_fit.py FONT.c < share_shots output: every row of every share page fits the panel (end x <= 148, <= 23 characters).
L10N_LANG=ja: the rows are the language's and the font is fingfai + the language's subset (what the unit draws)."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "l10n", "tools"))
import l10n_lang, textfont
FONT = textfont.language_font(l10n_lang.lang_code())
def end_x(t): return 77 + FONT.width(t)
bad = n = 0
for line in sys.stdin:
    f = line.rstrip("\n").split("|")
    for i, r in enumerate(f[1:]):
        t = r[1:] if r.startswith("!") else r
        if not t: continue
        n += 1
        try:
            e = end_x(t)
        except ValueError as ex:
            bad += 1; print("NO GLYPH %s row %d: %s" % (f[0], i, ex)); continue
        if e > 148 or len(t) > 23:
            bad += 1; print("OVER %s row %d: %d px %d ch |%s|" % (f[0], i, e, len(t), t))
print("share_fit: %d rows, %d over" % (n, bad))
sys.exit(1 if bad else 0)
