"""Generate data/s2u_qspeaker.tsv: NPCs the player starts a quest dialogue with by pressing the interact key.

One row per (speaker guid, quest), taken from `SetDialog` quest nodes (`DialogMembers`). Only mission dialogues
count: story/side quest families, not forced or comment dialogs and not the base hub topics (hello, trade, upgrade,
heal, bye, busy). `trader` is 1 when the speaker spawns as a vendor (trader, medic, technician, bartender) in
data/s2u_vendor.tsv's source data, so the runtime never delays a talk that leads to a trade window.
`x`/`y` are the speaker's spawn position (0 when the guid is not a placed NPC), used to find the actor at runtime.
`journal` is what the host quest log knows the quest as: the `JournalQuestSID` its `SetJournal` nodes write (a quest
prototype often differs from its journal quest, e.g. `E05_MQ01_P` journals as `E05_MQ01`), else the quest SID with the
`_P`/`_OWL`/`_Cn` variant suffixes stripped. A comma lists several journal quests. A prototype that only writes the
journal of someone else's main quest is not mapped to it (the speaker would stay held for that whole main quest); it
falls back to the stripped quest SID, which the quest log does not know, so the speaker is not held.
"""

from __future__ import annotations

import argparse
import contextlib
import os
import re
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)
import gen_qmute
import gen_vendor
import s2cfg

ROOT = os.path.dirname(TOOLS_DIR)
OUT = os.path.join(ROOT, "data", "s2u_qspeaker.tsv")

OPEN = re.compile(r"^(\S+)\s*:\s*struct\.begin")
KV = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*?)\s*$")
MEMBER = re.compile(r"^\[\d+\]\s*=\s*([0-9A-Fa-f]{32})\s*$")
BASE_TOPIC = re.compile(
    r"_(hello|trade|upgrade|heal|bye|busy)topic(_\d+)?$", re.IGNORECASE
)
SKIP_QUEST = re.compile(r"_(Audio|VFX)$")
VARIANT_SUFFIX = re.compile(r"(_P|_OWL|_C\d+)+$", re.IGNORECASE)
MAIN_QUEST = re.compile(r"(^|_)MQ\d", re.IGNORECASE)


def parse_nodes(paths):
    """Yield (node sid, top-level fields, [member guids]) for every quest node."""
    for key, _attrs, lines in s2cfg.iter_top_blocks(paths, warn=False):
        stack: list[str] = []
        d: dict[str, str] = {}
        members: list[str] = []
        for ln in lines:
            m = OPEN.match(ln)
            if m:
                stack.append(m.group(1))
                continue
            if ln.startswith("struct.end"):
                if stack:
                    stack.pop()
                continue
            if not stack:
                kv = KV.match(ln)
                if kv:
                    v = (
                        s2cfg.strip_comment(kv.group(2))
                        if "//" in kv.group(2)
                        else kv.group(2)
                    )
                    d[kv.group(1)] = v
            elif stack == ["DialogMembers"]:
                mm = MEMBER.match(ln)
                if mm:
                    members.append(mm.group(1).upper())
        yield key, d, members


def parse_set_dialogs(nodes):
    """Yield (node sid, quest sid, [member guids]) for every player-started mission SetDialog node."""
    for key, d, members in nodes:
        if d.get("NodeType", "").split("::")[-1] != "SetDialog":
            continue
        q = d.get("QuestSID", "")
        if not q or s2cfg.TEST_QUEST_RE.match(q) or SKIP_QUEST.search(q):
            continue
        if not gen_qmute.FAMILY.search(q):
            continue
        if d.get("StartForcedDialog") == "true" or d.get("IsComment") == "true":
            continue
        if BASE_TOPIC.search(key):
            continue
        members = [g for g in members if s2cfg.is_valid_npc_guid(g)]
        if members:
            yield key, q, members


def journal_map(nodes):
    """quest prototype sid -> set of JournalQuestSID its SetJournal nodes write."""
    out: dict[str, set[str]] = {}
    for _key, d, _members in nodes:
        if d.get("NodeType", "").split("::")[-1] != "SetJournal":
            continue
        q = d.get("QuestSID", "")
        j = d.get("JournalQuestSID", "").strip()
        if q and j:
            out.setdefault(q, set()).add(j)
    return out


def journal_pick(quest, jmap, known):
    """(journal quest SIDs, how) for a quest prototype; `how` says which rule decided.

    `own`: the prototype writes the journal of the quest itself or of its base quest. `base`: some other node writes
    the base quest's journal. `other`: whatever other journals the prototype writes. `open`: nothing usable, the
    stripped base SID is returned and the speaker is not held. The quest's own journal wins, then its base quest, and
    only then other journals: a variant that merely touches a bigger quest must not hold its speaker for that whole
    quest, so a main-quest journal is never taken from a prototype outside the main quest family.
    """
    base = VARIANT_SUFFIX.sub("", quest)
    own = jmap.get(quest, set())
    for want in (quest, base):
        if want in own:
            return [want], "own"
    if base in known:
        return [base], "base"
    others = sorted(
        j for j in own if not (MAIN_QUEST.search(j) and not MAIN_QUEST.search(quest))
    )
    if others:
        return others, "other"
    return [base], "open"


