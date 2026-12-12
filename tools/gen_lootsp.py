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


Fields = tuple[dict[str, str], "set[str] | None"]


def parse_fields(lines: list[str]) -> Fields:
    """Return the block's own scalar fields and its item generator SIDs.

    Only keys directly in the block count as fields, so a value nested in a sub-struct can never
    shadow them. Generator SIDs are the `PrototypeSID` values below `ItemGeneratorSettings`; the
    set is None when the block does not mention `ItemGeneratorSettings` at all.
    """
    f: dict[str, str] = {}
    gens: set[str] | None = None
    path: list[str] = []
    for raw in lines:
        s = raw.strip()
        if s.startswith("struct.end"):
            if path:
                path.pop()
            continue
        head, eq, val = s.partition("=")
        if ": struct.begin" in head or ":struct.begin" in head:
            name = head.split(":", 1)[0].strip()
            path.append(name)
            if len(path) == 1 and name == "ItemGeneratorSettings" and gens is None:
                gens = set()
            continue
        if not eq:
            continue
        key, val = head.strip(), val.strip()
        if not path:
            if key == "ItemGeneratorSettings" and gens is None:
                gens = set()
            f.setdefault(key, val)
        elif key == "PrototypeSID" and path[0] == "ItemGeneratorSettings":
            gens = (gens or set()) | {val}
    return f, gens


def merge_fields(into: Fields | None, over: Fields) -> Fields:
    """Apply a later source's block over an earlier one: its fields win, the rest stay.

    A later ItemGeneratorSettings list replaces the earlier list as a whole; the game data overrides whole lists.
    """
    if into is None:
        return over
    f, gens = into
    f = {**f, **over[0]}
    return f, (over[1] if over[1] is not None else gens)


def resolve_row(
    fields: Fields,
) -> tuple[str, float, float, float, str] | None:
    """Return (kind, x, y, z, gen) for a merged loot spawn point, else None."""
    f, gens = fields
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
    drops = set(gens or ())
    drops.add(f.get("StashPrototypeSID", ""))
    drops -= {"", "Empty"}
    return ("D", x, y, z, ",".join(sorted(drops))) if drops else None


def build(gd: str) -> list[tuple[str, str, float, float, float, str]]:
    # Sources are read base first, then DLC game data. A block repeating a SID overrides only the
    # fields it sets (a partial block leaves the rest as it was), and a row is only judged once all
    # sources are merged, so a later DisableLoot or SpawnOnStart=false removes it.
    merged: dict[str, Fields] = {}
    for key, _attrs, lines in s2cfg.iter_top_blocks(
        s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    ):
        if s2cfg.HEX32_RE.match(key):
            merged[key] = merge_fields(merged.get(key), parse_fields(lines))
    rows = []
    for sid, fields in sorted(merged.items()):
        r = resolve_row(fields)
        if r is not None:
            rows.append((sid, *r))
    return rows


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
