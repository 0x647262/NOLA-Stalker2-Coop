"""Generate data/s2u_cont.tsv from GameData SpawnActorPrototypes + ItemGeneratorPrototypes."""
from __future__ import annotations

import argparse
import os
import re
import sys
from typing import Dict, FrozenSet, List, Set, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg


def build(gd: str) -> List[Tuple[str, str, str, str, str, str, str, int]]:
    items = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "ItemPrototypes"))
    wgs = s2cfg.load_cfg(s2cfg.cfg_sources(gd, os.path.join("WeaponData", "WeaponGeneralSetupPrototypes")))
    ig = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "ItemGeneratorPrototypes"))
    objs = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "ObjPrototypes"))

    canon_item: Dict[str, str] = {}
    cal_ammos: Dict[str, Set[str]] = {}
    wpn_cal: Dict[str, str] = {}

    for k in items:
        if k.startswith("[") or "Template" in k:
            continue
        canon_item[k.lower()] = k
        t = s2cfg.resolve_get(items, k, "Type", default="")
        if t == "EItemType::Ammo":
            cal = s2cfg.resolve_get(items, k, "Caliber", default="")
            if cal:
                cal_ammos.setdefault(cal, set()).add(k)
        elif t == "EItemType::Weapon":
            gws = s2cfg.resolve_get(items, k, "GeneralWeaponSetup", default="")
            if gws and gws in wgs:
                cal = s2cfg.resolve_get(wgs, gws, "AmmoCaliber", default="")
                if cal:
                    wpn_cal[k] = cal

    def norm_sid(s: str) -> str:
        return canon_item.get(s.lower(), s)

    ig_cache: Dict[str, FrozenSet[str]] = {}

    def ig_items(ig_sid: str, seen: Set[str] | None = None) -> FrozenSet[str]:
        if not ig_sid or ig_sid not in ig:
            return frozenset()
        if seen is None:
            if ig_sid in ig_cache:
                return ig_cache[ig_sid]
            seen = set()
        if ig_sid in seen:
            return frozenset()
        next_seen = seen | {ig_sid}
        out: Set[str] = set()
        im = s2cfg.resolve_merged(ig, ig_sid)
        for cat in s2cfg.list_values(im.get("ItemGenerator")):
            if not isinstance(cat, dict):
                continue
            for pi in s2cfg.list_values(cat.get("PossibleItems")):
                if not isinstance(pi, dict):
                    continue
                isid = pi.get("ItemPrototypeSID", "")
                sub = pi.get("ItemGeneratorPrototypeSID", "")
                if isid and isid.lower() != "empty":
                    ns = norm_sid(isid)
                    out.add(ns)
                    if ns in wpn_cal:
                        out |= cal_ammos.get(wpn_cal[ns], set())
                if sub:
                    out |= ig_items(sub, next_seen)
        res = frozenset(out)
        if len(next_seen) == 1:
            ig_cache[ig_sid] = res
        return res

    stash_cache: Dict[str, FrozenSet[str]] = {}
    for key, _attrs, lines in s2cfg.iter_top_blocks(s2cfg.cfg_sources(gd, "StashPrototypes")):
        txt = "\n".join(lines)
        out: Set[str] = set()
        for isid in re.findall(r"ItemPrototypeSID\s*=\s*(\S+)", txt):
            if isid.lower() != "empty":
                out.add(norm_sid(isid))
        for cal in re.findall(r"PriorityCaliber\s*=\s*(\S+)", txt):
            if cal != "EAmmoCaliber::None":
                out |= cal_ammos.get(cal, set())
        stash_cache[key] = frozenset(out)

    rows: List[Tuple[str, str, str, str, str, str, str, int]] = []
    for key, attrs, lines in s2cfg.iter_top_blocks(s2cfg.cfg_sources(gd, "SpawnActorPrototypes")):
        stype = psid = px = py = pz = level = dl = ons = stash = ""
        for ln in lines:
            if ln.startswith("SpawnType ="):
                stype = ln.split("=", 1)[1].strip()
            elif ln.startswith("SpawnedPrototypeSID ="):
                psid = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionX ="):
                px = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionY ="):
                py = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionZ ="):
                pz = ln.split("=", 1)[1].strip()
            elif ln.startswith("LevelName ="):
                level = ln.split("=", 1)[1].strip()
            elif ln.startswith("DisableLoot ="):
                dl = ln.split("=", 1)[1].strip()
            elif ln.startswith("SpawnOnStart ="):
                ons = ln.split("=", 1)[1].strip()
            elif ln.startswith("StashPrototypeSID ="):
                stash = ln.split("=", 1)[1].strip()

        if stype not in ("ESpawnType::ItemContainer", "ESpawnType::DeadBody"):
            continue
        if not level.startswith("WorldMap_WP") or ons != "true" or dl == "true":
            continue

        items_set: Set[str] = set()
        if stype == "ESpawnType::ItemContainer":
            d = s2cfg.parse_block(lines, attrs)
            for rank_blk in s2cfg.list_values(d.get("ItemGeneratorSettings")):
                if isinstance(rank_blk, dict):
                    for g in s2cfg.list_values(rank_blk.get("ItemGenerators")):
                        if isinstance(g, dict) and g.get("PrototypeSID"):
                            items_set |= ig_items(g["PrototypeSID"])
            for sn in (x.strip() for x in stash.split(",") if x.strip()):
                items_set |= stash_cache.get(sn, frozenset())
        else:
            ig_sid = s2cfg.resolve_get(objs, psid, "ItemGeneratorPrototypeSID", default="") if psid in objs else ""
            items_set |= ig_items(ig_sid)

        x, y = float(px), float(py)
        reg = f"R{int(x // 200000):02d}_{int(y // 200000):02d}"
        rows.append((key, stype.replace("ESpawnType::", ""), psid, px, py, pz, reg, len(items_set)))

    rows.sort(key=lambda r: r[0])
    return rows


def render(rows: List[Tuple[str, str, str, str, str, str, str, int]]) -> str:
    return "".join(f"{k}\t{st}\t{ps}\t{px}\t{py}\t{pz}\t{reg}\t{cnt}\n" for k, st, ps, px, py, pz, reg, cnt in rows)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_cont.tsv from GameData")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    rows = build(args.gamedata)
    txt = render(rows)
    out_path = os.path.join(args.out, "s2u_cont.tsv")
    if args.check:
        cur = open(out_path, encoding="utf-8", newline="").read() if os.path.exists(out_path) else ""
        if cur != txt:
            print(f"DIFF s2u_cont.tsv ({len(rows)} rows)")
            return 1
        print(f"OK s2u_cont.tsv ({len(rows)} rows)")
        return 0
    os.makedirs(args.out, exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    print(f"wrote {out_path} ({len(rows)} rows)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
