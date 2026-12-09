"""Generate data/s2u_choice.tsv (active fields consumed by src/s2m_lock.cpp:255-334) from QuestNodePrototypes + DialogPrototypes + SpawnActorPrototypes."""

from __future__ import annotations

import argparse
import os
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VERSION = "b91choice-1"


def _load_mutant_protos(gd: str) -> set[str]:
    op_paths = s2cfg.cfg_sources(gd, "ObjPrototypes")
    if not op_paths:
        return set()
    op = s2cfg.load_cfg(op_paths)
    mutants: set[str] = set()
    for k in op:
        at = s2cfg.resolve_get(op, k, "AgentType")
        if isinstance(at, str) and at and at != "EAgentType::Human":
            mutants.add(k)
    return mutants


def _load_dialog_bridges(gd: str) -> set[str]:
    dp_paths = s2cfg.cfg_sources(gd, "DialogPrototypes")
    refs: set[str] = set()
    for _k, _attrs, lines in s2cfg.iter_top_blocks(dp_paths):
        for ln in lines:
            if "LinkedNodePrototypeSID" in ln and "=" in ln:
                fk, fv = ln.split("=", 1)
                if fk.strip() == "LinkedNodePrototypeSID":
                    v = s2cfg.strip_comment(fv)
                    if v:
                        refs.add(v)
    return refs


