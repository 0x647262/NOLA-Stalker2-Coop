"""Generate data/s2u_qitems.tsv and data/s2u_questitems.txt from ItemPrototypes, QuestNodePrototypes, and SpawnActorPrototypes."""

from __future__ import annotations

import argparse
import os
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
POS_SPAWN_TYPES = frozenset(("DeadBody", "ItemContainer"))
DEFAULT_BASEKIT = frozenset(("Gun_SkifGun_HG",))
EXCLUDED_DETECTORS = frozenset(("EchoE01",))


def _load_basekit(out_dir: str) -> set[str]:
    bk = set(DEFAULT_BASEKIT)
    for cand in (
        os.path.join(out_dir, "s2u_basekit.txt"),
        os.path.join(ROOT, "data", "s2u_basekit.txt"),
    ):
        if os.path.isfile(cand):
            with open(cand, encoding="utf-8", errors="replace") as f:
                for ln in f:
                    s = ln.strip()
                    if s and not s.startswith("#"):
                        bk.add(s)
            break
    return bk


def build_qitems(gd: str, out_dir: str) -> tuple[str, str, dict[str, int]]:
    ip_paths = s2cfg.cfg_sources(gd, "ItemPrototypes")
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    sp_paths = s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    dp_paths = s2cfg.cfg_sources(gd, "DialogPrototypes")
    if not ip_paths or not qn_paths:
        raise FileNotFoundError(
            f"ItemPrototypes or QuestNodePrototypes not found under {gd}"
        )

    basekit = _load_basekit(out_dir)

    # 1. Load ItemPrototypes metadata
    questflag, iqp_only, gd_items, weapon_sids, all_item_sids = (
        s2cfg.load_quest_item_meta(gd)
    )
    all_is_quest_true = questflag

    # 2. Stream QuestNodePrototypes
    switched: set[str] = set()
    needed_counts: dict[str, int] = defaultdict(int)
    item_adds: list[tuple[str, str, str]] = []  # (node_sid, item_sid, target_guid)

    for k, attrs, lines in s2cfg.iter_top_blocks(qn_paths):
        nt_raw = ""
        for ln in lines:
            if ln.startswith("NodeType"):
                nt_raw = ln.split("=", 1)[1].strip()
                break
        nt = nt_raw.split("::")[-1]

        if nt == "ItemAdd":
            d = s2cfg.parse_block(lines, attrs)
            isid = d.get("ItemSID", "")
            tgt = (
                (d.get("TargetQuestGuid") or "").upper()
                if isinstance(d.get("TargetQuestGuid"), str)
                else ""
            )
            if isinstance(isid, str) and isid:
                item_adds.append((k, isid, tgt))
        elif nt == "ItemRemove":
            d = s2cfg.parse_block(lines, attrs)
            isid = d.get("ItemSID", "")
            cnt_s = d.get("ItemsCount", "1")
            cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
            if isinstance(isid, str) and isid:
                needed_counts[isid] = max(needed_counts[isid], cnt)
        elif nt == "SwitchQuestItemState":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            if isinstance(s, str) and s and not s2cfg.is_template_sid(s):
                switched.add(s)
        elif nt == "OnPlayerGetItemEvent":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            cnt_s = d.get("ExpectedItemsCount", "1")
            cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
            if isinstance(s, str) and s:
                needed_counts[s] = max(needed_counts[s], cnt)
        elif nt in ("Condition", "If"):
            if any("ItemInInventory" in ln or "ItemInContainer" in ln for ln in lines):
                d = s2cfg.parse_block(lines, attrs)
                for sub in s2cfg.walk_dicts(d):
                    ct = sub.get("ConditionType", "")
                    if not isinstance(ct, str):
                        continue
                    if ct.endswith("::ItemInInventory") or ct.endswith(
                        "::ItemInContainer"
                    ):
                        tc = (
                            (sub.get("TargetCharacter") or "").upper()
                            if isinstance(sub.get("TargetCharacter"), str)
                            else ""
                        )
                        if tc and tc != s2cfg.PLAYER_GUID:
                            continue
                        ips = sub.get("ItemPrototypeSID")
                        s = (
                            ips.get("VariableValue", "")
                            if isinstance(ips, dict)
                            else (ips if isinstance(ips, str) else "")
                        )
                        ic = sub.get("ItemsCount")
                        cnt_s = (
                            ic.get("VariableValue", "1")
                            if isinstance(ic, dict)
                            else (ic if isinstance(ic, str) else "1")
                        )
                        cnt = (
                            int(cnt_s)
                            if isinstance(cnt_s, str) and cnt_s.isdigit()
                            else 1
                        )
                        if s and cnt > needed_counts[s]:
                            needed_counts[s] = cnt

    # 3. Also scan DialogPrototypes for GiveItem/GetItem/ItemInInventory counts & refs
    if dp_paths:
        for k, attrs, lines in s2cfg.iter_top_blocks(dp_paths):
            if not any(
                "ItemInInventory" in ln
                or "GiveItem" in ln
                or "GetItem" in ln
                or "ShowItem" in ln
                for ln in lines
            ):
                continue
            d = s2cfg.parse_block(lines, attrs)
            for sub in s2cfg.walk_dicts(d):
                da = (
                    (sub.get("DialogAction") or "").split("::")[-1]
                    if isinstance(sub.get("DialogAction"), str)
                    else ""
                )
                if da in ("GiveItem", "GetItem", "ShowItem"):
                    s = sub.get("ItemPrototypeSID") or sub.get("ItemSID") or ""
                    if isinstance(s, str) and s:
                        cnt_s = sub.get("ItemsCount") or sub.get("Count") or "1"
                        cnt = (
                            int(cnt_s)
                            if isinstance(cnt_s, str) and cnt_s.isdigit()
                            else 1
                        )
                        needed_counts[s] = max(needed_counts[s], cnt)
                ct = sub.get("ConditionType", "")
                if isinstance(ct, str) and ct.endswith("::ItemInInventory"):
                    ips = sub.get("ItemPrototypeSID")
                    s = (
                        ips.get("VariableValue", "")
                        if isinstance(ips, dict)
                        else (ips if isinstance(ips, str) else "")
                    )
                    ic = sub.get("ItemsCount")
                    cnt_s = (
                        ic.get("VariableValue", "1")
                        if isinstance(ic, dict)
                        else (ic if isinstance(ic, str) else "1")
                    )
                    cnt = (
                        int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
                    )
                    if s and cnt > needed_counts[s]:
                        needed_counts[s] = cnt

    # 4. Assemble guarded quest-item set S
    referenced = set(needed_counts.keys())
    sw_valid = {
        s for s in switched if s not in weapon_sids and not s2cfg.is_template_sid(s)
    }
    undef = {
        s
        for s in (referenced | sw_valid)
        if s not in all_item_sids
        and s.isascii()
        and not s2cfg.is_template_sid(s)
        and not s2cfg.is_equip_nonquest_name(s)
    }
    byfile_used = (iqp_only & (referenced | sw_valid)) - gd_items

    raw_s = (questflag | byfile_used | sw_valid | gd_items | undef) - EXCLUDED_DETECTORS
    basekit_excluded = len(raw_s & basekit)
    s_set = raw_s - basekit

    s_counts: dict[str, int] = {sid: max(1, needed_counts.get(sid, 1)) for sid in s_set}
    norm_set = sorted(undef & s_set)

    # 5. Skip nodes + placeholder targets for SpawnActorPrototypes lookup
    skip_nodes: set[str] = set()
    add_player = 0
    target_sids: dict[str, set[str]] = defaultdict(set)
    for node_sid, isid, tgt in item_adds:
        if isid not in s_counts:
            continue
        skip_nodes.add(node_sid)
        if tgt == s2cfg.PLAYER_GUID:
            add_player += 1
        elif s2cfg.is_valid_npc_guid(tgt):
            target_sids[tgt].add(isid)

    # 6. Stream SpawnActorPrototypes ONLY for target_sids keys
    pos_rows: list[tuple[int, int, int, str, str, str]] = []
    found_pos_guids: set[str] = set()
    if sp_paths and target_sids:
        wanted = set(target_sids.keys())
        for k, attrs, lines in s2cfg.iter_top_blocks(sp_paths):
            ku = k.upper()
            if ku not in wanted:
                continue
            st = ""
            px = py = pz = None
            for ln in lines:
                if ln.startswith("SpawnType"):
                    st = ln.split("=", 1)[1].strip().split("::")[-1]
                elif ln.startswith("PositionX"):
                    try:
                        px = float(ln.split("=", 1)[1].strip())
                    except ValueError:
                        pass
                elif ln.startswith("PositionY"):
                    try:
                        py = float(ln.split("=", 1)[1].strip())
                    except ValueError:
                        pass
                elif ln.startswith("PositionZ"):
                    try:
                        pz = float(ln.split("=", 1)[1].strip())
                    except ValueError:
                        pass
            if (
                st in POS_SPAWN_TYPES
                and px is not None
                and py is not None
                and pz is not None
            ):
                found_pos_guids.add(ku)
                pos_rows.append(
                    (
                        int(round(px)),
                        int(round(py)),
                        int(round(pz)),
                        ku,
                        st,
                        ",".join(sorted(target_sids[ku])),
                    )
                )
    pos_rows.sort(key=lambda r: r[3])

    add_target_unindexed = sum(
        1
        for _, isid, tgt in item_adds
        if isid in s_counts and tgt != s2cfg.PLAYER_GUID and tgt not in found_pos_guids
    )
    needed_not_guarded = len(referenced - s_set)

    stats = {
        "add_player": add_player,
        "add_target_unindexed": add_target_unindexed,
        "basekit_excluded": basekit_excluded,
        "byfile": len(byfile_used),
        "gd": len(gd_items),
        "guarded": len(s_counts),
        "needed_not_guarded": needed_not_guarded,
        "pos": len(pos_rows),
        "questflag": len(questflag - EXCLUDED_DETECTORS),
        "skip": len(skip_nodes),
        "switched": len(sw_valid),
        "undef": len(norm_set),
    }

    # 7. Render s2u_qitems.tsv in exact D1 long form (sorted by key path: S, norm, pos, skip, stats, v)
    out: list[str] = ["k1\tk2\tk3\tt\tv"]
    for sid in sorted(s_counts):
        out.append(f"sS\ts{s2cfg.d1_esc(sid)}\t\ti\t{s_counts[sid]}")
    for sid in norm_set:
        out.append(f"snorm\ts{s2cfg.d1_esc(sid)}\t\ti\t1")
    for idx, (x, y, z, guid, st, sids_csv) in enumerate(pos_rows, 1):
        out.append(f"spos\ti{idx}\ti1\ti\t{x}")
        out.append(f"spos\ti{idx}\ti2\ti\t{y}")
        out.append(f"spos\ti{idx}\ti3\ti\t{z}")
        out.append(f"spos\ti{idx}\ti4\ts\t{guid}")
        out.append(f"spos\ti{idx}\ti5\ts\t{st}")
        out.append(f"spos\ti{idx}\ti6\ts\t{s2cfg.d1_esc(sids_csv)}")
    for node_sid in sorted(skip_nodes):
        out.append(f"sskip\ts{s2cfg.d1_esc(node_sid)}\t\ti\t1")
    for mk in sorted(stats):
        out.append(f"sstats\ts{mk}\t\ti\t{stats[mk]}")
    out.append("sv\t\t\ti\t1")

    tsv_content = "\n".join(out) + "\n"
    txt_content = "\n".join(sorted(all_is_quest_true)) + "\n"
    meta = {
        "tsv_rows": len(out) - 1,
        "S": len(s_counts),
        "norm": len(norm_set),
        "pos": len(pos_rows),
        "skip": len(skip_nodes),
        "questitems_txt": len(all_is_quest_true),
    }
    return tsv_content, txt_content, meta


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Generate s2u_qitems.tsv and s2u_questitems.txt from GameData."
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
        help="Compare generated outputs against existing files without writing",
    )
    args = ap.parse_args()

    tsv_content, txt_content, meta = build_qitems(args.gamedata, args.out)
    tsv_path = os.path.join(args.out, "s2u_qitems.tsv")
    txt_path = os.path.join(args.out, "s2u_questitems.txt")

    bad = 0
    for path, content in ((tsv_path, tsv_content), (txt_path, txt_content)):
        if s2cfg.write_or_check(path, content, args.check):
            bad += 1
    if bad:
        return 1
    if not args.check:
        print(
            f"gen_qitems: {meta['tsv_rows']} rows (S={meta['S']}, norm={meta['norm']}, pos={meta['pos']}, skip={meta['skip']}) -> {tsv_path}; "
            f"{meta['questitems_txt']} items -> {txt_path}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
