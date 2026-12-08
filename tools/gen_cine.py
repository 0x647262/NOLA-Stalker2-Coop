"""Generate data/s2u_cine.tsv (active fields consumed by src/s2m_travel.cpp:117-197) from QuestNodePrototypes + DialogPrototypes."""
from __future__ import annotations

import argparse
import os
import sys
from collections import defaultdict
from typing import Dict, List, Set, Tuple

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLAYER = "A" * 32

CAUSE_TYPES = frozenset((
    "Trigger",
    "OnSignalReceived",
    "OnTickEvent",
    "OnPlayerGetItemEvent",
    "OnJournalQuestEvent",
    "OnNPCDeathEvent",
    "OnHitEvent",
    "OnInteractEvent",
))

PASSTHRU_TYPES = frozenset((
    "Technical",
    "Trigger",
    "SendSignal",
    "SetDialog",
    "Container",
    "If",
    "TeleportCharacter",
    "SetJournal",
    "SetAIBehavior",
))

MAX_LEAD_DEPTH = 8


def _d1_esc(s: str) -> str:
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\r", "\\r").replace("\n", "\\n")


def _load_sequence_dialog_chains(gd: str) -> Set[str]:
    dp_paths = s2cfg.cfg_sources(gd, "DialogPrototypes")
    chains: Set[str] = set()
    for _k, _attrs, lines in s2cfg.iter_top_blocks(dp_paths):
        if not any("LevelSequence" in ln for ln in lines):
            continue
        for ln in lines:
            if ln.startswith("DialogChainPrototypeSID"):
                ch = s2cfg.strip_comment(ln.split("=", 1)[1])
                if ch:
                    chains.add(ch)
                break
    return chains


def build_cine(gd: str) -> Tuple[str, Dict[str, int]]:
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    if not qn_paths:
        raise FileNotFoundError(f"QuestNodePrototypes not found under {gd}")

    seq_chains = _load_sequence_dialog_chains(gd)

    # 1. Stream QuestNodePrototypes to collect node metadata and incoming launcher edges
    nodes: Dict[str, Tuple[str, str, bool, bool, str]] = {}
    # sid -> (NodeType, DialogChainPrototypeSID, StartForcedDialog, LoopSequence, TargetQuestGuid)
    in_all: Dict[str, List[str]] = defaultdict(list)
    in_nonex: Dict[str, List[str]] = defaultdict(list)

    for k, attrs, lines in s2cfg.iter_top_blocks(qn_paths):
        d = s2cfg.parse_block(lines, attrs)
        nt = (d.get("NodeType") or "").split("::")[-1] if isinstance(d.get("NodeType"), str) else ""
        ch = d.get("DialogChainPrototypeSID", "") if isinstance(d.get("DialogChainPrototypeSID"), str) else ""
        sfd = (d.get("StartForcedDialog") or "").lower() == "true" if isinstance(d.get("StartForcedDialog"), str) else False
        loop = (d.get("LoopSequence") or "").lower() == "true" if isinstance(d.get("LoopSequence"), str) else False
        tgt = (d.get("TargetQuestGuid") or "").upper() if isinstance(d.get("TargetQuestGuid"), str) else ""
        nodes[k] = (nt, ch, sfd, loop, tgt)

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
                                in_all[k].append(src)
                                if not ex:
                                    in_nonex[k].append(src)

    # 2. Identify cutscene/cinematic scene nodes + tpFirst
    scenes: Dict[str, bool] = {}  # scene_sid -> tpFirst
    for k, (nt, ch, sfd, loop, _tgt) in nodes.items():
        is_scene = (
            nt == "PlayVideo"
            or (nt == "SequenceStart" and not loop)
            or (nt == "SetDialog" and sfd and ch in seq_chains)
        )
        if not is_scene:
            continue
        tp_first = any(
            s in nodes and nodes[s][0] == "TeleportCharacter" and nodes[s][4] == PLAYER
            for s in in_nonex.get(k, ())
        )
        scenes[k] = tp_first

    # 3. Backward BFS from each scene to find lead cause nodes + tpOnPath
    leads: Dict[str, Tuple[str, int, bool]] = {}  # cause_sid -> (scene_sid, steps, tpOnPath)
    for sc in sorted(scenes):
        vis: Set[str] = {sc}
        queue: List[Tuple[str, int, bool]] = [(sc, 0, False)]
        qi = 0
        while qi < len(queue):
            u, dep, tp = queue[qi]
            qi += 1
            if dep >= MAX_LEAD_DEPTH:
                continue
            for src in in_all.get(u, ()):
                if src in vis or src not in nodes:
                    continue
                vis.add(src)
                nt_s = nodes[src][0]
                ntp = tp or (nt_s == "TeleportCharacter" and nodes[src][4] == PLAYER)
                ndep = dep + 1
                if nt_s in CAUSE_TYPES:
                    prev = leads.get(src)
                    if prev is None or ndep < prev[1]:
                        leads[src] = (sc, ndep, ntp)
                if nt_s in PASSTHRU_TYPES:
                    queue.append((src, ndep, ntp))

    # 4. Render compact D1 TSV (active fields consumed by src/s2m_travel.cpp:117-197)
    out: List[str] = ["k1\tk2\tk3\tt\tv"]
    for cause in sorted(leads):
        sc, _steps, tp_on_path = leads[cause]
        out.append(f"slead\ts{_d1_esc(cause)}\ti1\ts\t{_d1_esc(sc)}")
        if tp_on_path:
            out.append(f"slead\ts{_d1_esc(cause)}\ti3\tb\ttrue")
    for sc in sorted(scenes):
        tp_first = "true" if scenes[sc] else "false"
        out.append(f"sscene\ts{_d1_esc(sc)}\ti2\tb\t{tp_first}")

    meta = {
        "rows": len(out) - 1,
        "lead": len(leads),
        "lead_tp": sum(1 for v in leads.values() if v[2]),
        "scene": len(scenes),
        "scene_tp": sum(1 for v in scenes.values() if v),
    }
    return "\n".join(out) + "\n", meta


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_cine.tsv from GameData.")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata(), help="Path to GameData (or root containing Stalker2/...)")
    ap.add_argument("--out", default=os.path.join(ROOT, "data"), help="Output directory")
    ap.add_argument("--check", action="store_true", help="Compare generated output against existing file without writing")
    args = ap.parse_args()

    content, meta = build_cine(args.gamedata)
    target = os.path.join(args.out, "s2u_cine.tsv")

    if args.check:
        if not os.path.isfile(target):
            print(f"gen_cine --check: MISSING {target}")
            return 1
        with open(target, encoding="utf-8", newline="") as f:
            if f.read() == content:
                print(f"gen_cine --check: OK ({meta['rows']} rows: {meta['lead']} leads, {meta['scene']} scenes)")
                return 0
        print(f"gen_cine --check: DIFF vs {target} (generated {meta['rows']} rows: {meta['lead']} leads, {meta['scene']} scenes)")
        return 1

    os.makedirs(args.out, exist_ok=True)
    with open(target, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)
    print(
        f"gen_cine: {meta['rows']} rows ({meta['lead']} leads [{meta['lead_tp']} tpOnPath], "
        f"{meta['scene']} scenes [{meta['scene_tp']} tpFirst]) -> {target}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
