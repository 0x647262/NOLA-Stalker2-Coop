"""Generate full data/s2u_triggers.tsv (base Trigger nodes + _CondTrigger + _CondDist) from QuestNodePrototypes + SpawnActorPrototypes."""

from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLAYER = s2cfg.PLAYER_GUID
HEX32 = s2cfg.HEX32_RE
CT_SUFFIX = "_CondTrigger"
CD_SUFFIX = "_CondDist"
HUB_AUTODOOR_QUESTS = frozenset(
    (
        "Skadovsk_Radio",
        "Shevchenko_Radio",
        "NoonBase_Radio",
        "RookieVillage_DoorOpener",
    )
)
HUB_AUTODOOR_NODES = frozenset(
    (
        "NoonBase_Hub_Trigger_Player_29408",
        "NoonBase_Hub_Trigger_Player_1",
    )
)


def _is_hub_autodoor(node_sid: str, qsid: str) -> bool:
    return qsid in HUB_AUTODOOR_QUESTS or node_sid in HUB_AUTODOOR_NODES


def _valid_guid(g: str) -> bool:
    return len(g) == 32 and bool(g.strip("0")) and bool(HEX32.match(g))


def _num1(x: float) -> str:
    return f"{x:.1f}"


def build_triggers(gd: str) -> tuple[list[str], dict[str, int]]:
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    sp_paths = s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    if not qn_paths or not sp_paths:
        raise FileNotFoundError(
            f"QuestNodePrototypes or SpawnActorPrototypes not found under {gd}"
        )

    base_nodes: dict[str, tuple[str, str]] = {}  # node_sid -> (quest_sid, trigger_guid)
    cond_trigs: dict[str, tuple[str, str]] = {}  # trigger_guid -> (node_sid, quest_sid)
    cond_dists: dict[
        str, tuple[str, float, float, float, float]
    ] = {}  # node_sid -> (quest_sid, x, y, z, r)
    needed_guids: set[str] = set()

    for k, _attrs, lines in s2cfg.iter_top_blocks(qn_paths):
        nt = ""
        qsid = ""
        tguid = ""
        target = ""
        ev = ""
        ta = ""
        armed = False
        ncond = 0
        ndist = 0
        dp: dict[str, str] = {}

        for ln in lines:
            if "=" not in ln:
                continue
            fk, fv = ln.split("=", 1)
            fk = fk.strip()
            fv = s2cfg.strip_comment(fv)
            if fk == "NodeType" and not nt:
                nt = fv.split("::")[-1]
            elif fk == "QuestSID" and not qsid:
                qsid = fv
            elif fk == "TriggerQuestGuid" and not tguid:
                tguid = fv.upper()
            elif fk == "TargetQuestGuid" and not target:
                target = fv.upper()
            elif fk == "EventType" and not ev:
                ev = fv.split("::")[-1]
            elif fk == "TriggerAction" and not ta:
                ta = fv
            elif fk == "ConditionType":
                ncond += 1
                if fv.endswith("::DistanceToPoint"):
                    ndist += 1
                if fv == "EQuestConditionType::Trigger":
                    armed = True
            elif fk == "Trigger" and armed:
                armed = False
                g = fv.upper()
                if (
                    not _is_hub_autodoor(k, qsid)
                    and _valid_guid(g)
                    and g not in cond_trigs
                ):
                    cond_trigs[g] = (k, qsid)
                    needed_guids.add(g)
            elif fk == "ConditionComparance" or fk == "ConditionCheckType":
                dp[fk] = fv.split("::")[-1]
            elif fk in ("TargetCharacter", "NumericValue", "X", "Y", "Z"):
                dp.setdefault(fk, fv)

        if (
            nt == "Trigger"
            and target == PLAYER
            and _valid_guid(tguid)
            and ev != "OnTriggerExit"
            and ta != "1"
            and not _is_hub_autodoor(k, qsid)
        ):
            base_nodes[k] = (qsid, tguid)
            needed_guids.add(tguid)

        if nt == "Condition" and ncond == 1 and ndist == 1:
            try:
                if (
                    dp.get("TargetCharacter", "").upper() == PLAYER
                    and dp.get("ConditionComparance") in ("Less", "LessOrEqual")
                    and dp.get("ConditionCheckType", "And") == "And"
                ):
                    x = float(dp["X"])
                    y = float(dp["Y"])
                    z = float(dp["Z"])
                    r = float(dp["NumericValue"])
                    if not (x == 0.0 and y == 0.0 and z == 0.0) and qsid:
                        cond_dists[k] = (qsid, x, y, z, r)
            except (KeyError, ValueError):
                pass

    # Stream SpawnActorPrototypes ONLY for needed trigger GUIDs
    sp_geom: dict[str, tuple[list[str], list[float], str, str]] = {}
    for k, _attrs, lines in s2cfg.iter_top_blocks(sp_paths):
        ku = k.upper()
        if ku not in needed_guids:
            continue
        p: dict[str, str] = {}
        for ln in lines:
            if "=" not in ln:
                continue
            fk, fv = ln.split("=", 1)
            fk = fk.strip()
            if fk not in p:
                p[fk] = s2cfg.strip_comment(fv)
        if p.get("SpawnType") != "ESpawnType::Trigger":
            continue
        try:
            keys = (
                "PositionX",
                "PositionY",
                "PositionZ",
                "RotatorAngleYaw",
                "ScaleX",
                "ScaleY",
                "ScaleZ",
            )
            raw_vals = [p[fk] for fk in keys]
            flt_vals = [float(v) for v in raw_vals]
        except (KeyError, ValueError):
            continue
        shape = p.get("TriggerShape", "ETriggerShape::Box").split("::")[-1]
        level = p.get("LevelName", "")
        sp_geom[ku] = (raw_vals, flt_vals, shape, level)

    rows: list[str] = []

    # 1. Base Trigger nodes (WorldMap_WP triggers only)
    n_base = 0
    for sid in sorted(base_nodes, key=lambda s: (base_nodes[s][0], s)):
        qsid, g = base_nodes[sid]
        gm = sp_geom.get(g)
        if not gm:
            continue
        raw_vals, _flt_vals, shape, level = gm
        if not level.startswith("WorldMap_WP"):
            continue
        rows.append("\t".join([sid, qsid, *raw_vals, shape, g]))
        n_base += 1

    # 2. _CondTrigger rows (all trigger conditions with valid Trigger geometry)
    n_ct = 0
    used: dict[str, int] = {}
    for g in sorted(cond_trigs, key=lambda x: (cond_trigs[x][1], cond_trigs[x][0], x)):
        gm = sp_geom.get(g)
        if not gm:
            continue
        _raw_vals, v, shape, _level = gm
        node, quest = cond_trigs[g]
        used[node] = used.get(node, 0) + 1
        name = node + CT_SUFFIX + ("" if used[node] == 1 else f"_{used[node]}")
        rows.append(
            "\t".join(
                [
                    name,
                    quest,
                    _num1(v[0]),
                    _num1(v[1]),
                    _num1(v[2]),
                    _num1(v[3]),
                    _num1(v[4]),
                    _num1(v[5]),
                    _num1(v[6]),
                    shape,
                    g,
                ]
            )
        )
        n_ct += 1

    # 3. _CondDist rows
    n_cd = 0
    for sid in sorted(cond_dists):
        qsid, x, y, z, r = cond_dists[sid]
        rows.append(
            "\t".join(
                [
                    sid + CD_SUFFIX,
                    qsid,
                    _num1(x),
                    _num1(y),
                    _num1(z),
                    "0.0",
                    _num1(r),
                    _num1(r),
                    _num1(r),
                    "Dist",
                ]
            )
        )
        n_cd += 1

    meta = {"total": len(rows), "base": n_base, "cond_trigger": n_ct, "cond_dist": n_cd}
    return rows, meta


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Generate full s2u_triggers.tsv from GameData."
    )
    ap.add_argument(
        "--gamedata",
        default=s2cfg.default_gamedata(),
        help="Path to GameData (or root containing Stalker2/...)",
    )
    ap.add_argument(
        "--out", default=os.path.join(ROOT, "data"), help="Output directory"
    )
    ap.add_argument(
        "--check",
        action="store_true",
        help="Compare generated output against existing file without writing",
    )
    args = ap.parse_args()

    rows, meta = build_triggers(args.gamedata)
    content = "\n".join(rows) + "\n"
    target = os.path.join(args.out, "s2u_triggers.tsv")

    rc = s2cfg.write_or_check(target, content, args.check)
    if rc:
        return rc
    if not args.check:
        print(
            f"gen_triggers: {meta['total']} rows ({meta['base']} base, {meta['cond_trigger']} _CondTrigger, {meta['cond_dist']} _CondDist) -> {target}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
