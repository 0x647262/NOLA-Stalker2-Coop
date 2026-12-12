"""Generate data/s2u_lootsp.tsv from GameData SpawnActorPrototypes.

Static loot spawn points that roll their item independently on every peer:
`ESpawnType::PackOfItems` rows (a weighted roll from a PackOfItemsGroupPrototypes
group) and `ESpawnType::DestructibleObject` rows that carry an item generator or a
stash (the items they drop when broken). Columns, headerless, sorted by SID:

    sid  kind  x  y  z  gen

`kind` is `P` (pack of items) or `D` (destructible drop). `gen` is the pack group
for `P` and the sorted, comma-joined item generator and stash SIDs for `D`.
"""

from __future__ import annotations

import argparse
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg

PACK = "ESpawnType::PackOfItems"
DESTRUCT = "ESpawnType::DestructibleObject"


def parse_row(
    lines: list[str],
) -> tuple[str, float, float, float, str] | None:
    """Return (kind, x, y, z, gen) for a loot spawn point row, else None."""
    f: dict[str, str] = {}
    gens: set[str] = set()
    for raw in lines:
        key, eq, val = raw.partition("=")
        key, val = key.strip(), val.strip()
        if not eq:
            continue
        if key == "PrototypeSID":
            # ItemGeneratorSettings[*].ItemGenerators[*].PrototypeSID
            gens.add(val)
        else:
            f.setdefault(key, val)
    stype = f.get("SpawnType", "")
    if stype not in (PACK, DESTRUCT):
        return None
    if (
        not f.get("LevelName", "").startswith("WorldMap_WP")
        or f.get("SpawnOnStart", "").lower() not in ("true", "1")
        or f.get("DisableLoot", "").lower() == "true"
    ):
        return None
    try:
        x, y, z = (float(f[k]) for k in ("PositionX", "PositionY", "PositionZ"))
    except (KeyError, ValueError):
        return None
    if stype == PACK:
        pack = f.get("PackOfItemsPrototypeSID", "")
        return ("P", x, y, z, pack) if pack else None
    stash = f.get("StashPrototypeSID", "")
    gens.add(stash)
    gens -= {"", "Empty"}
    return ("D", x, y, z, ",".join(sorted(gens))) if gens else None


def build(gd: str) -> list[tuple[str, str, float, float, float, str]]:
    # Later sources (DLC game data) override earlier rows with the same SID. A later block that yields no
    # row is not taken as a removal: it can be a partial override that only touches other fields.
    by_sid: dict[str, tuple[str, float, float, float, str]] = {}
    for key, _attrs, lines in s2cfg.iter_top_blocks(
        s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    ):
        if not s2cfg.HEX32_RE.match(key):
            continue
        r = parse_row(lines)
        if r is not None:
            by_sid[key] = r
    return [(sid, *r) for sid, r in sorted(by_sid.items())]


def render(rows: list[tuple[str, str, float, float, float, str]]) -> str:
    return "".join(
        f"{sid}\t{kind}\t{x:.1f}\t{y:.1f}\t{z:.1f}\t{gen}\n"
        for sid, kind, x, y, z, gen in rows
    )


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_lootsp.tsv from GameData")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=os.path.join(ROOT, "data"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    rows = build(args.gamedata)
    out_path = os.path.join(args.out, "s2u_lootsp.tsv")
    rc = s2cfg.write_or_check(out_path, render(rows), args.check)
    if not args.check and rc == 0:
        print(f"wrote {out_path} ({len(rows)} rows)")
    return rc


if __name__ == "__main__":
    sys.exit(main())
