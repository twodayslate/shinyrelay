"""Host render of the OSD's SYSTEM > WI-FI phone-setup screens on the real panel.

usage: osd_phone.py FONT.c BG.png OUT.png [--qr QRFILE X Y] "row0" "row1" ... (up to 7 rows)
A row starting with "!" is drawn white (a Line(.., true, ..)), others grey; a
leading "#" (before "!") also draws the padlock (a secured network in the list).
BG.png: a 4x OSD screenshot from the device (shots/ble1/phone2.png); the right-hand
content area (x 74..147, y 39..109) is cleared to the panel's black first.
Labels at x 77, y 46 + 9 * row (wifi_net.c kX_px / kY_px / kRow_px), font fingfai
(LVGL 1 bpp). QRFILE = qrhost output ('#' dark, '.' light) drawn at X, Y.
Prints where each row ends (the panel edge is x 148).
"""
import os
import re
import sys
from PIL import Image

a = sys.argv[1:]
font_c, bg, out = a[:3]
a = a[3:]
qr = None
if a and a[0] == "--qr":
    qr = (a[1], int(a[2]), int(a[3]))
    a = a[4:]
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "l10n", "tools"))
import l10n_lang  # noqa: E402
import textfont  # noqa: E402
FONT = textfont.language_font(l10n_lang.lang_code())   # L10N_LANG=ja: fingfai + the language's subset
LH, BL = FONT.LH, FONT.BL

im = Image.open(bg).convert("RGB").resize((160, 144), Image.NEAREST)
px = im.load()
panel = px[110, 100]
for y in range(39, 110):
    for x in range(74, 148):
        px[x, y] = panel
WHITE, GREY = (255, 255, 255), (150, 150, 150)

# lane jpmenu1: the picture has its own English tab list baked in; L10N_TABS="FIRMWARE,PLAYER  #,*WI-FI,..." (ids, the selected one
# starting with "*") draws the list again in the language set (the left column is the language's too)
if os.environ.get("L10N_TABS"):
    PINK = (255, 51, 153)
    for y in range(40, 108):
        for x in range(14, 71):
            px[x, y] = panel
    for i, name in enumerate(n for n in os.environ["L10N_TABS"].split(",") if n):
        sel = name.startswith("*")
        name = l10n_lang.tr(name.lstrip("*"))
        x0, y0 = 18, 44 + 13 * i
        if sel:
            for xx in range(x0 - 3, x0 - 3 + 55):
                px[xx, y0 - 2] = PINK; px[xx, y0 - 2 + 10] = PINK
            for yy in range(y0 - 2, y0 - 2 + 11):
                px[x0 - 3, yy] = PINK; px[x0 - 3 + 54, yy] = PINK
        for gx, gy, _ in FONT.pixels(x0, y0, name):
            if 0 <= gx < 71:
                px[gx, gy] = WHITE if sel else GREY

if qr:
    rows = open(qr[0]).read().split()
    qx, qy = qr[1], qr[2]
    for y, r in enumerate(rows):
        for x, c in enumerate(r):
            px[qx + x, qy + y] = (0, 0, 0) if c == "#" else WHITE
    print("QR %dx%d at x %d..%d, y %d..%d" % (len(rows[0]), len(rows), qx, qx + len(rows[0]) - 1, qy, qy + len(rows) - 1))
LOCK = [0x70, 0x88, 0x88, 0xF8, 0xD8, 0xF8]   # wifi_net.c kLockMap, 5 x 6
for row, text in enumerate(a):
    lock = text.startswith("#")
    text = text.lstrip("#")
    col = WHITE if text.startswith("!") else GREY
    text = text.lstrip("!")
    if lock:   # Lock(): x kLockX_px 90, y kY_px + row * kRow_px + 1
        for yy, bits in enumerate(LOCK):
            for xx in range(5):
                if bits & (0x80 >> xx):
                    px[90 + xx, 46 + row * 9 + 1 + yy] = col
    top = 46 + 9 * row
    lit_max = 0
    for gx, gy, _ in FONT.pixels(77, top, text):
        if gx < 160:
            px[gx, gy] = col
            lit_max = max(lit_max, gy)
    end = 77 + FONT.width(text)
    if text:
        print("row %d ends at x=%d (panel edge 148) %s, lowest pixel y=%d |%s|" % (row, end, "OK" if end <= 148 else "OVER", lit_max, text))
im.resize((640, 576), Image.NEAREST).save(out)
