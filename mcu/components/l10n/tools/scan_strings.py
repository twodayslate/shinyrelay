"""scan_strings.py [--write]: every string id the firmware source uses, in source order.

An id is the English text of:
  TR("...")  TRK("...")                    anywhere under components/ (and main/)
  .Name = "..."                            the menu items of osd/osd_default.c (the label of a row of a tab's list)
  every literal of osd/system/play_help.c  (generated from the one help text by osd/system/host/make_play_help.py)
Escapes are read as C reads them. Ids with no letter in them ("%s  %s", ">") are not text and are left out.
--write rewrites lang/strings_en.txt, the checked-in English master (one id a line, \\n \\t \\\\ escaped): the test fails
when the source has an id the master lacks, so a new label is always noticed (and merged) in one reviewed file.
"""
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
L10N = os.path.dirname(HERE)
COMP = os.path.dirname(L10N)
ROOT = os.path.dirname(COMP)
sys.path.insert(0, HERE)
import l10n_lang  # noqa: E402

LIT = r'"((?:[^"\\]|\\.)*)"'
RE_TR = re.compile(r'\bTRK?\(\s*' + LIT + r'\s*\)')
RE_NAME = re.compile(r'\.Name\s*=\s*' + LIT)
SKIP_NAMES = re.compile(r'^(Menu\w*|Battery|LinkToast)$')


def cunesc(s):
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            n = s[i + 1]
            if n in "01234567":
                j = i + 1
                while j < len(s) and j < i + 4 and s[j] in "01234567":
                    j += 1
                out.append(chr(int(s[i + 1:j], 8)))
                i = j
                continue
            out.append({"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'"}.get(n, "\\" + n))
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def sources():
    out = []
    for d in ("components", "main"):
        for p in glob.glob(os.path.join(ROOT, d, "**", "*.[ch]"), recursive=True):
            rel = os.path.relpath(p, ROOT)
            if "/host/" in rel or "/managed_components/" in rel or rel.startswith("components/l10n/") or rel.endswith("/play_help.c"):
                continue
            out.append(rel)
    return sorted(out)


def scan():
    """[(id, file, line)] in file order, first use of an id only (later uses are listed in .uses)."""
    found, uses = [], {}
    for rel in sources():
        txt = open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace").read()
        for rx in (RE_TR, RE_NAME) if rel.endswith("osd/osd_default.c") else (RE_TR,):
            for m in rx.finditer(txt):
                key = cunesc(m.group(1))
                if rx is RE_NAME and SKIP_NAMES.match(key):
                    continue
                line = txt.count("\n", 0, m.start()) + 1
                found.append((key, rel, line))
    ph = os.path.join(COMP, "osd", "system", "play_help.c")
    if os.path.exists(ph):
        rel = os.path.relpath(ph, ROOT)
        for n, ln in enumerate(open(ph, encoding="utf-8"), 1):
            if ln.lstrip().startswith("//") or "#include" in ln:
                continue
            for m in re.finditer(LIT, ln):
                found.append((cunesc(m.group(1)), rel, n))
    ex = os.path.join(L10N, "lang", "extra_ids.txt")   # ids the code builds at run time (whole "ROW1|ROW2" messages)
    if os.path.exists(ex):
        for n, ln in enumerate(open(ex, encoding="utf-8"), 1):
            if ln.strip() and not ln.startswith("##"):
                found.append((l10n_lang.unesc(ln.rstrip("\n")), "components/l10n/lang/extra_ids.txt", n))
    res, seen = [], set()
    for key, rel, line in found:
        if not re.search(r"[A-Za-z]", key):
            continue
        uses.setdefault(key, []).append((rel, line))
        if key not in seen:
            seen.add(key)
            res.append((key, rel, line))
    return res, uses


def master_path():
    return os.path.join(L10N, "lang", "strings_en.txt")


def read_master():
    if not os.path.exists(master_path()):
        return []
    return [l10n_lang.unesc(l.rstrip("\n")) for l in open(master_path(), encoding="utf-8") if l.strip() and not l.startswith("##")]


if __name__ == "__main__":
    ids, uses = scan()
    if "--write" in sys.argv:
        old = read_master()
        keep = [k for k in old if k in {i for i, _, _ in ids}]
        new = [i for i, _, _ in ids if i not in set(keep)]
        # source order of the NEW scan, so the file reads like the menus
        order = [i for i, _, _ in ids]
        with open(master_path(), "w", encoding="utf-8") as fp:
            fp.write("## The English master: every string id the source uses (TR/TRK literals, menu item names, the help pages).\n")
            fp.write("## Written by tools/scan_strings.py --write; the test fails if the source has an id this file lacks.\n")
            for i in order:
                fp.write(l10n_lang.esc(i) + "\n")
        print("%d ids (%d new) -> %s" % (len(order), len(new), master_path()))
    else:
        for i, f, n in ids:
            print("%s:%d\t%s" % (f, n, l10n_lang.esc(i)))
        print("%d ids" % len(ids), file=sys.stderr)
