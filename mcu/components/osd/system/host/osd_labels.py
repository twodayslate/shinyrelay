"""Host render of a SYSTEM page whose labels are exactly where the page put them (pages_shots.c's output): 160 x 144, saved 4x.

usage: osd_labels.py OUT.png "name<TAB>tabs<TAB>x,y,white,text<TAB>..."      (the line pages_shots prints)
The tab names are ids, translated like the unit does; L10N_LANG selects the language (and its font subset); a label that holds a
character the language's font does not have (SYSTEM > LANGUAGE lists every language by its own name) is drawn with the font of the
language that has it, as the page does (lv_obj_set_style_text_font). Exit 1 when a label does not fit the panel (x 148) or has a
character no font draws.
"""
import os
import sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "l10n", "tools"))
import l10n_lang  # noqa: E402
import textfont  # noqa: E402

out, line = sys.argv[1], sys.argv[2]
f = line.split("\t")
name, tabs, labels = f[0], f[1], f[2:]
LANG = l10n_lang.lang_code()
FONT = textfont.language_font(LANG)
OTHERS = [textfont.language_font(c) for c, _, _ in l10n_lang.load_all() if c != LANG]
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
for x, y, _ in textfont.Font().pixels(19, 27 - 1, "SYSTEM"):   # the header is a picture: Latin in every language
    if 16 <= x < 80 and 27 <= y < 38:
        px[x, y] = PANEL

for i, tab in enumerate(t for t in tabs.split(",") if t):
    sel = tab.startswith("*")
    t = l10n_lang.tr(tab.lstrip("*"), LANG)
    x, y = 18, 44 + 13 * i
    if sel:
        for xx in range(x - 3, x - 3 + 55):
            px[xx, y - 2] = PINK; px[xx, y - 2 + 10] = PINK
        for yy in range(y - 2, y - 2 + 11):
            px[x - 3, yy] = PINK; px[x - 3 + 54, yy] = PINK
    for gx, gy, _ in FONT.pixels(x, y, t):
        px[gx, gy] = WHITE if sel else GREY

for lab in labels:
    x, y, white, text = lab.split(",", 3)
    x, y, white = int(x), int(y), white == "1"
    font = FONT
    if any(not FONT.has(c) for c in text):
        for o in OTHERS:
            if all(o.has(c) or FONT.has(c) for c in text):
                font = o
                break
    miss = [c for c in text if not font.has(c)]
    if miss:
        print("%s: no glyph for %s |%s|" % (name, " ".join(miss), text)); bad += 1
        continue
    end = x + font.width(text)
    for gx, gy, _ in font.pixels(x, y, text):
        if gx < 160 and gy < 144:
            px[gx, gy] = WHITE if white else GREY
    ok = end <= 148
    if not ok:
        bad += 1
    print("%s: y %d ends at x=%d %s |%s|" % (name, y, end, "OK" if ok else "OVER", text))
im.resize((640, 576), Image.NEAREST).save(out)
sys.exit(1 if bad else 0)
