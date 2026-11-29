"""l10n_shots.py OUTDIR [LANG ...]: every host page render, in every language, as PNGs; fails on a row that does not fit.

Runs the host programs (games_shots, gg_shots, clock_shots, dl_shots, custom_shots, share_shots, fw_shots: the REAL page code over
scripted state) with L10N_LANG=<lang>, and renders their rows with the language's font (osd_page.py / osd_phone.py / fw_fit.py read the
same variable and measure with fingfai + the language's subset, which is what the unit's lv_font_t draws).
  OUTDIR/<lang>/<program>_<page>.png      and  OUTDIR/<lang>/INDEX.txt
usage: python3 -I l10n_shots.py shots_l10n en ja     (BG=... the OSD background picture, default the lane's /chromatic_wifi/shots/ble1/phone2.png)
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BG = os.environ.get("BG", os.path.expanduser("~/chromatic_wifi/shots/ble1/phone2.png"))
FONT = os.path.join(HERE, "..", "..", "..", "fonts", "fingfai.c")
OSD_PAGE = os.path.join(HERE, "osd_page.py")
OSD_PHONE = os.path.join(HERE, "..", "..", "..", "cwl", "host", "osd_phone.py")
IMG = os.path.join(HERE, "..", "..", "..", "images", "img_chromatic.c")
out_root = sys.argv[1]
langs = sys.argv[2:] or ["en", "ja"]
fails = 0
total = 0


def run(cmd, env, stdin=None):
    return subprocess.run(cmd, env=env, input=stdin, capture_output=True, text=True, cwd=HERE)


for lang in langs:
    env = dict(os.environ, L10N_LANG=lang)
    od = os.path.join(out_root, lang)
    os.makedirs(od, exist_ok=True)
    index = []
    # pages with a tab list: n|tabs|r0..r6 (osd_page.py)
    for prog in ("games_shots", "gg_shots", "clock_shots"):
        r = run(["./" + prog], env)
        for line in r.stdout.splitlines():
            f = line.split("|")
            if len(f) < 9:
                continue
            n, tabs, rows = f[0], f[1], f[2:9]
            png = os.path.join(od, "%s_%s.png" % (prog, n))
            p = run(["python3", "-I", OSD_PAGE, FONT, png, tabs] + rows, env)
            total += 1
            if p.returncode:
                fails += 1
                print("FAIL %s %s %s:\n%s" % (lang, prog, n, p.stdout))
            index.append(png)
    # pages drawn over the phone picture: n|r0..r6 (osd_phone.py)
    for prog in ("dl_shots", "custom_shots", "share_shots"):
        if not os.path.exists(os.path.join(HERE, prog)):
            continue
        r = run(["./" + prog], env)
        for line in r.stdout.splitlines():
            f = line.split("|")
            if len(f) < 8:
                continue
            n, rows = f[0], f[1:8]
            png = os.path.join(od, "%s_%s.png" % (prog, n))
            tabs = {"dl_shots": "GET  GAMES,*DOWNLOAD,UPDATE,CUSTOM,LANGUAGE",
                    "share_shots": "GET  GAMES,*DOWNLOAD,UPDATE,CUSTOM,LANGUAGE",
                    "custom_shots": ("DOWNLOAD,UPDATE,*CUSTOM,LANGUAGE,SERIAL  #" if n.startswith("c") else "GET  GAMES,DOWNLOAD,*UPDATE,CUSTOM,LANGUAGE")}[prog]
            p = run(["python3", "-I", OSD_PHONE, FONT, BG, png] + rows, dict(env, L10N_TABS=tabs))
            total += 1
            bad = p.returncode or ") OVER," in p.stdout
            if bad:
                fails += 1
                print("FAIL %s %s %s:\n%s" % (lang, prog, n, p.stdout))
            index.append(png)
    # LANGUAGE, LINK CABLE, ONLINE, NETWORK: labels where the page put them (pages_shots.c)
    r = run(["./pages_shots"], env)
    for line in r.stdout.splitlines():
        n = line.split("\t")[0]
        png = os.path.join(od, "pages_shots_%s.png" % n)
        p = run(["python3", "-I", os.path.join(HERE, "osd_labels.py"), png, line], env)
        total += 1
        if p.returncode:
            fails += 1
            print("FAIL %s pages_shots %s:\n%s" % (lang, n, p.stdout))
        index.append(png)
    if r.returncode:
        fails += 1
        print("FAIL %s pages_shots exited %d: %s" % (lang, r.returncode, r.stderr[-400:]))
    # SYSTEM INFO
    r = run(["./fw_shots"], env)
    p = run(["python3", "-I", os.path.join(HERE, "fw_fit.py"), FONT, IMG, BG, od], env, stdin=r.stdout)
    total += 1
    if p.returncode:
        fails += 1
        print("FAIL %s fw:\n%s" % (lang, p.stdout))
    index += [l for l in p.stdout.splitlines() if l.endswith(".png")]
    open(os.path.join(od, "INDEX.txt"), "w").write("\n".join(index) + "\n")
    print("%s: %d renders in %s" % (lang, len(index), od))
print("l10n_shots: %d pages, %d failed" % (total, fails))
sys.exit(1 if fails else 0)
