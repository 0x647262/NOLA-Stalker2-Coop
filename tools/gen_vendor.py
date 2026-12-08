"""Generate data/s2u_vendor.tsv (srows only), src/s2n_vend.inc, and data/s2u_trade.tsv from GameData."""
from __future__ import annotations

import argparse
import os
import sys
from typing import Dict, List, Set, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import s2cfg


def _count_ig_items(ig: dict, ig_sid: str, seen: Set[str]) -> Set[str]:
    if not ig_sid or ig_sid in seen or ig_sid not in ig:
        return set()
    seen.add(ig_sid)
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
                out.add(isid)
            if sub:
                out |= _count_ig_items(ig, sub, seen)
    return out


def build(gd: str) -> Tuple[List[Tuple[int, int, int, str, str]], List[Tuple[str, str, str, str, str, str, str, int]]]:
    objs = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "ObjPrototypes"))
    trades = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "TradePrototypes"))
    dcp = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "DialogChainPrototypes"))
    ig = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "ItemGeneratorPrototypes"))

    trade_counts: Dict[str, int] = {}
    for tk in trades:
        if tk.startswith("[") or tk in ("NoTrade", "BaseTraderNPC_Template"):
            continue
        tm = s2cfg.resolve_merged(trades, tk)
        items_set: Set[str] = set()
        for tg in s2cfg.list_values(tm.get("TradeGenerators")):
            if isinstance(tg, dict):
                items_set |= _count_ig_items(ig, tg.get("ItemGeneratorPrototypeSID", ""), set())
        trade_counts[tk] = len(items_set)

    # Scan DialogPrototypes for vendor dialog actions bound to an NPC DialogMemberIndex (>= 0)
    chain_idx_acts: Dict[Tuple[str, str], Set[str]] = {}
    for key, _attrs, lines in s2cfg.iter_top_blocks(s2cfg.cfg_sources(gd, "DialogPrototypes")):
        if key.startswith("QA_"):
            continue
        chain = ""
        idx = ""
        acts: Set[str] = set()
        for ln in lines:
            if ln.startswith("DialogChainPrototypeSID ="):
                chain = ln.split("=", 1)[1].strip()
            elif ln.startswith("DialogMemberIndex ="):
                idx = ln.split("=", 1)[1].strip()
            elif "EDialogAction::OpenUpgradeMenu" in ln:
                acts.add("technician")
            elif "EDialogAction::Heal" in ln:
                acts.add("medic")
            elif "EDialogAction::OpenTradeMenu" in ln:
                acts.add("trader")
        if chain and acts and idx != "-1":
            chain_idx_acts.setdefault((chain, idx or "0"), set()).update(acts)

    member_actions: Dict[str, Set[str]] = {}
    for (chain, idx), acts in chain_idx_acts.items():
        if chain not in dcp:
            continue
        dm = dcp[chain].get("DialogMembers")
        if not isinstance(dm, dict):
            continue
        entry = dm.get(f"[{idx}]")
        if isinstance(entry, dict):
            mn = entry.get("DialogMemberName", "").strip().lower()
            if mn:
                member_actions.setdefault(mn, set()).update(acts)
                if mn.endswith("_0"):
                    member_actions.setdefault(mn[:-2], set()).update(acts)

    obj_kind: Dict[str, str] = {}
    trade_objs: Dict[str, str] = {}
    for k in objs:
        if k.startswith("[") or "Template" in k:
            continue
        tp = s2cfg.resolve_get(objs, k, "TradePrototypeSID", default="")
        if tp and tp in trade_counts and not tp.startswith("GeneralNPC_TradePrototype"):
            if not (tp == "BasicTrader" and k.endswith("Boss")):
                trade_objs[k] = tp

        if s2cfg.resolve_get(objs, k, "AgentType", default="") != "EAgentType::Human":
            continue
        nt = s2cfg.resolve_get(objs, k, "NPCType", default="")
        npc_sid = s2cfg.resolve_get(objs, k, "NPCPrototypeSID", default="")
        acts = set()
        if npc_sid:
            acts |= member_actions.get(npc_sid.lower(), set())
        acts |= member_actions.get(k.lower(), set())

        kind = None
        if nt == "ENPCType::Technician" or "technician" in acts or (tp and "Technician" in tp) or "technician" in k.lower():
            kind = "technician"
        elif "medic" in acts or (tp and "Medic" in tp):
            kind = "medic"
        elif tp and "Bartender" in tp:
            kind = "bartender"
        elif nt == "ENPCType::Trader" or "trader" in acts or (tp and tp in trade_counts and tp != "BasicTrader" and not tp.startswith("GeneralNPC_TradePrototype")):
            kind = "trader"
        if kind:
            obj_kind[k] = kind

    vendor_rows: List[Tuple[int, int, int, str, str]] = []
    trade_rows: List[Tuple[str, str, str, str, str, str, str, int]] = []

    for key, _attrs, lines in s2cfg.iter_top_blocks(s2cfg.cfg_sources(gd, "SpawnActorPrototypes")):
        psid = stype = px = py = pz = level = ""
        for ln in lines:
            if ln.startswith("SpawnedPrototypeSID ="):
                psid = ln.split("=", 1)[1].strip()
            elif ln.startswith("SpawnType ="):
                stype = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionX ="):
                px = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionY ="):
                py = ln.split("=", 1)[1].strip()
            elif ln.startswith("PositionZ ="):
                pz = ln.split("=", 1)[1].strip()
            elif ln.startswith("LevelName ="):
                level = ln.split("=", 1)[1].strip()

        if psid in trade_objs and level.startswith("WorldMap_WP"):
            tp = trade_objs[psid]
            trade_rows.append((key, stype.replace("ESpawnType::", ""), psid, px, py, pz, tp, trade_counts[tp]))

        if psid in obj_kind and stype in ("ESpawnType::Obj", "ESpawnType::DeadBody"):
            if level and not level.startswith("WorldMap_WP"):
                continue
            try:
                x, y, z = round(float(px)), round(float(py)), round(float(pz))
            except ValueError:
                continue
            if not level and (x < 50000 or y < 50000):
                continue
            vendor_rows.append((x, y, z, obj_kind[psid], psid))

    vendor_rows.sort(key=lambda r: (r[3], r[4], r[0], r[1], r[2]))
    trade_rows.sort(key=lambda r: r[0])
    return vendor_rows, trade_rows


