"""Generate data/s2u_qitems.tsv and data/s2u_questitems.txt from ItemPrototypes, QuestNodePrototypes, and SpawnActorPrototypes."""
from __future__ import annotations

import argparse
import os
import re
import sys
from collections import defaultdict
from typing import Dict, List, Set, Tuple

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLAYER = "A" * 32
HEX32 = re.compile(r"^[0-9A-Fa-f]{32}$")
POS_SPAWN_TYPES = frozenset(("DeadBody", "ItemContainer"))
DEFAULT_BASEKIT = frozenset(("Gun_SkifGun_HG",))
EXCLUDED_DETECTORS = frozenset(("EchoE01",))


def _is_valid_guid(g: str) -> bool:
    if not g or len(g) != 32:
        return False
    u = g.upper()
    return u != PLAYER and bool(u.strip("0")) and bool(HEX32.match(u))


def _is_template(sid: str) -> bool:
    sl = sid.lower()
    return "template" in sl or "tamplate" in sl


def _is_equip_nonquest_name(sid: str) -> bool:
    return sid == "empty" or sid.startswith("Gun") or sid.endswith("_Armor")


def _walk(obj):
    if isinstance(obj, dict):
        yield obj
        for v in obj.values():
            if isinstance(v, dict):
                yield from _walk(v)


def _d1_esc(s: str) -> str:
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\r", "\\r").replace("\n", "\\n")


def _load_basekit(out_dir: str) -> Set[str]:
    bk = set(DEFAULT_BASEKIT)
    for cand in (os.path.join(out_dir, "s2u_basekit.txt"), os.path.join(ROOT, "data", "s2u_basekit.txt")):
        if os.path.isfile(cand):
            with open(cand, encoding="utf-8", errors="replace") as f:
                for ln in f:
                    s = ln.strip()
                    if s and not s.startswith("#"):
                        bk.add(s)
            break
    return bk


