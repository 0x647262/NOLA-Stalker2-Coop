"""Generate data/loot_sids.tsv from GameData ItemPrototypes.cfg."""
from __future__ import annotations

import argparse
import os
import sys
from typing import List

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg

LOOT_TYPES = {
    "EItemType::Ammo",
    "EItemType::Armor",
    "EItemType::Artifact",
    "EItemType::Attach",
    "EItemType::Binoculars",
    "EItemType::Consumable",
    "EItemType::Detector",
    "EItemType::Grenade",
    "EItemType::MutantLoot",
    "EItemType::NightVisionGoggles",
    "EItemType::Weapon",
}


def _inherits_from(nodes: dict, key: str, target: str) -> bool:
    cur = key
    seen = set()
    while cur and cur not in seen and cur in nodes:
        seen.add(cur)
        attrs = nodes[cur].get("__attrs__") or {}
        rk = attrs.get("refkey", "")
        if rk == target:
            return True
        if rk.startswith("[") and rk.endswith("]"):
            rk = rk[1:-1]
        cur = rk if rk in nodes else None
    return False


def build(gd: str) -> List[str]:
    paths = [
        p for p in s2cfg.cfg_sources(gd, "ItemPrototypes")
        if os.path.basename(p).lower() != "questitemprototypes.cfg"
    ]
    items = s2cfg.load_cfg(paths)
    sids: List[str] = []
    for key, node in items.items():
        if key.startswith("[") or "Template" in key or key.lower().endswith(("patch", "_patch")):
            continue
        attrs = node.get("__attrs__") or {}
        refurl = attrs.get("refurl", "")
        if refurl and refurl != "../ItemPrototypes.cfg" and not refurl.startswith("@BaseGame/ItemPrototypes"):
            continue
        item_type = s2cfg.resolve_get(items, key, "Type", default="")
        if item_type in LOOT_TYPES or _inherits_from(items, key, "MoneyCardTemplate"):
            sids.append(key)
    sids.sort()
    return sids


def render(sids: List[str]) -> str:
    lines = ["k1\tt\tv"]
    for i, sid in enumerate(sids, 1):
        lines.append(f"i{i}\ts\t{sid}")
    return "\n".join(lines) + "\n"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate loot_sids.tsv from GameData ItemPrototypes.cfg")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    sids = build(args.gamedata)
    txt = render(sids)
    out_path = os.path.join(args.out, "loot_sids.tsv")
    if args.check:
        cur = open(out_path, encoding="utf-8", newline="").read() if os.path.exists(out_path) else ""
        if cur != txt:
            print(f"DIFF loot_sids.tsv ({len(sids)} rows)")
            return 1
        print(f"OK loot_sids.tsv ({len(sids)} rows)")
        return 0
    os.makedirs(args.out, exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    print(f"wrote {out_path} ({len(sids)} rows)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
