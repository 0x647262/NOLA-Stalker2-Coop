"""Generate data/s2u_b164.tsv (qi_npc_add + qr_npc) from QuestNodePrototypes + ItemPrototypes."""

from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QR_TYPES = frozenset(
    ("Despawn", "ToggleNPCHidden", "TeleportCharacter", "SetMeshGenerator")
)
EXCLUDED_QUEST_ITEMS = frozenset(("Gun_SkifGun_HG", "EchoE01"))


def build_tables(gd: str) -> tuple[list[str], list[tuple[str, str]]]:
    questflag, iqp_only, gd_items, weapon_sids, all_sids = s2cfg.load_quest_item_meta(
        gd
    )
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    if not qn_paths:
        raise FileNotFoundError(f"QuestNodePrototypes not found under {gd}")

    qr_map: dict[str, str] = {}
    npc_item_adds: list[tuple[str, str]] = []
    switched: set[str] = set()
    referenced: set[str] = set()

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
            if isinstance(tgt, str) and s2cfg.is_valid_npc_guid(tgt):
                qr_map[k] = tgt.upper()
        elif nt == "ItemAdd":
            d = s2cfg.parse_block(lines, attrs)
            tgt = d.get("TargetQuestGuid", "")
            isid = d.get("ItemSID", "")
            if (
                isinstance(tgt, str)
                and isinstance(isid, str)
                and isid
                and s2cfg.is_valid_npc_guid(tgt)
            ):
                npc_item_adds.append((k, isid))
        elif nt == "SwitchQuestItemState":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            if isinstance(s, str) and s and not s2cfg.is_template_sid(s):
                switched.add(s)
        elif nt == "OnPlayerGetItemEvent":
            d = s2cfg.parse_block(lines, attrs)
            s = d.get("ItemPrototypeSID", "")
            if isinstance(s, str) and s:
                referenced.add(s)
        elif nt in ("Condition", "If"):
            if any("ItemInInventory" in ln or "ItemInContainer" in ln for ln in lines):
                d = s2cfg.parse_block(lines, attrs)
                for sub in s2cfg.walk_dicts(d):
                    ct = sub.get("ConditionType", "")
                    if isinstance(ct, str) and (
                        ct.endswith("::ItemInInventory")
                        or ct.endswith("::ItemInContainer")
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
                        if s:
                            referenced.add(s)

    undef = {
        s
        for s in (referenced | switched)
        if s not in all_sids
        and not s2cfg.is_template_sid(s)
        and not s2cfg.is_equip_nonquest_name(s)
    }
    sw_valid = {
        s for s in switched if s not in weapon_sids and not s2cfg.is_template_sid(s)
    }
    quest_sids = (
        questflag | (iqp_only & (referenced | switched)) | sw_valid | gd_items | undef
    ) - EXCLUDED_QUEST_ITEMS

    qi_npc_add = sorted({node for node, isid in npc_item_adds if isid in quest_sids})
    qr_npc = sorted(qr_map.items(), key=lambda kv: kv[0])
    return qi_npc_add, qr_npc


def render_tsv(qi_npc_add: list[str], qr_npc: list[tuple[str, str]]) -> str:
    out: list[str] = [f"add\t{sid}\n" for sid in qi_npc_add]
    out.extend(f"rem\t{sid}\t{guid}\n" for sid, guid in qr_npc)
    return "".join(out)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_b164.tsv from GameData.")
    ap.add_argument(
        "--gamedata",
        default=s2cfg.default_gamedata(),
        help="Path to GameData (or root containing Stalker2/...)",
    )
    ap.add_argument(
        "--out",
        default=os.path.join(ROOT, "data", "s2u_b164.tsv"),
        help="Output file path or directory (defaults to data/s2u_b164.tsv)",
    )
    ap.add_argument(
        "--check",
        action="store_true",
        help="Compare generated output against existing file without writing",
    )
    args = ap.parse_args(argv)

    qi_npc_add, qr_npc = build_tables(args.gamedata)
    content = render_tsv(qi_npc_add, qr_npc)
    target = (
        args.out
        if args.out.lower().endswith(".tsv")
        else os.path.join(args.out, "s2u_b164.tsv")
    )

    rc = s2cfg.write_or_check(target, content, args.check)
    if rc:
        return rc
    if not args.check:
        print(f"gen_b164: {len(qi_npc_add)} add, {len(qr_npc)} rem -> {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