def build_qitems(gd: str, out_dir: str) -> Tuple[str, str, Dict[str, int]]:
    ip_paths = s2cfg.cfg_sources(gd, "ItemPrototypes")
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    sp_paths = s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    dp_paths = s2cfg.cfg_sources(gd, "DialogPrototypes")
    if not ip_paths or not qn_paths:
        raise FileNotFoundError(f"ItemPrototypes or QuestNodePrototypes not found under {gd}")

    basekit = _load_basekit(out_dir)

    # 1. Load ItemPrototypes (preserving block keys for refkey inheritance, indexing by SID)
    ip_nodes: Dict[str, Dict] = {}
    sid_of: Dict[str, str] = {}
    for k, attrs, lines in s2cfg.iter_top_blocks(ip_paths):
        d = s2cfg.parse_block(lines, attrs)
        d["__key__"] = k
        ip_nodes[k] = d
        sid_of[k] = d.get("SID", k) if isinstance(d.get("SID"), str) and d.get("SID") else k

    all_is_quest_true: Set[str] = set()
    questflag: Set[str] = set()
    iqp_only: Set[str] = set()
    gd_items: Set[str] = set()
    weapon_sids: Set[str] = set()
    all_item_sids: Set[str] = set()

    for k, d in ip_nodes.items():
        sid = sid_of[k]
        all_item_sids.add(sid)
        itype = s2cfg.resolve_get(ip_nodes, k, "Type")
        if isinstance(itype, str) and itype.endswith("::Weapon"):
            weapon_sids.add(sid)
        iqi = s2cfg.resolve_get(ip_nodes, k, "IsQuestItem")
        iqp = s2cfg.resolve_get(ip_nodes, k, "IsQuestItemPrototype")
        rk = (d.get("__attrs__") or {}).get("refkey", "")
        is_qi = isinstance(iqi, str) and iqi.lower() == "true"
        is_iqp = isinstance(iqp, str) and iqp.lower() == "true"
        if is_qi:
            all_is_quest_true.add(sid)
        if _is_template(sid):
            continue
        if is_qi:
            questflag.add(sid)
        elif is_iqp:
            iqp_only.add(sid)
        if rk == "GDItemTemplate":
            gd_items.add(sid)

    # 2. Stream QuestNodePrototypes
    switched: Set[str] = set()
    needed_counts: Dict[str, int] = defaultdict(int)
    item_adds: List[Tuple[str, str, str]] = []  # (node_sid, item_sid, target_guid)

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
            tgt = (d.get("TargetQuestGuid") or "").upper() if isinstance(d.get("TargetQuestGuid"), str) else ""
            if isinstance(isid, str) and isid:
                item_adds.append((k, isid, tgt))
        elif nt == "ItemRemove":
            d = s2cfg.parse_block(lines, attrs)
            isid = d.get("ItemSID", "")
            cnt_s = d.get("ItemsCount", "1")
            cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
            if isinstance(isid, str) and isid:
                if cnt > needed_counts[isid]:
                    needed_counts[isid] = cnt
        elif nt == "SwitchQuestItemState":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            if isinstance(s, str) and s and not _is_template(s):
                switched.add(s)
        elif nt == "OnPlayerGetItemEvent":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            cnt_s = d.get("ExpectedItemsCount", "1")
            cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
            if isinstance(s, str) and s:
                if cnt > needed_counts[s]:
                    needed_counts[s] = cnt
        elif nt in ("Condition", "If"):
            if any("ItemInInventory" in ln or "ItemInContainer" in ln for ln in lines):
                d = s2cfg.parse_block(lines, attrs)
                for sub in _walk(d):
                    ct = sub.get("ConditionType", "")
                    if not isinstance(ct, str):
                        continue
                    if ct.endswith("::ItemInInventory") or ct.endswith("::ItemInContainer"):
                        tc = (sub.get("TargetCharacter") or "").upper() if isinstance(sub.get("TargetCharacter"), str) else ""
                        if tc and tc != PLAYER:
                            continue
                        ips = sub.get("ItemPrototypeSID")
                        s = ips.get("VariableValue", "") if isinstance(ips, dict) else (ips if isinstance(ips, str) else "")
                        ic = sub.get("ItemsCount")
                        cnt_s = ic.get("VariableValue", "1") if isinstance(ic, dict) else (ic if isinstance(ic, str) else "1")
                        cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
                        if s and cnt > needed_counts[s]:
                            needed_counts[s] = cnt

    # 3. Also scan DialogPrototypes for GiveItem/GetItem/ItemInInventory counts & refs
    if dp_paths:
        for k, attrs, lines in s2cfg.iter_top_blocks(dp_paths):
            if not any("ItemInInventory" in ln or "GiveItem" in ln or "GetItem" in ln or "ShowItem" in ln for ln in lines):
                continue
            d = s2cfg.parse_block(lines, attrs)
            for sub in _walk(d):
                da = (sub.get("DialogAction") or "").split("::")[-1] if isinstance(sub.get("DialogAction"), str) else ""
                if da in ("GiveItem", "GetItem", "ShowItem"):
                    s = sub.get("ItemPrototypeSID") or sub.get("ItemSID") or ""
                    if isinstance(s, str) and s:
                        cnt_s = sub.get("ItemsCount") or sub.get("Count") or "1"
                        cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
                        if cnt > needed_counts[s]:
                            needed_counts[s] = cnt
                ct = sub.get("ConditionType", "")
                if isinstance(ct, str) and ct.endswith("::ItemInInventory"):
                    ips = sub.get("ItemPrototypeSID")
                    s = ips.get("VariableValue", "") if isinstance(ips, dict) else (ips if isinstance(ips, str) else "")
                    ic = sub.get("ItemsCount")
                    cnt_s = ic.get("VariableValue", "1") if isinstance(ic, dict) else (ic if isinstance(ic, str) else "1")
                    cnt = int(cnt_s) if isinstance(cnt_s, str) and cnt_s.isdigit() else 1
                    if s and cnt > needed_counts[s]:
                        needed_counts[s] = cnt

    # 4. Assemble guarded quest-item set S
    referenced = set(needed_counts.keys())
    sw_valid = {s for s in switched if s not in weapon_sids and not _is_template(s)}
    undef = {
        s for s in (referenced | sw_valid)
        if s not in all_item_sids and s.isascii() and not _is_template(s) and not _is_equip_nonquest_name(s)
    }
    byfile_used = (iqp_only & (referenced | sw_valid)) - gd_items

    raw_s = (questflag | byfile_used | sw_valid | gd_items | undef) - EXCLUDED_DETECTORS
    basekit_excluded = len(raw_s & basekit)
    s_set = raw_s - basekit

    s_counts: Dict[str, int] = {sid: max(1, needed_counts.get(sid, 1)) for sid in s_set}
    norm_set = sorted(undef & s_set)

    # 5. Skip nodes + placeholder targets for SpawnActorPrototypes lookup
    skip_nodes: Set[str] = set()
    add_player = 0
    target_sids: Dict[str, Set[str]] = defaultdict(set)
    for node_sid, isid, tgt in item_adds:
        if isid not in s_counts:
            continue
        skip_nodes.add(node_sid)
        if tgt == PLAYER:
            add_player += 1
        elif _is_valid_guid(tgt):
            target_sids[tgt].add(isid)

    # 6. Stream SpawnActorPrototypes ONLY for target_sids keys
    pos_rows: List[Tuple[int, int, int, str, str, str]] = []
    found_pos_guids: Set[str] = set()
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
            if st in POS_SPAWN_TYPES and px is not None and py is not None and pz is not None:
                found_pos_guids.add(ku)
                pos_rows.append((
                    int(round(px)),
                    int(round(py)),
                    int(round(pz)),
                    ku,
                    st,
                    ",".join(sorted(target_sids[ku])),
                ))
    pos_rows.sort(key=lambda r: r[3])

    add_target_unindexed = sum(
        1 for _, isid, tgt in item_adds
        if isid in s_counts and tgt != PLAYER and tgt not in found_pos_guids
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
    out: List[str] = ["k1\tk2\tk3\tt\tv"]
    for sid in sorted(s_counts):
        out.append(f"sS\ts{_d1_esc(sid)}\t\ti\t{s_counts[sid]}")
    for sid in norm_set:
        out.append(f"snorm\ts{_d1_esc(sid)}\t\ti\t1")
    for idx, (x, y, z, guid, st, sids_csv) in enumerate(pos_rows, 1):
        out.append(f"spos\ti{idx}\ti1\ti\t{x}")
        out.append(f"spos\ti{idx}\ti2\ti\t{y}")
        out.append(f"spos\ti{idx}\ti3\ti\t{z}")
        out.append(f"spos\ti{idx}\ti4\ts\t{guid}")
        out.append(f"spos\ti{idx}\ti5\ts\t{st}")
        out.append(f"spos\ti{idx}\ti6\ts\t{_d1_esc(sids_csv)}")
    for node_sid in sorted(skip_nodes):
        out.append(f"sskip\ts{_d1_esc(node_sid)}\t\ti\t1")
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
    ap = argparse.ArgumentParser(description="Generate s2u_qitems.tsv and s2u_questitems.txt from GameData.")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata(), help="Path to GameData (or root containing Stalker2/...)")
    ap.add_argument("--out", default=os.path.join(ROOT, "data"), help="Output directory")
    ap.add_argument("--check", action="store_true", help="Compare generated outputs against existing files without writing")
    args = ap.parse_args()

    tsv_content, txt_content, meta = build_qitems(args.gamedata, args.out)
    tsv_path = os.path.join(args.out, "s2u_qitems.tsv")
    txt_path = os.path.join(args.out, "s2u_questitems.txt")

    if args.check:
        ok = True
        for label, path, content in (("s2u_qitems.tsv", tsv_path, tsv_content), ("s2u_questitems.txt", txt_path, txt_content)):
            if not os.path.isfile(path):
                print(f"gen_qitems --check: MISSING {path}")
                ok = False
            else:
                with open(path, encoding="utf-8", newline="") as f:
                    if f.read() != content:
                        print(f"gen_qitems --check: DIFF vs {path}")
                        ok = False
        if ok:
            print(f"gen_qitems --check: OK ({meta['tsv_rows']} tsv rows, S={meta['S']}, skip={meta['skip']}, pos={meta['pos']}, txt={meta['questitems_txt']})")
            return 0
        return 1

    os.makedirs(args.out, exist_ok=True)
    with open(tsv_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(tsv_content)
    with open(txt_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt_content)
    print(
        f"gen_qitems: {meta['tsv_rows']} rows (S={meta['S']}, norm={meta['norm']}, pos={meta['pos']}, skip={meta['skip']}) -> {tsv_path}; "
        f"{meta['questitems_txt']} items -> {txt_path}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
