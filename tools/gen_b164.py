"""Generate src/s2n_b164_tab.inc (kQiNpcAdd[] + kQrNpc[]) from QuestNodePrototypes + ItemPrototypes."""
from __future__ import annotations

import argparse
import os
import re
import sys
from typing import Dict, List, Set, Tuple

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLAYER = "A" * 32
HEX32 = re.compile(r"^[0-9A-Fa-f]{32}$")
QR_TYPES = frozenset(("Despawn", "ToggleNPCHidden", "TeleportCharacter", "SetMeshGenerator"))
EXCLUDED_QUEST_ITEMS = frozenset(("Gun_SkifGun_HG", "EchoE01"))


def _is_valid_npc_guid(g: str) -> bool:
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


def _c_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"')


def load_quest_item_meta(gd: str) -> Tuple[Set[str], Set[str], Set[str], Set[str], Set[str]]:
    """Return (questflag, iqp_only, gd_items, weapon_sids, all_item_sids) from ItemPrototypes."""
    ip_paths = s2cfg.cfg_sources(gd, "ItemPrototypes")
    nodes: Dict[str, Dict] = {}
    sid_of: Dict[str, str] = {}
    for k, attrs, lines in s2cfg.iter_top_blocks(ip_paths):
        d = s2cfg.parse_block(lines, attrs)
        d["__key__"] = k
        nodes[k] = d
        sid_of[k] = d.get("SID", k) if isinstance(d.get("SID"), str) and d.get("SID") else k

    questflag: Set[str] = set()
    iqp_only: Set[str] = set()
    gd_items: Set[str] = set()
    weapon_sids: Set[str] = set()
    all_sids: Set[str] = set()

    for k, d in nodes.items():
        sid = sid_of[k]
        all_sids.add(sid)
        itype = s2cfg.resolve_get(nodes, k, "Type")
        if isinstance(itype, str) and itype.endswith("::Weapon"):
            weapon_sids.add(sid)
        if _is_template(sid):
            continue
        iqi = s2cfg.resolve_get(nodes, k, "IsQuestItem")
        iqp = s2cfg.resolve_get(nodes, k, "IsQuestItemPrototype")
        rk = (d.get("__attrs__") or {}).get("refkey", "")
        if isinstance(iqi, str) and iqi.lower() == "true":
            questflag.add(sid)
        elif isinstance(iqp, str) and iqp.lower() == "true":
            iqp_only.add(sid)
        if rk == "GDItemTemplate":
            gd_items.add(sid)

    return questflag, iqp_only, gd_items, weapon_sids, all_sids


def build_tables(gd: str) -> Tuple[List[str], List[Tuple[str, str]]]:
    questflag, iqp_only, gd_items, weapon_sids, all_sids = load_quest_item_meta(gd)
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    if not qn_paths:
        raise FileNotFoundError(f"QuestNodePrototypes not found under {gd}")

    qr_map: Dict[str, str] = {}
    npc_item_adds: List[Tuple[str, str]] = []
    switched: Set[str] = set()
    referenced: Set[str] = set()

    for k, attrs, lines in s2cfg.iter_top_blocks(qn_paths):
        # Fast pre-filter before full dict parse
        nt_raw = ""
        for ln in lines:
            if ln.startswith("NodeType"):
                nt_raw = ln.split("=", 1)[1].strip()
                break
        nt = nt_raw.split("::")[-1]
        if nt in QR_TYPES:
            d = s2cfg.parse_block(lines, attrs)
            tgt = d.get("TargetQuestGuid", "")
            if isinstance(tgt, str) and _is_valid_npc_guid(tgt):
                qr_map[k] = tgt.upper()
        elif nt == "ItemAdd":
            d = s2cfg.parse_block(lines, attrs)
            tgt = d.get("TargetQuestGuid", "")
            isid = d.get("ItemSID", "")
            if isinstance(tgt, str) and isinstance(isid, str) and isid and _is_valid_npc_guid(tgt):
                npc_item_adds.append((k, isid))
        elif nt == "SwitchQuestItemState":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            if isinstance(s, str) and s and not _is_template(s):
                switched.add(s)
        elif nt == "OnPlayerGetItemEvent":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            if isinstance(s, str) and s:
                referenced.add(s)
        elif nt in ("Condition", "If"):
            if any("ItemInInventory" in ln or "ItemInContainer" in ln for ln in lines):
                d = s2cfg.parse_block(lines, attrs)
                for sub in _walk(d):
                    ct = sub.get("ConditionType", "")
                    if isinstance(ct, str) and (ct.endswith("::ItemInInventory") or ct.endswith("::ItemInContainer")):
                        tc = (sub.get("TargetCharacter") or "").upper() if isinstance(sub.get("TargetCharacter"), str) else ""
                        if tc and tc != PLAYER:
                            continue
                        ips = sub.get("ItemPrototypeSID")
                        s = ips.get("VariableValue", "") if isinstance(ips, dict) else (ips if isinstance(ips, str) else "")
                        if s:
                            referenced.add(s)

    undef = {
        s for s in (referenced | switched)
        if s not in all_sids and not _is_template(s) and not _is_equip_nonquest_name(s)
    }
    sw_valid = {s for s in switched if s not in weapon_sids and not _is_template(s)}
    quest_sids = (questflag | (iqp_only & (referenced | switched)) | sw_valid | gd_items | undef) - EXCLUDED_QUEST_ITEMS

    qi_npc_add = sorted({node for node, isid in npc_item_adds if isid in quest_sids})
    qr_npc = sorted(qr_map.items(), key=lambda kv: kv[0])
    return qi_npc_add, qr_npc


def render_inc(qi_npc_add: List[str], qr_npc: List[Tuple[str, str]]) -> str:
    out: List[str] = ["static const char* const kQiNpcAdd[] = {"]
    for sid in qi_npc_add:
        out.append(f'    "{_c_escape(sid)}",')
    out.append("    nullptr};")
    out.append("struct QrRow { const char* sid; const char* guid; };")
    out.append("static const QrRow kQrNpc[] = {")
    for sid, guid in qr_npc:
        out.append(f'    {{"{_c_escape(sid)}", "{guid}"}},')
    out.append("    {nullptr, nullptr}};")
    return "\n".join(out) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate s2n_b164_tab.inc from GameData.")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata(), help="Path to GameData (or root containing Stalker2/...)")
    ap.add_argument("--out", default=os.path.join(ROOT, "src"), help="Output directory")
    ap.add_argument("--check", action="store_true", help="Compare generated output against existing file without writing")
    args = ap.parse_args()

    qi_npc_add, qr_npc = build_tables(args.gamedata)
    content = render_inc(qi_npc_add, qr_npc)
    target = os.path.join(args.out, "s2n_b164_tab.inc")

    if args.check:
        if not os.path.isfile(target):
            print(f"gen_b164 --check: MISSING {target}")
            return 1
        with open(target, encoding="utf-8", newline="") as f:
            cur = f.read()
        if cur == content:
            print(f"gen_b164 --check: OK ({len(qi_npc_add)} kQiNpcAdd, {len(qr_npc)} kQrNpc)")
            return 0
        print(f"gen_b164 --check: DIFF vs {target} (generated {len(qi_npc_add)} kQiNpcAdd, {len(qr_npc)} kQrNpc)")
        return 1

    os.makedirs(args.out, exist_ok=True)
    with open(target, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)
    print(f"gen_b164: {len(qi_npc_add)} kQiNpcAdd, {len(qr_npc)} kQrNpc -> {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