def journal_of(quest, jmap, known):
    """Journal quest SIDs for a quest prototype (see `journal_pick`)."""
    return journal_pick(quest, jmap, known)[0]


def fallback_quests(rows, jmap, known):
    """Quest SIDs whose journal comes from `other` journals, and those left `open` although the prototype writes one."""
    other, dropped = [], []
    for q in sorted({r[1] for r in rows}):
        _j, how = journal_pick(q, jmap, known)
        if how == "other":
            other.append(q)
        elif how == "open" and jmap.get(q):
            dropped.append(q)
    return other, dropped


def spawn_info(paths, wanted):
    """guid -> (spawn type, prototype sid, x, y) for the wanted guids."""
    out = {}
    for key, _attrs, lines in s2cfg.iter_top_blocks(paths, warn=False):
        ku = key.upper()
        if ku not in wanted:
            continue
        st = proto = ""
        px = py = 0.0
        for ln in lines:
            if "=" not in ln:
                continue
            fk, fv = ln.split("=", 1)
            fk = fk.strip()
            fv = s2cfg.strip_comment(fv)
            if fk == "SpawnType":
                st = fv.split("::")[-1]
            elif fk == "SpawnedPrototypeSID":
                proto = fv
            elif fk == "PositionX":
                with contextlib.suppress(ValueError):
                    px = float(fv)
            elif fk == "PositionY":
                with contextlib.suppress(ValueError):
                    py = float(fv)
        out[ku] = (st, proto, round(px), round(py))
    return out


def build(gd):
    qpaths = s2cfg.quest_paths(gd)
    if not qpaths:
        raise SystemExit("no QuestNodePrototypes found under " + gd)
    allnodes = list(parse_nodes(qpaths))
    jmap = journal_map(allnodes)
    known = {j for js in jmap.values() for j in js}
    nodes = list(parse_set_dialogs(allnodes))
    wanted = {g for _n, _q, ms in nodes for g in ms}
    spawn = spawn_info(s2cfg.cfg_sources(gd, "SpawnActorPrototypes"), wanted)
    vendor_rows, _trade = gen_vendor.build(gd)
    vendor_protos = {r[4] for r in vendor_rows}
    pairs = sorted({(g, q) for _n, q, ms in nodes for g in ms})
    rows = []
    for g, q in pairs:
        st, proto, x, y = spawn.get(g, ("", "", 0, 0))
        trader = 1 if proto in vendor_protos else 0
        if st != "Obj":
            x = y = 0
        rows.append((g, q, trader, x, y, proto, ",".join(journal_of(q, jmap, known))))
    return rows, len(wanted), len(spawn), known, jmap


def coverage(rows, known):
    """(rows, guids) whose journal SID is one a SetJournal node writes, and the totals: (hit rows, rows, hit guids, guids)."""
    hit = [r for r in rows if r[6] and all(j in known for j in r[6].split(","))]
    return (
        len(hit),
        len(rows),
        len({r[0] for r in hit if not r[2]}),
        len({r[0] for r in rows if not r[2]}),
    )


def render(rows):
    return "guid\tquest\ttrader\tx\ty\tobj\tjournal\n" + "".join(
        f"{g}\t{q}\t{t}\t{x}\t{y}\t{p}\t{j}\n" for g, q, t, x, y, p, j in rows
    )


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate s2u_qspeaker.tsv from GameData")
    ap.add_argument("--gamedata", "--cfg", dest="gamedata", default=None)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args(argv)
    gd = s2cfg.normalize_gamedata(a.gamedata or s2cfg.default_gamedata())
    if not os.path.exists(gd):
        sys.exit(
            f"GameData path not found: {gd} (pass --gamedata <path> or set NOLA_GAMEDATA_DIR)"
        )
    rows, nguid, nspawn, known, jmap = build(gd)
    if s2cfg.write_or_check(a.out, render(rows), a.check):
        sys.exit(1)
    traders = len({r[0] for r in rows if r[2]})
    print(
        f"{len(rows)} speaker rows ({nguid} guids, {nspawn} placed, {traders} traders, "
        f"{len({r[1] for r in rows})} quests) -> {a.out}"
    )
    hr, nr, hg, ng = coverage(rows, known)
    print(
        f"journal coverage: {hr}/{nr} rows, {hg}/{ng} non-trader speakers map to a journal quest the quest log can name"
    )
    other, dropped = fallback_quests(rows, jmap, known)
    print(
        f"journal fallback: {len(other)} quests take other journals their prototype writes, "
        f"{len(dropped)} left unmapped because they only write another main quest's journal"
    )
    for q in other:
        print(f"  other: {q} -> {','.join(journal_of(q, jmap, known))}")
    for q in dropped:
        print(f"  open: {q} (prototype writes {','.join(sorted(jmap[q]))})")


if __name__ == "__main__":
    main()
