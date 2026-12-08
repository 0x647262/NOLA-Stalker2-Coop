import argparse
import os
import re
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)
import s2cfg

ROOT = os.path.dirname(TOOLS_DIR)
GD = s2cfg.default_gamedata()
OUT = os.path.join(ROOT, "data", "s2u_qobj.tsv")

OPEN = re.compile(r"^\s*(\S+)\s*:\s*struct\.begin")
CLOSE = re.compile(r"^\s*struct\.end")
KV = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*?)\s*$")


def parse(path, rows):
    depth = 0
    node = None
    with open(path, encoding="utf-8-sig", errors="replace") as f:
        for ln in f:
            m = OPEN.match(ln)
            if m:
                depth += 1
                if depth == 1:
                    node = {"sid": m.group(1), "q": "", "g": ""}
                continue
            if CLOSE.match(ln):
                if depth == 1 and node and node["g"].strip("0") and node["q"]:
                    rows.append((node["g"].upper(), node["q"], node["sid"]))
                depth -= 1
                if depth == 0:
                    node = None
                continue
            m = KV.match(ln)
            if m and node and depth == 1:
                k, v = m.group(1), m.group(2)
                if k == "QuestSID":
                    node["q"] = v
                elif k == "InteractableQuestGuid":
                    node["g"] = v


def quest_paths(gd):
    if os.path.isfile(gd):
        return [gd]
    paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    if not paths and os.path.isdir(gd):
        paths = [os.path.join(gd, f) for f in sorted(os.listdir(gd)) if f.endswith(".cfg")]
    return paths


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate s2u_qobj.tsv from QuestNodePrototypes")
    ap.add_argument("pos_gd", nargs="?", default=None)
    ap.add_argument("--gamedata", "--cfg", dest="gamedata", default=None)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args(argv)
    gd = s2cfg.normalize_gamedata(a.gamedata or a.pos_gd or GD)
    paths = quest_paths(gd)
    if not paths:
        sys.exit("no QuestNodePrototypes found under " + gd)
    rows = []
    for p in paths:
        parse(p, rows)
    rows.sort()
    txt = "guid\tquest\tnode\n" + "".join("%s\t%s\t%s\n" % r for r in rows)
    if a.check:
        cur = open(a.out, encoding="utf-8", newline="").read() if os.path.exists(a.out) else ""
        if cur != txt:
            print("DIFF " + a.out)
            sys.exit(1)
        print("OK " + a.out)
    else:
        if os.path.dirname(os.path.abspath(a.out)):
            os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
        with open(a.out, "w", encoding="utf-8", newline="\n") as o:
            o.write(txt)
    print("%d objective rows (%d guids, %d quests) -> %s" % (len(rows), len({r[0] for r in rows}), len({r[1] for r in rows}), a.out))


if __name__ == "__main__":
    main()