def build_choice(gd: str) -> tuple[str, dict[str, int]]:
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    sp_paths = s2cfg.cfg_sources(gd, "SpawnActorPrototypes")
    if not qn_paths or not sp_paths:
        raise FileNotFoundError(
            f"QuestNodePrototypes or SpawnActorPrototypes not found under {gd}"
        )

    mutant_protos = _load_mutant_protos(gd)
    dlg_bridges = _load_dialog_bridges(gd)

    # 1. Stream QuestNodePrototypes to build quest graph + candidate sources
    nodes: dict[
        str, tuple[str, str, str]
    ] = {}  # sid -> (NodeType, QuestSID, JournalAction)
    out_edges: dict[str, list[tuple[str, bool]]] = defaultdict(list)
    bridge_listeners: dict[str, list[str]] = defaultdict(list)

    npc_events: list[tuple[str, str]] = []  # (node_sid, target_guid)
    use_events: list[tuple[str, str]] = []  # (node_sid, sender_or_interact_guid)
    trig_events: list[tuple[str, str]] = []  # (node_sid, trigger_guid)

    for k, attrs, lines in s2cfg.iter_top_blocks(qn_paths):
        d = s2cfg.parse_block(lines, attrs)
        nt = (
            (d.get("NodeType") or "").split("::")[-1]
            if isinstance(d.get("NodeType"), str)
            else ""
        )
        qsid = d.get("QuestSID", "") if isinstance(d.get("QuestSID"), str) else ""
        jact = (
            (d.get("JournalAction") or "").split("::")[-1]
            if isinstance(d.get("JournalAction"), str)
            else ""
        )
        linked = (
            d.get("LinkedNodePrototypeSID", "")
            if isinstance(d.get("LinkedNodePrototypeSID"), str)
            else ""
        )

        nodes[k] = (nt, qsid, jact)
        if nt == "BridgeEvent" and linked:
            bridge_listeners[linked].append(k)

        launchers = d.get("Launchers")
        if isinstance(launchers, dict):
            for alt in s2cfg.list_values(launchers):
                if not isinstance(alt, dict):
                    continue
                ex = (alt.get("Excluding") or "").lower() == "true"
                conns = alt.get("Connections")
                if isinstance(conns, dict):
                    for c in s2cfg.list_values(conns):
                        if isinstance(c, dict):
                            src = c.get("SID", "")
                            if isinstance(src, str) and src:
                                out_edges[src].append((k, ex))

        if (
            not qsid
            or s2cfg.TEST_QUEST_RE.match(qsid)
            or qsid.endswith(("_Audio", "_VFX"))
        ):
            continue

        if nt in ("OnNPCDeathEvent", "OnNPCBecomeEnemyEvent"):
            g = (
                (d.get("TargetQuestGuid") or "").upper()
                if isinstance(d.get("TargetQuestGuid"), str)
                else ""
            )
            if s2cfg.is_valid_npc_guid(g):
                npc_events.append((k, g))
        elif nt == "OnHitEvent":
            hp = (
                (d.get("HitProducer") or "").upper()
                if isinstance(d.get("HitProducer"), str)
                else ""
            )
            g = (
                (d.get("HitReceiver") or "").upper()
                if isinstance(d.get("HitReceiver"), str)
                else ""
            )
            if (not hp or hp == s2cfg.PLAYER_GUID) and s2cfg.is_valid_npc_guid(g):
                npc_events.append((k, g))
        elif nt == "OnKillerCheckEvent":
            g = (
                (d.get("ShouldBeKilled") or "").upper()
                if isinstance(d.get("ShouldBeKilled"), str)
                else ""
            )
            if s2cfg.is_valid_npc_guid(g):
                npc_events.append((k, g))
        elif nt == "OnSignalReceived":
            g = (
                (d.get("SignalSenderGuid") or "").upper()
                if isinstance(d.get("SignalSenderGuid"), str)
                else ""
            )
            if s2cfg.is_valid_npc_guid(g):
                use_events.append((k, g))
        elif nt == "OnInteractEvent":
            g = (
                (d.get("InteractableQuestGuid") or "").upper()
                if isinstance(d.get("InteractableQuestGuid"), str)
                else ""
            )
            if s2cfg.is_valid_npc_guid(g):
                use_events.append((k, g))
        elif nt == "Trigger":
            tgt = (
                (d.get("TargetQuestGuid") or "").upper()
                if isinstance(d.get("TargetQuestGuid"), str)
                else ""
            )
            tg = (
                (d.get("TriggerQuestGuid") or "").upper()
                if isinstance(d.get("TriggerQuestGuid"), str)
                else ""
            )
            if tgt == s2cfg.PLAYER_GUID and s2cfg.is_valid_npc_guid(tg):
                trig_events.append((k, tg))

    # 2. Classify each event node via short-depth BFS (Technical/Condition/If/BridgeEvent are 0-cost pass-through)
    def classify(start: str, max_hops: int = 2, use_dlg_bridge: bool = False) -> int:
        t1 = False
        t2 = False
        vis: dict[str, int] = {start: 0}
        queue: list[tuple[str, int, bool]] = [(start, 0, False)]
        qi = 0
        while qi < len(queue):
            u, dep, cdlg = queue[qi]
            qi += 1
            if use_dlg_bridge and u in dlg_bridges:
                t1 = True
            if dep >= max_hops:
                continue
            edges = out_edges.get(u)
            bl = bridge_listeners.get(u)
            if edges:
                for v, ex in edges:
                    vn = nodes.get(v)
                    if not vn:
                        continue
                    vnt, _vq, vjact = vn
                    if ex:
                        t2 = True
                        continue
                    if not cdlg:
                        if vnt in ("ChangeRelationships", "SetGlobalVariable") or (
                            vnt == "SetJournal" and vjact in ("Fail", "Cancel")
                        ):
                            t1 = True
                    step = (
                        0
                        if vnt in ("Technical", "Condition", "If", "BridgeEvent")
                        else 1
                    )
                    ndep = dep + step
                    if ndep < max_hops and (v not in vis or ndep < vis[v]):
                        vis[v] = ndep
                        queue.append((v, ndep, cdlg or (vnt == "SetDialog")))
            if bl:
                for v in bl:
                    if v not in vis or dep < vis[v]:
                        vis[v] = dep
                        queue.append((v, dep, cdlg))
        return 1 if t1 else (2 if t2 else 0)

    raw_npc: dict[str, int] = {}
    for node_sid, g in npc_events:
        t = classify(node_sid, use_dlg_bridge=True)
        if t:
            prev = raw_npc.get(g)
            if prev is None or t < prev:
                raw_npc[g] = t

    raw_use: dict[str, int] = {}
    for node_sid, g in use_events:
        t = classify(node_sid, use_dlg_bridge=False)
        if t:
            prev = raw_use.get(g)
            if prev is None or t < prev:
                raw_use[g] = t

    raw_trig: dict[str, tuple[int, str]] = {}
    wanted_trig_guids: set[str] = set()
    for node_sid, tg in trig_events:
        t = classify(node_sid, use_dlg_bridge=False)
        if t:
            raw_trig[node_sid] = (t, tg)
            wanted_trig_guids.add(tg)

    # 3. Single streaming pass over SpawnActorPrototypes:
    #    - collect all Obj positions/protos (for direct NPCs + expanded squad members)
    #    - collect Squad member lists for raw_npc squads
    #    - detect whether raw_use GUIDs exist in SpawnActorPrototypes (NPC/container/corpse/item -> use=2, omit)
    #    - verify WorldMap_WP Trigger geometry for raw_trig
    obj_info: dict[str, tuple[int, int, str]] = {}  # guid -> (x, y, proto)
    squad_info: dict[str, tuple[str, list[str]]] = {}  # guid -> (proto, members)
    spawn_known_use: set[str] = set()
    worldmap_trigs: set[str] = set()

    use_set = set(raw_use.keys())
    npc_set = set(raw_npc.keys())

    for k, _attrs, lines in s2cfg.iter_top_blocks(sp_paths):
        ku = k.upper()
        st = ""
        proto = ""
        px = 0.0
        py = 0.0
        level = ""
        for ln in lines:
            if "=" not in ln:
                continue
            fk, fv = ln.split("=", 1)
            fk = fk.strip()
            if fk == "SpawnType":
                st = s2cfg.strip_comment(fv).split("::")[-1]
            elif fk == "SpawnedPrototypeSID":
                proto = s2cfg.strip_comment(fv)
            elif fk == "PositionX":
                try:
                    px = float(s2cfg.strip_comment(fv))
                except ValueError:
                    pass
            elif fk == "PositionY":
                try:
                    py = float(s2cfg.strip_comment(fv))
                except ValueError:
                    pass
            elif fk == "LevelName":
                level = s2cfg.strip_comment(fv)

        if ku in use_set:
            spawn_known_use.add(ku)
        if st == "Obj":
            obj_info[ku] = (int(round(px)), int(round(py)), proto)
        elif st == "Squad" and ku in npc_set:
            mems: list[str] = []
            for ln in lines:
                if "=" not in ln:
                    continue
                fv = s2cfg.strip_comment(ln.split("=", 1)[1]).upper()
                if (
                    len(fv) == 32
                    and fv != ku
                    and fv.strip("0")
                    and s2cfg.HEX32_RE.match(fv)
                ):
                    mems.append(fv)
            squad_info[ku] = (proto, mems)
        elif (
            st == "Trigger"
            and ku in wanted_trig_guids
            and level.startswith("WorldMap_WP")
        ):
            worldmap_trigs.add(ku)

    # 4. Assemble final npc, trig, use tables (filtering out mutants, expanding squads)
    final_npc: dict[
        str, tuple[int, int, int, int]
    ] = {}  # guid -> (x, y, tier, is_squad)
    for g, tier in raw_npc.items():
        if g in squad_info:
            sq_proto, mems = squad_info[g]
            if sq_proto in mutant_protos:
                continue
            non_mut = [
                m for m in mems if obj_info.get(m, (0, 0, ""))[2] not in mutant_protos
            ]
            if mems and not non_mut:
                continue
            final_npc[g] = (0, 0, tier, 1)
            for m in non_mut:
                mx, my, _mp = obj_info.get(m, (0, 0, ""))
                prev = final_npc.get(m)
                if prev is None:
                    final_npc[m] = (mx, my, tier, 0)
                else:
                    final_npc[m] = (
                        prev[0] or mx,
                        prev[1] or my,
                        min(prev[2], tier),
                        prev[3],
                    )
        else:
            ox, oy, oproto = obj_info.get(g, (0, 0, ""))
            if oproto in mutant_protos:
                continue
            prev = final_npc.get(g)
            if prev is None:
                final_npc[g] = (ox, oy, tier, 0)
            else:
                final_npc[g] = (
                    prev[0] or ox,
                    prev[1] or oy,
                    min(prev[2], tier),
                    prev[3],
                )

    final_trig: dict[str, int] = {
        sid: tier for sid, (tier, tg) in raw_trig.items() if tg in worldmap_trigs
    }
    final_use: list[str] = sorted(g for g in raw_use if g not in spawn_known_use)

    # 5. Render compact D1 TSV (active fields consumed by src/s2m_lock.cpp:255-334 only)
    out: list[str] = ["k1\tk2\tk3\tt\tv"]
    out.append(f"sV\t\t\ts\t{VERSION}")
    emitted_npc = 0
    emitted_squad = 0
    for g in sorted(final_npc):
        x, y, tier, is_sq = final_npc[g]
        if is_sq:
            out.append(f"snpc\ts{g}\ti5\ti\t1")
            emitted_npc += 1
            emitted_squad += 1
        else:
            if x == 0 and y == 0 and tier == 1:
                continue
            if x != 0 or y != 0:
                out.append(f"snpc\ts{g}\ti1\ti\t{x}")
                out.append(f"snpc\ts{g}\ti2\ti\t{y}")
            if tier != 1:
                out.append(f"snpc\ts{g}\ti4\ti\t{tier}")
            emitted_npc += 1
    for sid in sorted(final_trig):
        out.append(f"strig\ts{s2cfg.d1_esc(sid)}\t\ti\t{final_trig[sid]}")
    for g in final_use:
        out.append(f"suse\ts{g}\t\ti\t1")

    meta = {
        "rows": len(out) - 1,
        "npc": emitted_npc,
        "npc_squad": emitted_squad,
        "trig": len(final_trig),
        "use": len(final_use),
    }
    return "\n".join(out) + "\n", meta


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Generate s2u_choice.tsv (active fields) from GameData."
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

    content, meta = build_choice(args.gamedata)
    target = os.path.join(args.out, "s2u_choice.tsv")

    rc = s2cfg.write_or_check(target, content, args.check)
    if rc:
        return rc
    if not args.check:
        print(
            f"gen_choice: {meta['rows']} rows (npc={meta['npc']} [{meta['npc_squad']} squads], "
            f"trig={meta['trig']}, use={meta['use']}) -> {target}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
