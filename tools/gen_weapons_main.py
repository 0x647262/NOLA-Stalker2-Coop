"""Generate data/weapons_main.tsv, data/diff_weapon_mult_main.tsv, and data/s2u_wshot.tsv from GameData."""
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

WSPFX = "/Game/_STALKER2/Audio/WwiseAudio/Events/"

WSFAM = [
    ("A", "AssaultR", "medium"),
    ("H", "Pistolet", "small"),
    ("M", "MachineGun", "huge"),
    ("P", "PP", "small"),
    ("S", "Shotgun", "shotgun"),
]

WSMZ = [
    "Muzzle",
    "muzzle",
    "jnt_muzzle",
    "MuzzleFlash",
    "FX_Muzzle",
    "socket_muzzle",
    "Fire",
    "jnt_fire",
]

SUBCAT_TO_FAM = {
    "pt": "H",
    "smg": "P",
    "ar": "A",
    "mg": "M",
    "shg": "S",
    "dmr": "A",
    "sr": "A",
    "gl": "A",
}

TPL_TO_FAM = {
    "TemplatePistol": "H",
    "TemplateSMG": "P",
    "TemplateShotgun": "S",
    "TemplateMG": "M",
    "TemplateRifle": "A",
    "TemplateDMR": "A",
    "TemplateSniper": "A",
}

DIFF_SKIP = {"Default", "Empty", "Custom"}


def _ref_chain(nodes: dict, key: str) -> List[str]:
    cur = key
    seen = set()
    chain: List[str] = []
    while cur and cur not in seen and cur in nodes:
        seen.add(cur)
        chain.append(cur)
        rk = (nodes[cur].get("__attrs__") or {}).get("refkey", "")
        if rk.startswith("[") and rk.endswith("]"):
            rk = rk[1:-1]
        cur = rk if rk in nodes else None
    return chain


def _parse_num(val: object, pct: bool = False) -> float:
    s = str(val).strip().rstrip("fF")
    if not s:
        return 0.0
    if s.endswith("%"):
        return float(s[:-1]) / 100.0
    v = float(s)
    return v / 100.0 if pct and v > 1.0 else v


def _fmt_compact(v: float) -> str:
    if v == int(v):
        return str(int(v))
    return str(v)


def _mesh_family(mesh_path: str, chain: List[str]) -> str:
    parts = mesh_path.lower().split("/")
    if "weapons" in parts:
        idx = parts.index("weapons")
        if idx + 1 < len(parts) and parts[idx + 1] in SUBCAT_TO_FAM:
            return SUBCAT_TO_FAM[parts[idx + 1]]
    for ancestor in chain:
        if ancestor in TPL_TO_FAM:
            return TPL_TO_FAM[ancestor]
    return "A"


def build(gd: str) -> Tuple[List[Tuple[str, List[float]]], List[Tuple[str, float]], List[Tuple[str, str, str, float]]]:
    cws = s2cfg.load_cfg(s2cfg.cfg_sources(gd, os.path.join("WeaponData", "CharacterWeaponSettingsPrototypes")))
    wgs = s2cfg.load_cfg(s2cfg.cfg_sources(gd, os.path.join("WeaponData", "WeaponGeneralSetupPrototypes")))
    ip_paths = [
        p for p in s2cfg.cfg_sources(gd, "ItemPrototypes")
        if os.path.basename(p).lower() != "questitemprototypes.cfg"
    ]
    items = s2cfg.load_cfg(ip_paths)
    meshes = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "MeshPrototypes"), key_by_sid=True)
    diffs = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "DifficultyPrototypes"))

    by_sk: Dict[str, List[Tuple[int, str, str, List[str]]]] = {}
    for key, node in items.items():
        if key.startswith("[") or "Template" in key or key.lower().endswith(("patch", "_patch")):
            continue
        attrs = node.get("__attrs__") or {}
        refurl = attrs.get("refurl", "")
        if refurl and refurl != "../ItemPrototypes.cfg" and not refurl.startswith("@BaseGame/ItemPrototypes"):
            continue
        if s2cfg.resolve_get(items, key, "Type", default="") != "EItemType::Weapon":
            continue
        msid = s2cfg.resolve_get(items, key, "MeshPrototypeSID", default="")
        if not msid or msid not in meshes:
            continue
        if s2cfg.resolve_get(meshes, msid, "MeshType", default="") != "EMeshSubType::Skeletal":
            continue
        mpath = s2cfg.asset_path(s2cfg.resolve_get(meshes, msid, "MeshPath", default=""))
        sk = s2cfg.asset_name(mpath)
        if not sk:
            continue
        chain = _ref_chain(items, key)
        by_sk.setdefault(sk, []).append((len(chain), key, mpath, chain))

    weapons: List[Tuple[str, List[float]]] = []
    wshots: List[Tuple[str, str, str, float]] = []

    for sk in sorted(by_sk.keys()):
        cands = sorted(by_sk[sk], key=lambda t: (t[0], t[1]))
        _, base_key, mpath, chain = cands[0]
        pwa = s2cfg.resolve_get(items, base_key, "PlayerWeaponAttributes", default="")
        gws = s2cfg.resolve_get(items, base_key, "GeneralWeaponSetup", default="")
        if not pwa or pwa not in cws or not gws or gws not in wgs:
            continue

        cm = s2cfg.resolve_merged(cws, pwa)
        gm = s2cfg.resolve_merged(wgs, gws)

        stats = [
            _parse_num(cm.get("BaseDamage", "0")),
            _parse_num(cm.get("ArmorPiercing", "0")),
            _parse_num(cm.get("EffectiveFireDistanceMax", "0")),
            _parse_num(cm.get("DistanceDropOffLength", "0")),
            _parse_num(cm.get("MinBulletDistanceDamageModifier", "0")),
            _parse_num(cm.get("BaseBleeding", "0")),
            _parse_num(cm.get("ChanceBleedingPerShot", "0"), pct=True),
        ]
        weapons.append((sk, stats))

        ev = s2cfg.asset_path(gm.get("FireEventOneShot", ""))
        if ev.startswith(WSPFX):
            ev = ev[len(WSPFX):]
        fam = _mesh_family(mpath, chain)
        fi = _parse_num(gm.get("FireInterval", "0"))
        wshots.append((sk, ev, fam, fi))

    diff_rows: List[Tuple[str, float]] = []
    for key in sorted(diffs.keys()):
        if key in DIFF_SKIP or key.endswith("_Xbox"):
            continue
        val = s2cfg.resolve_get(diffs, key, "EnvironmentDifficulty", "Weapon_BaseDamage", default=None)
        if val is not None:
            diff_rows.append((key, _parse_num(val)))

    return weapons, diff_rows, wshots