def render_vendor_tsv(rows: List[Tuple[int, int, int, str, str]]) -> str:
    lines = ["k1\tk2\tk3\tt\tv", f"sn\t\t\ti\t{len(rows)}"]
    for i, (x, y, z, kind, sid) in enumerate(rows, 1):
        lines.append(f"srows\ti{i}\ti1\ti\t{x}")
        lines.append(f"srows\ti{i}\ti2\ti\t{y}")
        lines.append(f"srows\ti{i}\ti3\ti\t{z}")
        lines.append(f"srows\ti{i}\ti4\ts\t{kind}")
        lines.append(f"srows\ti{i}\ti5\ts\t{sid}")
    return "\n".join(lines) + "\n"


def render_vendor_inc(rows: List[Tuple[int, int, int, str, str]]) -> str:
    return "".join(f'{{{x}, {y}, {z}, "{kind}", "{sid}"}},\n' for x, y, z, kind, sid in rows)


def render_trade_tsv(rows: List[Tuple[str, str, str, str, str, str, str, int]]) -> str:
    return "".join(f"{g}\t{st}\t{ps}\t{px}\t{py}\t{pz}\t{tp}\t{cnt}\n" for g, st, ps, px, py, pz, tp, cnt in rows)


def main(argv=None) -> int:
    default_out = os.path.join(ROOT, "data")
    ap = argparse.ArgumentParser(description="Generate s2u_vendor.tsv, s2n_vend.inc, and s2u_trade.tsv from GameData")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata())
    ap.add_argument("--out", default=default_out)
    ap.add_argument("--inc-out", default=None, help="Output path for s2n_vend.inc (defaults to src/s2n_vend.inc when --out is repo data/, else <out>/s2n_vend.inc)")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    vendor_rows, trade_rows = build(args.gamedata)
    inc_path = args.inc_out
    if inc_path is None:
        if os.path.abspath(args.out) == os.path.abspath(default_out):
            inc_path = os.path.join(ROOT, "src", "s2n_vend.inc")
        else:
            inc_path = os.path.join(args.out, "s2n_vend.inc")

    outputs = [
        (os.path.join(args.out, "s2u_vendor.tsv"), "s2u_vendor.tsv", render_vendor_tsv(vendor_rows), len(vendor_rows) * 5 + 1),
        (inc_path, "s2n_vend.inc", render_vendor_inc(vendor_rows), len(vendor_rows)),
        (os.path.join(args.out, "s2u_trade.tsv"), "s2u_trade.tsv", render_trade_tsv(trade_rows), len(trade_rows)),
    ]

    bad = 0
    for path, label, txt, nrows in outputs:
        if args.check:
            cur = open(path, encoding="utf-8", newline="").read() if os.path.exists(path) else ""
            if cur != txt:
                bad += 1
                print(f"DIFF {label} ({nrows} rows)")
            else:
                print(f"OK {label} ({nrows} rows)")
        else:
            os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(txt)
            print(f"wrote {path} ({nrows} rows)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
