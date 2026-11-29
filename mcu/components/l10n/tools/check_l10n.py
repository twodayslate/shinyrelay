"""check_l10n.py [--strict] [--report]  the host tests of the string tables (run by components/l10n/host/Makefile `make test`).

 1. the English master (lang/strings_en.txt) is exactly the ids the source uses (a new TR("...") needs `scan_strings.py --write`)
 2. every id of every language file is a real id (no stale translation of a label that was renamed)
 3. coverage per language: which ids fall back to English (printed; --strict: any is a failure)
 4. every translation has the same printf conversions, in the same order, as its English id
 5. every character of every translation is drawn by that language's font (the subset holds exactly the characters used)
 6. every label of every language fits its slot at its font: the page row (x 77..148, 23 characters), the left list of a tab
    (6 characters), a wrapped box, a help page row. The width of a text with a value in it is measured with the value left out
    (the host page renders of every page check those whole: osd/system/host `make shots-l10n`)
Exit 1 on any failure.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import l10n_lang  # noqa: E402
import scan_strings  # noqa: E402
import textfont  # noqa: E402

STRICT = "--strict" in sys.argv
CONV = re.compile(r"%(?:%|[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|z|j|t)?[diouxXcsfFeEgGp])")
fails = 0


def fail(msg):
    global fails
    fails += 1
    print("FAIL " + msg)


def convs(s):
    return [c for c in CONV.findall(s) if c != "%%"]


def sample(s):
    """a text with its values: %d / %u / %lu a number, %s and %.Ns nothing (the page renders check the rest)"""
    def r(m):
        c = m.group(0)
        if c == "%%":
            return "%"
        if c[-1] in "diu":
            return "88"
        if c[-1] in "xX":
            return "88"
        if c[-1] == "c":
            return "W"
        return ""
    return CONV.sub(r, s)


# ---- the slots ------------------------------------------------------------------------------------------------------------
X0, EDGE = 77, 148
ROW_PX = EDGE - X0            # 71
LIST_PX = 50                  # a tab's list: the selected box is 55 px, the text starts 3 px in
# wrapped boxes of the option pictures (66 px wide, text 0.5 / 0.75 / 0.8 of it) and the hot keys / texts of pictures:
BOX = {"RAW COLOR": (33, 2), "ALLOW ALL DIRECTIONS": (49, 2), "CORRECTED COLOR": (52, 2)}
FILEBOX = {
    "display/": (52, 2), "controls/dpad_ctl.c": (52, 2),
    "controls/hotkeys.c": (63, 5), "palette/gbc_color_temp.c": (44, 1), "palette/style.c": (60, 4),
    "status/brightness.c": (ROW_PX, 3), "status/fw.c": (ROW_PX, 1),
}
PALETTE = {"DEFAULT", "BROWN", "BLUE", "PASTEL", "GREEN", "RED", "DARK BLUE", "ORANGE", "DARK GREEN", "DARK BROWN", "GRAYSCALE",
           "YELLOW", "NEGATIVE", "DMG1: GAMEBOY", "DMG2: GAMEBOY"}
NOFIT = {"ON                     1:1"}          # the frame blend picture's own spacing
SCROLLS = re.compile(r"^(FREE:|FREE  ON|A:  GET  |WITH  SAVE|HOW  TO|NOT  KEPT:|CARD  OUT|PLAYING:)")   # rows that scroll or are cut with dots


def slots_of(key, uses):
    """[(kind, px, lines, maxchars)] one per place the id is used"""
    out = []
    for rel, line in uses:
        r = rel.replace("components/", "", 1)
        if key in NOFIT:
            continue
        if key in PALETTE and r.endswith("osd/osd_default.c"):
            out.append(("palette", 50, 1, 99)); continue
        if r.endswith("osd/osd_default.c"):
            out.append(("list", LIST_PX, 1, 6)); continue
        if key in BOX:
            out.append(("box", BOX[key][0], BOX[key][1], 99)); continue
        hit = None
        for f, v in FILEBOX.items():
            if ("osd/" + f) in r:
                hit = v
        if hit:
            out.append(("box", hit[0], hit[1], 99)); continue
        chars = 39 if r.endswith("wifi_net.c") else 23
        out.append(("row", ROW_PX, 1, chars))
    return out


def rows_of(text):
    """the rows a text is drawn in: '|' (rows of a message) and \\n (a label with lines) split it; a page row keeps its marks"""
    out = []
    for part in text.split("|"):
        out.extend(part.split("\n"))
    return out


def fit_one(font, key, text, slots):
    problems = []
    for kind, px, lines, maxch in slots:
        for row in rows_of(text):
            t = sample(row)
            if kind == "row":
                if t.startswith("!"):
                    t = t[1:]
                if SCROLLS.match(key):
                    continue
                try:
                    w = font.width(t)
                except ValueError as e:
                    problems.append(str(e)); continue
                if w > px:
                    problems.append("%d px > %d (%s) |%s|" % (w, px, kind, t))
                if len(t) > maxch:
                    problems.append("%d characters > %d |%s|" % (len(t), maxch, t))
            elif kind in ("list", "palette"):
                try:
                    w = font.width(t)
                except ValueError as e:
                    problems.append(str(e)); continue
                if w > px:
                    problems.append("%d px > %d (%s) |%s|" % (w, px, kind, t))
            else:   # a wrapping box: break where it must, greedy by character (LVGL breaks CJK anywhere, Latin at spaces)
                n, cur, word, wpx = 1, 0, "", 0
                try:
                    for ch in t:
                        g = font.glyph(ch)
                        if g is None:
                            raise ValueError("not in the font: %r in %r" % (ch, t))
                        a = g.adv16 / 16.0
                        if ch == " ":
                            cur += a
                            continue
                        if cur + a > px and cur > 0:
                            n += 1
                            cur = 0
                        cur += a
                except ValueError as e:
                    problems.append(str(e)); continue
                if n > lines:
                    problems.append("%d lines > %d (%d px box) |%s|" % (n, lines, px, t))
    return problems


def main():
    global fails
    ids, uses = scan_strings.scan()
    src_ids = [i for i, _, _ in ids]
    master = scan_strings.read_master()
    # 1
    for i in src_ids:
        if i not in master:
            fail("id in the source but not in lang/strings_en.txt (run scan_strings.py --write): |%s|" % i)
    for i in master:
        if i not in src_ids:
            fail("id in lang/strings_en.txt that no source uses (a label was renamed or removed; run scan_strings.py --write): |%s|" % i)
    print("master: %d ids" % len(master))
    en_font = textfont.language_font("en")
    # English itself: every id measured (information: the long ones are the rows that scroll, or a host-checked text with a value)
    en_over = 0
    for i in src_ids:
        for p in fit_one(en_font, i, i, slots_of(i, uses.get(i, []))):
            en_over += 1
    print("english: %d ids wider than their slot with the value left out (listed by `--report`)" % en_over)
    for code, meta, entries in l10n_lang.load_all():
        d = dict(entries)
        # 2
        for k in d:
            if k not in master:
                fail("%s: translation of an id that no source uses: |%s|" % (code, k))
        # 3
        miss = [k for k in master if k not in d or d[k] == ""]
        kept = [k for k in master if d.get(k) == k]
        print("%s: %d ids, %d translated, %d kept as English on purpose, %d fall back to English" %
              (code, len(master), len(master) - len(miss) - len(kept), len(kept), len(miss)))
        if "--report" in sys.argv or STRICT:
            for k in miss:
                print("   falls back: |%s|" % k)
        if STRICT and miss:
            fail("%s: %d ids have no translation" % (code, len(miss)))
        font = textfont.language_font(code)
        for k, v in entries:
            if k not in master or v == "":
                continue
            # 4
            if convs(k) != convs(v):
                fail("%s: conversions differ |%s| -> |%s|: %s vs %s" % (code, k, v, convs(k), convs(v)))
            # 5
            for ch in v:
                if ch not in "\n" and not font.has(ch):
                    fail("%s: no glyph for %r (U+%04X) in |%s|" % (code, ch, ord(ch), v))
            # 6
            if v != k:
                for p in fit_one(font, k, v, slots_of(k, uses.get(k, []))):
                    fail("%s: |%s| -> %s" % (code, k, p))
        print("%s: font holds %d characters outside ASCII" % (code, len(l10n_lang.used_codepoints(meta, entries))))
    print("check_l10n: %d failures" % fails)
    sys.exit(1 if fails else 0)


main()