def render_weapons(weapons: List[Tuple[str, List[float]]]) -> str:
    lines = ["k1\tk2\tt\tv"]
    for sk, stats in weapons:
        for i in range(5):
            lines.append(f"s{sk}\ti{i + 1}\tf\t{stats[i]}")
    for sk, stats in weapons:
        lines.append(f"s{sk}\ti6\tf\t{_fmt_compact(stats[5])}")
        lines.append(f"s{sk}\ti7\tf\t{_fmt_compact(stats[6])}")
    return "\n".join(lines) + "\n"


def render_diff(diff_rows: List[Tuple[str, float]]) -> str:
    lines = ["k1\tt\tv"]
    for name, mult in diff_rows:
        lines.append(f"s{name}\tf\t{mult}")
    return "\n".join(lines) + "\n"


def render_wshot(wshots: List[Tuple[str, str, str, float]]) -> str:
    lines = ["k1\tk2\tk3\tt\tv"]
    for code, grp, sz in WSFAM:
        lines.append(f"sWSFAM\ts{code}\ti1\ts\t{grp}")
        lines.append(f"sWSFAM\ts{code}\ti2\ts\t{sz}")
    for sk, ev, fam, fi in wshots:
        lines.append(f"sWSHOT\ts{sk}\ti1\ts\t{ev}")
        lines.append(f"sWSHOT\ts{sk}\ti2\ts\t{fam}")
        lines.append(f"sWSHOT\ts{sk}\ti3\tf\t{fi}")
    for i, sock in enumerate(WSMZ, 1):
        lines.append(f"sWSMZ\ti{i}\t\ts\t{sock}")
    lines.append(f"sWSPFX\t\t\ts\t{WSPFX}")
    return "\n".join(lines) + "\n"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate weapons_main.tsv, diff_weapon_mult_main.tsv, s2u_wshot.tsv")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    weapons, diff_rows, wshots = build(args.gamedata)
    files = {
        "weapons_main.tsv": render_weapons(weapons),
        "diff_weapon_mult_main.tsv": render_diff(diff_rows),
        "s2u_wshot.tsv": render_wshot(wshots),
    }

    bad = 0
    for name, txt in files.items():
        out_path = os.path.join(args.out, name)
        if args.check:
            cur = open(out_path, encoding="utf-8", newline="").read() if os.path.exists(out_path) else ""
            if cur != txt:
                bad += 1
                print(f"DIFF {name} ({txt.count(chr(10)) - 1} rows)")
            else:
                print(f"OK {name} ({txt.count(chr(10)) - 1} rows)")
        else:
            os.makedirs(args.out, exist_ok=True)
            with open(out_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(txt)
            print(f"wrote {out_path} ({txt.count(chr(10)) - 1} rows)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
