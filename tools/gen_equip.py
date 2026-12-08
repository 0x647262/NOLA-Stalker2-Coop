"""Generate data/s2u_equip.tsv and data/pup_armor_gen.tsv from GameData."""
from __future__ import annotations

import argparse
import os
import sys
from typing import Dict, List, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg

TYPE_TO_KIND = {
    "EItemType::Armor": "armor",
    "EItemType::Artifact": "artifact",
    "EItemType::Binoculars": "binoculars",
    "EItemType::Detector": "detector",
    "EItemType::NightVisionGoggles": "nvg",
    "EItemType::Weapon": "weapon",
}


def build(gd: str) -> Tuple[List[Tuple[str, str, str, str]], List[Tuple[str, str]]]:
    ip_paths = [
        p for p in s2cfg.cfg_sources(gd, "ItemPrototypes")
        if os.path.basename(p).lower() != "questitemprototypes.cfg"
    ]
    items = s2cfg.load_cfg(ip_paths)
    wgs = s2cfg.load_cfg(s2cfg.cfg_sources(gd, os.path.join("WeaponData", "WeaponGeneralSetupPrototypes")))

    cal_ammo: Dict[str, str] = {}
    for key in items:
        if key.startswith("[") or "Template" in key:
            continue
        if s2cfg.resolve_get(items, key, "Type", default="") != "EItemType::Ammo":
            continue
        if s2cfg.resolve_get(items, key, "AmmoType", default="") != "EAmmoType::Default":
            continue
        cal = s2cfg.resolve_get(items, key, "Caliber", default="")
        if cal and cal not in cal_ammo:
            cal_ammo[cal] = key

    equip_rows: List[Tuple[str, str, str, str]] = []
    armor_gen_rows: List[Tuple[str, str]] = []

    for key, node in items.items():
        if key.startswith("[") or "Template" in key or key.lower().endswith(("patch", "_patch")):
            continue
        attrs = node.get("__attrs__") or {}
        refurl = attrs.get("refurl", "")
        if refurl and refurl != "../ItemPrototypes.cfg" and not refurl.startswith("@BaseGame/ItemPrototypes"):
            continue
        item_type = s2cfg.resolve_get(items, key, "Type", default="")
        kind = TYPE_TO_KIND.get(item_type)
        if not kind:
            continue

        ammo = ""
        mag = ""
        if kind == "weapon":
            gws_sid = s2cfg.resolve_get(items, key, "GeneralWeaponSetup", default="")
            if gws_sid and gws_sid in wgs:
                cal = s2cfg.resolve_get(wgs, gws_sid, "AmmoCaliber", default="")
                ammo = cal_ammo.get(cal, "")
                ma = s2cfg.resolve_get(wgs, gws_sid, "MaxAmmo", default="")
                if ma != "":
                    try:
                        mag = str(int(float(str(ma).rstrip("fF"))))
                    except ValueError:
                        mag = ""
        elif kind == "armor":
            nmg = s2cfg.resolve_get(items, key, "NpcMeshGenerator", default=None)
            vals = s2cfg.list_values(nmg)
            if vals and isinstance(vals[0], dict):
                gen_sid = vals[0].get("MeshGeneratorPrototypeSID", "")
                if gen_sid:
                    armor_gen_rows.append((key, gen_sid))

        equip_rows.append((key, kind, ammo, mag))

    equip_rows.sort(key=lambda r: r[0])
    armor_gen_rows.sort(key=lambda r: r[0])
    return equip_rows, armor_gen_rows


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_equip.tsv + pup_armor_gen.tsv from GameData")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    equip_rows, armor_gen_rows = build(args.gamedata)
    files = {
        "s2u_equip.tsv": "".join(f"{a}\t{b}\t{c}\t{d}\n" for a, b, c, d in equip_rows),
        "pup_armor_gen.tsv": "".join(f"{a}\t{b}\n" for a, b in armor_gen_rows),
    }

    bad = 0
    for name, txt in files.items():
        out_path = os.path.join(args.out, name)
        if args.check:
            cur = open(out_path, encoding="utf-8", newline="").read() if os.path.exists(out_path) else ""
            if cur != txt:
                bad += 1
                print(f"DIFF {name} ({txt.count(chr(10))} rows)")
            else:
                print(f"OK {name} ({txt.count(chr(10))} rows)")
        else:
            os.makedirs(args.out, exist_ok=True)
            with open(out_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(txt)
            print(f"wrote {out_path} ({txt.count(chr(10))} rows)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
