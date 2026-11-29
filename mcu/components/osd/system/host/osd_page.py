"""Host render of one SYSTEM page as the unit draws it (lane ui110dev): the SYSTEM frame, the tab list on the left and
the page's seven rows on the right, font fingfai (LVGL 1 bpp), 160 x 144, saved 4x.

usage: osd_page.py FONT.c OUT.png "TABS" "row0" ... "row6"
  TABS: the visible tab names, comma separated, the selected one starting with "*" ("GAMES,*GET  GAMES,DOWNLOAD")
  a row: "!" first = white (else grey); then "~" = a label with a width (LVGL LONG_DOT / LONG_SCROLL): cut at the panel's
  edge (x 149), "." after: with LVGL's three dots
Prints where each row ends (the panel edge is x 148) and OVER for a row that does not fit and is not cut.
"""
import os
import re
import sys
from PIL import Image

font_c, out, tabs = sys.argv[1:4]
rows = sys.argv[4:11]
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "l10n", "tools"))
import l10n_lang  # noqa: E402
import textfont  # noqa: E402
LANG = l10n_lang.lang_code()       # L10N_LANG=ja: the rows are the language's, the font is fingfai + its subset (the unit's lv_font_t)
FONT = textfont.language_font(LANG)
LH, BL = FONT.LH, FONT.BL
bad = 0

BG, PANEL, PINK, WHITE, GREY, DIV = (40, 40, 40), (0, 0, 0), (255, 51, 153), (255, 255, 255), (150, 150, 150), (102, 102, 102)
im = Image.new("RGB", (160, 144), BG)
px = im.load()
for y in range(22, 111):
    for x in range(12, 150):
        px[x, y] = PANEL
for x in range(12, 150):
    px[x, 22] = PINK; px[x, 110] = PINK
for y in range(22, 111):
    px[12, y] = PINK; px[149, y] = PINK
for y in range(27, 38):
    for x in range(16, 146):
        px[x, y] = PINK
for y in range(42, 106, 2):
    px[72, y] = DIV


def text(x0, top, t, col, clip=None):
    for x, y, _ in FONT.pixels(x0, top, t):
        if (clip is None or x < clip) and x < 160:
            px[x, y] = col
    return x0 + FONT.width(t)


def width(t):
    return FONT.width(t)


# "SYSTEM" on the bar, 2x
big = Image.new("RGB", (80, 12), PINK)
bp = big.load()
for x, y, _ in textfont.Font().pixels(0, 1 - 2, "SYSTEM"):
    if 0 <= x < 80 and 0 <= y < 12:
        bp[x, y] = PANEL
big = big.resize((160, 24), Image.NEAREST).crop((0, 0, 130, 22))
im.paste(big.resize((65, 11), Image.NEAREST), (19, 27))

for i, name in enumerate(n for n in tabs.split(",") if n):
    sel = name.startswith("*")
    name = l10n_lang.tr(name.lstrip("*"), LANG)   # the tab names are ids too
    x, y = 18, 44 + 13 * i
    if sel:
        for xx in range(x - 3, x - 3 + 55):
            px[xx, y - 2] = PINK; px[xx, y - 2 + 10] = PINK
        for yy in range(y - 2, y - 2 + 11):
            px[x - 3, yy] = PINK; px[x - 3 + 54, yy] = PINK
    text(x, y, name, WHITE if sel else GREY)

for r, t in enumerate(rows):
    col = WHITE if t.startswith("!") else GREY
    t = t[1:] if t.startswith("!") else t
    cut = t.startswith("~")
    t = t[1:] if cut else t
    dots = cut and t.startswith(".")
    t = t[1:] if dots else t
    miss = [c for c in t if not FONT.has(c)]
    if miss:
        print("row %d: no glyph for %s |%s|" % (r, " ".join(miss), t))
        bad += 1
        t = "".join(c if FONT.has(c) else "?" for c in t)
    top = 46 + 9 * r
    w = width(t)
    if cut and w > 72 and dots:
        while t and width(t + "...") > 72:
            t = t[:-1]
        t = t + "..."
    end = text(77, top, t, col, clip=149 if cut else None)
    if t:
        print("row %d ends at x=%d %s |%s|" % (r, end, "OK" if end <= 148 else ("cut" if cut else "OVER"), t))
        if end > 148 and not cut:
            bad += 1
im.resize((640, 576), Image.NEAREST).save(out)
sys.exit(1 if bad else 0)
