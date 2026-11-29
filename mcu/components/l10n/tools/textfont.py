"""textfont.py: the OSD's fonts for the host tools (fit checks, page renders, the generator).

Two sources, the same two the unit has:
  * fingfai.c   the LVGL 1 bpp 5 px font every page is drawn in (ASCII 32..126, upper case look)
  * a language's BDF (Misaki Gothic for Japanese), of which only the characters the language's strings use are
    embedded in the firmware (gen_l10n.py); a character the language's font does not have falls back to fingfai,
    exactly as the unit's lv_font_t.fallback does.

Font(lang_code) is what every tool uses:  .width(text) in px, .pixels(x0, top, text) the lit pixels,
.has(ch) whether any font draws ch.  LH / BL are the line height and baseline of the OSD font (8 and 2).
"""
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
L10N = os.path.dirname(HERE)
FINGFAI = os.path.join(L10N, "..", "fonts", "fingfai.c")
DSC_RE = (r"\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), "
          r"\.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}")


class Glyph:
    __slots__ = ("adv16", "bw", "bh", "ox", "oy", "rows")

    def __init__(self, adv16, bw, bh, ox, oy, rows):
        self.adv16, self.bw, self.bh, self.ox, self.oy, self.rows = adv16, bw, bh, ox, oy, rows   # rows: bh lists of bw 0/1


def load_fingfai(path=FINGFAI):
    src = open(path).read()
    bm = src[src.index("glyph_bitmap[] = {"):]
    bm = re.sub(r"/\*.*?\*/", "", bm[:bm.index("};")], flags=re.S)
    bitmap = [int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]+", bm)]
    dsc = [tuple(int(v) for v in d) for d in re.findall(DSC_RE, src)]
    lh = int(re.search(r"\.line_height = (\d+)", src).group(1))
    bl = int(re.search(r"\.base_line = (\d+)", src).group(1))
    out = {}
    for code in range(32, 127):
        bi, adv, bw, bh, ox, oy = dsc[code - 32 + 1]
        rows, bit = [], 0
        for _ in range(bh):
            r = []
            for _ in range(bw):
                r.append((bitmap[bi + (bit >> 3)] >> (7 - (bit & 7))) & 1)
                bit += 1
            rows.append(r)
        out[chr(code)] = Glyph(adv, bw, bh, ox, oy, rows)
    return out, lh, bl


def parse_bdf(path):
    """{codepoint: Glyph} of a BDF, in the OSD font's terms (ofs_y = the bitmap's bottom above the baseline)."""
    out, cur = {}, None
    bitmap_rows = None
    for line in open(path, encoding="utf-8"):
        t = line.split()
        if not t:
            continue
        if t[0] == "STARTCHAR":
            cur = {}
            bitmap_rows = None
        elif t[0] == "ENCODING":
            cur["enc"] = int(t[1])
        elif t[0] == "DWIDTH":
            cur["dw"] = int(t[1])
        elif t[0] == "BBX":
            cur["bbx"] = tuple(int(v) for v in t[1:5])
        elif t[0] == "BITMAP":
            bitmap_rows = []
        elif t[0] == "ENDCHAR":
            if cur and cur.get("enc", -1) >= 0:
                bw, bh, xo, yo = cur["bbx"]
                rows = []
                for hx in bitmap_rows:
                    v = int(hx, 16)
                    nbits = len(hx) * 4
                    rows.append([(v >> (nbits - 1 - i)) & 1 for i in range(bw)])
                out[cur["enc"]] = Glyph(cur["dw"] * 16, bw, bh, xo, yo, rows)
            cur = None
            bitmap_rows = None
        elif bitmap_rows is not None:
            bitmap_rows.append(t[0])
    return out


def pack_bits(rows):
    """LVGL 1 bpp, the rows run together bit after bit, MSB first."""
    bits = [b for r in rows for b in r]
    while len(bits) % 8:
        bits.append(0)
    return [sum(b << (7 - i) for i, b in enumerate(bits[k:k + 8])) for k in range(0, len(bits), 8)]


class Font:
    """The OSD font of a language: fingfai, and the language's characters from its BDF (only those it declares)."""

    def __init__(self, lang_glyphs=None):
        self.latin, self.LH, self.BL = load_fingfai()
        self.lang = lang_glyphs or {}

    def glyph(self, ch):
        g = self.lang.get(ord(ch))
        if g is not None:
            return g
        return self.latin.get(ch)

    def has(self, ch):
        return self.glyph(ch) is not None

    def width(self, text):
        pen = 0
        for ch in text:
            g = self.glyph(ch)
            if g is None:
                raise ValueError("not in the font: %r in %r" % (ch, text))
            pen += g.adv16
        return pen >> 4

    def pixels(self, x0, top, text):
        """every lit pixel of text drawn at x0, top as LVGL does: (x, y, index of the character)"""
        pen = 0
        for n, ch in enumerate(text):
            g = self.glyph(ch)
            if g is None:
                raise ValueError("not in the font: %r in %r" % (ch, text))
            gx, gy = x0 + (pen >> 4) + g.ox, top + self.LH - self.BL - g.bh - g.oy
            for yy, r in enumerate(g.rows):
                for xx, b in enumerate(r):
                    if b:
                        yield gx + xx, gy + yy, n
            pen += g.adv16


def language_font(code, lang_dir=None):
    """Font for a language code: "en" is fingfai alone; any other code reads lang/<code>.tsv's #font (the BDF) and
    embeds every character of the strings that BDF has (what gen_l10n.py embeds, so a width check here is the unit's)."""
    if code in (None, "", "en"):
        return Font()
    import l10n_lang
    return l10n_lang.font_for(code)
