"""l10n_lang.py: the language files (lang/<code>.tsv), shared by the generator, the checks and the renders.

A language file is UTF-8 text, one string per line:   ENGLISH TEXT <TAB> TRANSLATION
The English text is the id (it is exactly the literal TR("...") has in the C source), so an id never needs a
number and a merge of two branches that add labels never collides. In a text a TAB is \\t, a newline \\n, a
backslash \\\\ . Lines starting with ## are comments; lines starting with # then a word are the file's header:
  #lang  ja          the code (the file is lang/ja.tsv)
  #id    1           the number stored in the unit's NVS (never reuse, never change; English is 0)
  #name  日本語       the language's own name, shown on SYSTEM > LANGUAGE
  #font  fonts/misaki_gothic.bdf   the BDF the language's characters (code >= 0x80) are taken from
A missing or empty translation is not an error: the unit shows the English text (L10n_Tr falls back).
"""
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
L10N = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import textfont  # noqa: E402


def esc(s):
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n")


def unesc(s):
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            n = s[i + 1]
            out.append({"t": "\t", "n": "\n", "\\": "\\"}.get(n, "\\" + n))
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def fnv1a(s):
    h = 0x811C9DC5
    for b in s.encode("utf-8"):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def parse_tsv(path):
    meta, entries, seen = {}, [], set()
    for n, line in enumerate(open(path, encoding="utf-8"), 1):
        line = line.rstrip("\n")
        if not line or line.startswith("##"):
            continue
        parts = line.split("\t")
        if parts[0].startswith("#") and len(parts[0]) > 1 and parts[0][1:].isalpha():
            meta[parts[0][1:]] = parts[1] if len(parts) > 1 else ""
            continue
        en = unesc(parts[0])
        tr = unesc(parts[1]) if len(parts) > 1 else ""
        if tr == "=":
            tr = en            # "=": this text stays as it is in this language (a name, an address)
        if en in seen:
            raise SystemExit("%s:%d: duplicate id |%s|" % (path, n, en))
        seen.add(en)
        entries.append((en, tr))
    return meta, entries


def lang_files():
    return sorted(glob.glob(os.path.join(L10N, "lang", "*.tsv")))


def load_all():
    """[(code, meta, entries)] for every language file, id order; validates the headers."""
    langs, ids = [], {}
    for p in lang_files():
        meta, entries = parse_tsv(p)
        code = os.path.splitext(os.path.basename(p))[0]
        if meta.get("lang") != code:
            raise SystemExit("%s: #lang must be %s" % (p, code))
        i = int(meta["id"])
        if i in ids or i < 1:
            raise SystemExit("%s: #id %d is taken or below 1 (English is 0)" % (p, i))
        ids[i] = code
        langs.append((i, code, meta, entries))
    langs.sort()
    for k, (i, _, _, _) in enumerate(langs):
        if i != k + 1:
            raise SystemExit("language ids must be 1, 2, 3 ... without a gap (got %d at place %d): the table is indexed by it" % (i, k + 1))
    return [(c, m, e) for _, c, m, e in langs]


def used_codepoints(meta, entries):
    cps = {ord(c) for _, tr in entries for c in tr if ord(c) >= 0x80}
    cps |= {ord(c) for c in meta.get("name", "") if ord(c) >= 0x80}
    return sorted(cps)


def bdf_for(meta):
    return os.path.join(L10N, meta["font"])


_bdf_cache = {}


def font_for(code):
    for c, meta, entries in load_all():
        if c == code:
            if meta["font"] not in _bdf_cache:
                _bdf_cache[meta["font"]] = textfont.parse_bdf(bdf_for(meta))
            bdf = _bdf_cache[meta["font"]]
            return textfont.Font({cp: bdf[cp] for cp in used_codepoints(meta, entries) if cp in bdf})
    raise SystemExit("no language file lang/%s.tsv" % code)


_tr_cache = {}


def lang_code():
    """the language a host run draws in: L10N_LANG (the C side reads the same variable), default English"""
    return os.environ.get("L10N_LANG", "en") or "en"


def tr(text, code=None):
    """what the unit shows for text in a language (the English text when it has no translation: L10n_Tr's fallback)"""
    code = code or lang_code()
    if code == "en":
        return text
    if code not in _tr_cache:
        d = {}
        for c, _, entries in load_all():
            d[c] = {en: t for en, t in entries if t}
        _tr_cache.update(d)
    return _tr_cache.get(code, {}).get(text, text)
