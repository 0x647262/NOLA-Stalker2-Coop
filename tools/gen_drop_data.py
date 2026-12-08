import argparse
import os
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)
import s2cfg

ROOT = os.path.dirname(TOOLS_DIR)
GAMEDATA = s2cfg.default_gamedata()
LOOT = os.path.join(ROOT, "data", "loot_sids.tsv")
OUT = os.path.join(ROOT, "data", "s2u_drop.tsv")
SKIP_KINDS = {"Money", "Other", "None", ""}


def load_loot_sids(path):
    sids = []
    with open(path, encoding="utf-8") as f:
        f.readline()
        for ln in f:
            p = ln.rstrip("\r\n").split("\t")
            if len(p) >= 3 and p[1] == "s" and p[2]:
                sids.append(p[2])
    return sids


def is_true(val):
    return str(val or "").strip().lower() == "true"


def build(gd, loot_path):
    gd = s2cfg.normalize_gamedata(gd)
    item_paths = s2cfg.cfg_sources(gd, "ItemPrototypes")
    mesh_paths = s2cfg.cfg_sources(gd, "MeshPrototypes")
    if not item_paths:
        raise SystemExit("no ItemPrototypes found under " + gd)
    if not mesh_paths:
        raise SystemExit("no MeshPrototypes found under " + gd)
    items = s2cfg.load_cfg(item_paths, key_by_sid=True)
    meshes = s2cfg.load_cfg(mesh_paths, key_by_sid=True)
    rows = []
    for sid in load_loot_sids(loot_path):
        if sid not in items:
            continue
        m = s2cfg.resolve_merged(items, sid)
        if is_true(m.get("Invisible")) or is_true(m.get("InvisibleInPlayerInventory")) or is_true(m.get("IsQuestItemPrototype")):
            continue
        if m.get("ConsumableType") == "EConsumableType::Guitar":
            continue
        kind = (m.get("Type") or "").split("::")[-1]
        if kind in SKIP_KINDS:
            continue
        msid = m.get("MeshInWorldPrototypeSID") or m.get("MeshPrototypeSID") or ""
        mp = s2cfg.resolve_get(meshes, msid, "MeshPath", default="") if msid else ""
        mesh = s2cfg.asset_name(mp or "")
        if not mesh:
            continue
        max_stack = str(m.get("MaxStackCount") or "1")
        rows.append((sid, mesh, max_stack, kind))
    rows.sort()
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate s2u_drop.tsv from ItemPrototypes + MeshPrototypes + loot_sids.tsv")
    ap.add_argument("--gamedata", "--cfg", dest="gamedata", default=GAMEDATA)
    ap.add_argument("--loot", default=LOOT)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args(argv)
    rows = build(a.gamedata, a.loot)
    txt = "sid\tmesh\tmax_stack\tkind\n" + "".join("\t".join(r) + "\n" for r in rows)
    if a.check:
        cur = open(a.out, encoding="utf-8", newline="").read() if os.path.exists(a.out) else ""
        if cur != txt:
            print("DIFF " + a.out)
            return 1
        print("OK " + a.out)
        return 0
    if os.path.dirname(os.path.abspath(a.out)):
        os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    print("%s: %d rows" % (a.out, len(rows)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
