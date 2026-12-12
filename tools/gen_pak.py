"""Generate zzzzzz_Nola_P.pak from decoded STALKER 2 GameData configs, data/*.tsv, and paksrc/static/.

Merges the 5 handcrafted NOLA prototypes (NolaAvatar/NolaNpcCopy/NolaPuppet/NolaDowned/Threat)
and all generated QuestNodePrototypes (S2Q/S2C, S2SQ/S2SC, S2XQ/S2XC, S2E, S2U, S2QD, S2QI)
into a single UE5 V3 + Zlib pak using trumank's repak CLI, stamps Stalker2/Content/NOLA/pak_meta.txt
for runtime staleness checks, then verifies every required node family with
tools/check_pak_nodes.py.
"""

import argparse
import collections
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
DATA_DIR = os.path.join(REPO, "data")
STATIC_DIR = os.path.join(REPO, "paksrc", "static")
DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
GAMEDATA_REL = os.path.join("Stalker2", "Content", "GameLite", "GameData")

QUEST_TYPES = {
    "EQuestNodeType::SetJournal",
    "EQuestNodeType::SetGlobalVariable",
}
SCENE_TYPES = {
    "EQuestNodeType::SetDialog",
    "EQuestNodeType::ItemAdd",
    "EQuestNodeType::TeleportCharacter",
    "EQuestNodeType::SequenceStart",
    "EQuestNodeType::PlayPostProcess",
    "EQuestNodeType::PlayVideo",
    "EQuestNodeType::ShowFadeScreen",
}
WORLD_TYPES = {
    "EQuestNodeType::Spawn",
    "EQuestNodeType::SendSignal",
    "EQuestNodeType::Despawn",
    "EQuestNodeType::ActivateRestrictor",
    "EQuestNodeType::ToggleNPCHidden",
    "EQuestNodeType::AddNote",
    "EQuestNodeType::PlayEffect",
    "EQuestNodeType::ShowMarker",
    "EQuestNodeType::SetMeshGenerator",
    "EQuestNodeType::SetQuestGiver",
    "EQuestNodeType::EnableDataLayer",
    "EQuestNodeType::ActivateDataLayerCombination",
    "EQuestNodeType::ActivateAnomaly",
    "EQuestNodeType::DeactivateZone",
    "EQuestNodeType::AddTechnicianSkillOrUpgrade",
    "EQuestNodeType::ActivateInteractableObject",
    "EQuestNodeType::ForceInteract",
}
POW2_COUNTS = (1, 2, 4, 8, 16, 32, 64, 128, 256, 512)

TOP_RE = re.compile(r"^(\S+)\s*:\s*struct\.begin\b")
KV_RE = re.compile(r"^([ \t]+)([A-Za-z0-9_]+)\s*=\s*(.*?)\s*$")
BLOCK_RE = re.compile(r"^([ \t]+)([A-Za-z0-9_\[\]]+)\s*:\s*struct\.begin\b")
BEGIN_RE = re.compile(r":\s*struct\.begin(?:\s*\{[^}]*\})?\s*$")
END_RE = re.compile(r"^struct\.end\s*$")
GLUED_END_RE = re.compile(r"^(\s*)struct\.end(\S.*)$")

PAK_SCHEMA = 2
NOLA_META_REL = os.path.join("Stalker2", "Content", "NOLA", "pak_meta.txt")
MOD_META_REL = os.path.join("Stalker2", "Content", "NOLA", "mod_pak_meta.txt")
DELTA_RELATION_NAME = "zzzzzz_zMod_Rel.cfg"


def strip_comment(ln):
    """Drop a trailing // comment, ignoring // inside single- or double-quoted strings."""
    if "//" not in ln:
        return ln
    quote = None
    for i, c in enumerate(ln):
        if quote:
            if c == quote:
                quote = None
            continue
        if c in ("'", '"'):
            quote = c
        elif c == "/" and ln[i : i + 2] == "//":
            return ln[:i]
    return ln


def is_struct_begin(ln):
    return bool(BEGIN_RE.search(strip_comment(ln).rstrip()))


def is_struct_end(ln):
    return bool(END_RE.match(strip_comment(ln).strip()))


def split_glued_lines(ln):
    """Split 'struct.end<rest>' (vanilla glued close, excluding '//' comments) into ['struct.end', '<rest>']."""
    m = GLUED_END_RE.match(ln)
    if not m or m.group(2).lstrip().startswith("//"):
        return [ln]
    return [m.group(1) + "struct.end", m.group(2)]


def iter_cfg_lines(path, *, warn=True):
    """Yield comment-safe, unglued lines of a .cfg file."""
    with open(path, encoding="utf-8-sig", errors="replace") as fh:
        for lineno, raw in enumerate(fh, 1):
            ln = raw.rstrip("\r\n")
            parts = split_glued_lines(ln)
            if len(parts) > 1 and warn:
                print(
                    f"WARN gen_pak: {path}:{lineno}: glued struct.end "
                    f"({ln.strip()[:80]!r}) -- splitting for vanilla parity",
                    file=sys.stderr,
                )
            yield from parts


def cfg_paths(*dirs_and_files):
    """Expand (dir, file) candidates into a sorted list of .cfg paths."""
    out = []
    for p in dirs_and_files:
        if p and os.path.isdir(p):
            for r, _, fs in os.walk(p):
                out.extend(
                    os.path.join(r, f) for f in sorted(fs) if f.lower().endswith(".cfg")
                )
        elif p and os.path.isfile(p):
            out.append(p)
    return out


def iter_top_blocks(paths, *, warn=True):
    """Yield (top_sid, raw_lines) for every top-level '<sid> : struct.begin ... struct.end'."""
    seen = set()
    for path in paths:
        depth = 0
        cur_sid = None
        cur_lines = []
        for ln in iter_cfg_lines(path, warn=warn):
            t = strip_comment(ln).strip()
            if depth == 0:
                if is_struct_end(ln):
                    if warn:
                        print(
                            f"WARN gen_pak: {path}: stray struct.end at depth 0 "
                            f"-- ignoring for vanilla parity",
                            file=sys.stderr,
                        )
                    continue
                m = TOP_RE.match(t)
                if m:
                    cur_sid = m.group(1)
                    cur_lines = [ln]
                    depth = 1
                continue
            cur_lines.append(ln)
            if is_struct_begin(ln):
                depth += 1
            elif is_struct_end(ln):
                depth -= 1
                if depth == 0:
                    if cur_sid and cur_sid not in seen:
                        seen.add(cur_sid)
                        yield cur_sid, cur_lines
                    cur_sid = None
                    cur_lines = []
        if depth > 0 and warn:
            print(
                f"WARN gen_pak: {path}: unclosed block {cur_sid!r} (depth={depth}) at EOF",
                file=sys.stderr,
            )


def read_tsv(path):
    rows = []
    with open(path, encoding="utf-8") as fh:
        for i, ln in enumerate(fh):
            ln = ln.rstrip("\r\n")
            if i == 0 or not ln:
                continue
            rows.append(ln.split("\t"))
    return rows


def cell(s):
    return s[1:] if s[:1] in ("s", "i") else s


def dlc_root_of(gamedata):
    """Return <GameLite>/DLCGameData for a <GameLite>/GameData path (or "" if absent)."""
    d = os.path.join(os.path.dirname(gamedata), "DLCGameData")
    return d if os.path.isdir(d) else ""


def quest_node_paths(gamedata):
    """All QuestNodePrototypes sources: base GameData (monolithic + split) then DLC (both layouts)."""
    cands = cfg_paths(
        os.path.join(gamedata, "QuestNodePrototypes.cfg"),
        os.path.join(gamedata, "QuestNodePrototypes"),
    )
    dlc = dlc_root_of(gamedata)
    if dlc:
        for entry in sorted(os.listdir(dlc)):
            d = os.path.join(dlc, entry)
            if not os.path.isdir(d):
                continue
            cands += cfg_paths(
                os.path.join(d, "QuestNodePrototypes.cfg"),
                os.path.join(d, "QuestNodePrototypes"),
            )
    if not cands:
        sys.exit("ERROR: no QuestNodePrototypes found under " + gamedata)
    return cands


def iter_quest_node_blocks(gamedata):
    """Yield (sid, raw_lines, props, launchers_block, conn_targets) from QuestNodePrototypes."""
    for sid, lines in iter_top_blocks(quest_node_paths(gamedata)):
        yield parse_node_block(sid, lines)


def parse_node_block(sid, lines):
    """Extract top-level props, Launchers text block, and outgoing Launcher connections."""
    props = {}
    launchers = []
    conns = []
    depth = 0
    in_launchers = False
    l_depth = 0
    in_conn = False
    c_sid = ""
    c_name = ""

    for i, ln in enumerate(lines):
        t = ln.strip()
        if i == 0:
            depth = 1
            continue
        if in_launchers:
            launchers.append(ln)
            if t.startswith("SID ="):
                c_sid = t.split("=", 1)[1].strip()
            elif t.startswith("Name ="):
                c_name = t.split("=", 1)[1].strip()
            if is_struct_begin(ln):
                depth += 1
                if depth == l_depth + 3:
                    in_conn = True
                    c_sid = ""
                    c_name = ""
            elif is_struct_end(ln):
                if in_conn and depth == l_depth + 3:
                    if c_sid:
                        conns.append((c_sid, c_name))
                    in_conn = False
                depth -= 1
                if depth == l_depth - 1:
                    in_launchers = False
            continue

        if depth == 1:
            bm = BLOCK_RE.match(ln)
            if bm:
                bname = bm.group(2)
                depth += 1
                if bname == "Launchers":
                    in_launchers = True
                    l_depth = depth
                    launchers = [ln]
                continue
            km = KV_RE.match(ln)
            if km:
                k, v = km.group(2), km.group(3)
                if k not in props:
                    props[k] = v
                if k == "Launchers":
                    launchers = [ln]
                continue
        if is_struct_begin(ln):
            depth += 1
        elif is_struct_end(ln):
            depth -= 1

    return sid, lines, props, launchers, conns


def strip_for_replay(sid, lines):
    """Build an isolated <sid>_S2C replay node (QuestSID=GDEQ_Global, Repeatable=true, no Launchers)."""
    out = [f"{sid}_S2C : struct.begin"]
    out.append(f"   SID = {sid}_S2C")
    out.append("   NodePrototypeVersion = 1")
    out.append("   QuestSID = GDEQ_Global")
    out.append("   Repeatable = true")

    depth = 1
    skip_depth = 0
    skip_keys = {
        "SID",
        "NodePrototypeVersion",
        "QuestSID",
        "Repeatable",
        "Launchers",
        "ExcludeAllNodesInContainer",
        "ContaineredQuestPrototypeSID",
        "LaunchOnQuestStart",
        "StartDelay",
    }

    for ln in lines[1:-1]:
        if skip_depth:
            if is_struct_begin(ln):
                depth += 1
            elif is_struct_end(ln):
                depth -= 1
                if depth < skip_depth:
                    skip_depth = 0
            continue
        if depth == 1:
            bm = BLOCK_RE.match(ln)
            if bm:
                bname = bm.group(2)
                depth += 1
                if bname in ("Launchers",):
                    skip_depth = depth
                    continue
                out.append(ln)
                continue
            km = KV_RE.match(ln)
            if km:
                if km.group(2) in skip_keys:
                    continue
                out.append(ln)
                continue
        if is_struct_begin(ln):
            depth += 1
        elif is_struct_end(ln):
            depth -= 1
        out.append(ln)
    out.append("struct.end")
    return "\n".join(out)


def observer_node(
    node_sid, quest_sid, launchers, cmd, repeatable=False, broken_filter=""
):
    out = [
        f"{node_sid} : struct.begin",
        f"   SID = {node_sid}",
        "   NodePrototypeVersion = 1",
        f"   QuestSID = {quest_sid}",
        "   NodeType = EQuestNodeType::ConsoleCommand",
    ]
    if repeatable:
        out.append("   Repeatable = true")
    if broken_filter:
        out.append(f"   BrokenGameDataFilter = {broken_filter}")
    if launchers:
        out.extend(launchers)
    else:
        out.append("   Launchers =")
    out.append(f"   ConsoleCommand = {cmd}")
    out.append("struct.end")
    return "\n".join(out)


def conn_launcher(src_sid, pin_name=""):
    return [
        "   Launchers : struct.begin",
        "      [0] : struct.begin",
        "         Excluding = false",
        "         Connections : struct.begin",
        "            [0] : struct.begin",
        f"               SID = {src_sid}",
        f"               Name = {pin_name}" if pin_name else "               Name =",
        "            struct.end",
        "         struct.end",
        "      struct.end",
        "   struct.end",
    ]


def s2q_cmd(sid, props):
    nt = props.get("NodeType", "")
    if nt == "EQuestNodeType::SetJournal":
        jq = props.get("JournalQuestSID", "").strip()
        js = props.get("JournalQuestStageSID", "").strip() or "-"
        ja = props.get("JournalAction", "").strip()
        if "::" in ja:
            ja = ja.split("::", 1)[1]
        if jq and ja:
            return f"s2q J {jq} {js} {ja} {sid}"
        return f"s2q N {sid}"
    if nt == "EQuestNodeType::SetGlobalVariable":
        gv = props.get("GlobalVariablePrototypeSID", "").strip()
        cm = props.get("ChangeValueMode", "").strip()
        if "::" in cm:
            cm = cm.split("::", 1)[1]
        vv = props.get("VariableValue", "").strip()
        if gv and cm and vv:
            return f"s2q G {gv} {cm} {vv} {sid}"
        return f"s2q N {sid}"
    return f"s2q N {sid}"


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def static_dir_sha16(static_dir):
    """Deterministic sha256 prefix over paksrc/static/*.cfg (path + bytes, sorted)."""
    h = hashlib.sha256()
    for path in sorted(cfg_paths(static_dir)):
        rel = os.path.relpath(path, static_dir).replace("\\", "/")
        h.update(rel.encode("utf-8") + b"\n")
        with open(path, "rb") as fh:
            h.update(fh.read())
        h.update(b"\n")
    return h.hexdigest()[:16]


def nola_pak_meta_text(node_count, file_count, static_sha16):
    """Stalker2/Content/NOLA/pak_meta.txt payload (runtime staleness contract)."""
    return (
        f"pak_schema={PAK_SCHEMA}\n"
        "s2p_folded=1\n"
        "loot_body_proto=1\n"
        f"node_count={node_count}\n"
        f"file_count={file_count}\n"
        f"static_sha16={static_sha16}\n"
    )


REL_PAIRS_RE = re.compile(r"^\s*([A-Za-z0-9_]+<->[A-Za-z0-9_]+)\s*=\s*(-?\d+)\s*$")


def relation_paths(gamedata):
    """RelationPrototypes sources: base (monolithic + split) then DLC (both layouts)."""
    cands = cfg_paths(
        os.path.join(gamedata, "RelationPrototypes.cfg"),
        os.path.join(gamedata, "RelationPrototypes"),
    )
    dlc = dlc_root_of(gamedata)
    if dlc:
        for entry in sorted(os.listdir(dlc)):
            d = os.path.join(dlc, entry)
            if not os.path.isdir(d):
                continue
            cands += cfg_paths(
                os.path.join(d, "RelationPrototypes.cfg"),
                os.path.join(d, "RelationPrototypes"),
            )
    return cands


def faction_sids(paths):
    """Every faction SID declared in a 'Factions : struct.begin' block."""
    out = set()
    for _sid, lines in iter_top_blocks(paths):
        depth = 1
        f_depth = 0
        for ln in lines[1:]:
            if f_depth:
                if is_struct_begin(ln):
                    depth += 1
                elif is_struct_end(ln):
                    depth -= 1
                    if depth < f_depth:
                        f_depth = 0
                    continue
                m = KV_RE.match(ln)
                if m:
                    out.add(m.group(2))
                continue
            m = BLOCK_RE.match(ln)
            if m:
                depth += 1
                if m.group(2) == "Factions":
                    f_depth = depth
                continue
            if is_struct_begin(ln):
                depth += 1
            elif is_struct_end(ln):
                depth -= 1
    return out


def relation_proto_text(seed_path, factions):
    """Merge discovered factions into the hand-authored Default relation template.

    Explicit template values (NolaPuppet<->Player = 800, NolaCopy<->*) are preserved; only
    factions absent from the template get a 0 relation for both NOLA factions.
    """
    with open(seed_path, encoding="utf-8") as fh:
        seed = fh.read()
    pairs = {}
    for ln in seed.splitlines():
        m = REL_PAIRS_RE.match(ln)
        if m:
            pairs[m.group(1)] = m.group(2)
    for f in sorted(factions):
        for own in ("NolaPuppet", "NolaCopy"):
            key = f"{own}<->{f}"
            if key not in pairs:
                pairs[key] = "0"
    body = "\n".join(f"      {k} = {v}" for k, v in pairs.items())
    return (
        "Default : struct.begin {bpatch}\n"
        "   SID = Default\n"
        "   Factions : struct.begin {bpatch}\n"
        "      NolaPuppet =\n"
        "      NolaCopy =\n"
        "   struct.end\n"
        "   Relations : struct.begin {bpatch}\n"
        f"{body}\n"
        "   struct.end\n"
        "struct.end\n"
    )


def generate_stage(
    gamedata,
    data_dir,
    stage_root,
    vanilla_quest_sids=None,
    allow_mod_quests=None,
    split_files=False,
    only_sids=None,
):
    gd_out = os.path.join(stage_root, GAMEDATA_REL)
    qnp_out = os.path.join(gd_out, "QuestNodePrototypes")
    os.makedirs(qnp_out, exist_ok=True)
    allow_mod_quests = allow_mod_quests or set()
    # Never let a previous per-quest split run leak stale shards into a consolidated stage.
    for f in sorted(os.listdir(qnp_out)):
        if f.lower().startswith("zzzzzz_s2") and f.lower().endswith(".cfg"):
            os.remove(os.path.join(qnp_out, f))

    # 1. Copy static NOLA prototypes (avatar, npccopy, puppet threat, downed, relation seed)
    static_count = 0
    if only_sids is None:
        if not os.path.isdir(STATIC_DIR):
            sys.exit("ERROR: static paksrc dir missing: " + STATIC_DIR)
        for r, _, fs in os.walk(STATIC_DIR):
            for f in sorted(fs):
                if not f.lower().endswith(".cfg"):
                    continue
                src = os.path.join(r, f)
                rel = os.path.relpath(src, STATIC_DIR)
                dst = os.path.join(gd_out, rel)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)
                static_count += 1

        # 1b. Regenerate the Default relation prototype from the live faction table (keeps explicit values)
        rel_seed = os.path.join(
            STATIC_DIR, "RelationPrototypes", "zzzzzz_NolaPuppet.cfg"
        )
        write_text(
            os.path.join(gd_out, "RelationPrototypes", "zzzzzz_NolaPuppet.cfg"),
            relation_proto_text(rel_seed, faction_sids(relation_paths(gamedata))),
        )

    # 2. Scan all decoded stock QuestNodePrototypes
    by_q_s2q = collections.defaultdict(list)
    by_q_s2c = collections.defaultdict(list)
    by_q_s2sq = collections.defaultdict(list)
    by_q_s2sc = collections.defaultdict(list)
    by_q_s2xq = collections.defaultdict(list)
    by_q_s2xc = collections.defaultdict(list)
    node_broken_filter = {}  # node sid -> BrokenGameDataFilter (reused by _S2E relays)

    counts = collections.Counter()

    for sid, lines, props, launchers, _conns in iter_quest_node_blocks(gamedata):
        nt = props.get("NodeType", "")
        qsid = props.get("QuestSID", "").strip()
        if not qsid or not nt:
            continue
        if only_sids is not None and sid not in only_sids:
            continue
        if (
            vanilla_quest_sids is not None
            and sid not in vanilla_quest_sids
            and qsid not in allow_mod_quests
        ):
            counts["mod_quest_skipped"] += 1
            continue
        bf = props.get("BrokenGameDataFilter", "").strip()
        rep = props.get("Repeatable", "").strip().lower() == "true"
        node_broken_filter[sid] = bf

        # S2Q / S2C (Journal & GlobalVariable)
        if nt in QUEST_TYPES:
            cmd = s2q_cmd(sid, props)
            by_q_s2q[qsid].append(
                observer_node(
                    f"{sid}_S2Q", qsid, launchers, cmd, repeatable=rep, broken_filter=bf
                )
            )
            by_q_s2c[qsid].append(strip_for_replay(sid, lines))
            counts["s2q"] += 1
        # S2SQ / S2SC (Scene — SetDialog only when StartForcedDialog=true)
        elif nt in SCENE_TYPES and (
            nt != "EQuestNodeType::SetDialog"
            or props.get("StartForcedDialog", "").strip().lower() == "true"
        ):
            by_q_s2sq[qsid].append(
                observer_node(
                    f"{sid}_S2Q",
                    qsid,
                    launchers,
                    f"s2q W {sid}",
                    repeatable=rep,
                    broken_filter=bf,
                )
            )
            by_q_s2sc[qsid].append(strip_for_replay(sid, lines))
            counts["s2sq"] += 1
        # S2XQ / S2XC (World)
        elif nt in WORLD_TYPES:
            by_q_s2xq[qsid].append(
                observer_node(
                    f"{sid}_S2Q",
                    qsid,
                    launchers,
                    f"s2q W {sid}",
                    repeatable=rep,
                    broken_filter=bf,
                )
            )
            by_q_s2xc[qsid].append(strip_for_replay(sid, lines))
            counts["s2xq"] += 1

    ftag = "zMod_" if only_sids is not None else ""

    def emit_family(mapping, prefix, hdr):
        """One merged .cfg per family (default) or one .cfg per key (--split-files)."""
        if split_files:
            for key, blocks in sorted(mapping.items()):
                safe = re.sub(r"[^A-Za-z0-9_.\-]", "_", key)
                write_text(
                    os.path.join(qnp_out, f"zzzzzz_{ftag}{prefix}_{safe}.cfg"),
                    f"// {hdr} ({key})\n" + "\n".join(blocks) + "\n",
                )
            return
        blocks = [b for key in sorted(mapping) for b in mapping[key]]
        if blocks:
            write_text(
                os.path.join(qnp_out, f"zzzzzz_{ftag}{prefix}.cfg"),
                f"// {hdr}\n" + "\n".join(blocks) + "\n",
            )

    emit_family(by_q_s2q, "S2Q", "NOLA quest observer (gen_pak.py)")
    emit_family(by_q_s2c, "S2C", "NOLA quest replay (gen_pak.py)")
    emit_family(by_q_s2sq, "S2SQ_scene", "NOLA scene observer (gen_pak.py)")
    emit_family(by_q_s2sc, "S2SC_scene", "NOLA scene replay (gen_pak.py)")
    emit_family(by_q_s2xq, "S2XQ_world", "NOLA world observer (gen_pak.py)")
    emit_family(by_q_s2xc, "S2XC_world", "NOLA world replay (gen_pak.py)")

    if only_sids is not None:
        nodes = sum(
            len(blocks)
            for mapping in (
                by_q_s2q,
                by_q_s2c,
                by_q_s2sq,
                by_q_s2sc,
                by_q_s2xq,
                by_q_s2xc,
            )
            for blocks in mapping.values()
        )
        return 0, counts, {"nodes": nodes, "files": 0, "static_sha16": ""}

    # 3. S2E from data/s2u_qevent.tsv
    by_q_s2e = collections.defaultdict(list)
    for r in read_tsv(os.path.join(data_dir, "s2u_qevent.tsv")):
        if len(r) < 4 or cell(r[0]) != "ev":
            continue
        esid = cell(r[1])
        w = cell(r[3]).split()
        qsid = w[0] if w else "GDEQ_Global"
        rep = len(w) >= 3 and w[2] == "1"
        by_q_s2e[qsid].append(
            observer_node(
                f"{esid}_S2E",
                qsid,
                conn_launcher(esid),
                f"s2q E {esid}",
                repeatable=rep,
                broken_filter=node_broken_filter.get(esid, ""),
            )
        )
        counts["s2e"] += 1
    emit_family(by_q_s2e, "S2E", "NOLA quest event relay (gen_pak.py)")

    # 4. S2QD from data/s2u_qdrop.tsv
    qd_blocks = []
    qd_sids = sorted(
        {
            cell(r[1])
            for r in read_tsv(os.path.join(data_dir, "s2u_qdrop.tsv"))
            if len(r) >= 2 and cell(r[0]) == "D"
        }
    )
    for s in qd_sids:
        for flag, val in (("0", "false"), ("1", "true")):
            qd_blocks.append(
                f"S2QD{flag}_{s} : struct.begin\n"
                f"   SID = S2QD{flag}_{s}\n"
                "   NodePrototypeVersion = 1\n"
                "   QuestSID = GDEQ_Global\n"
                "   NodeType = EQuestNodeType::SwitchQuestItemState\n"
                "   Repeatable = true\n"
                f"   ItemPrototypeSID = {s}\n"
                f"   QuestItem = {val}\n"
                "struct.end"
            )
    write_text(
        os.path.join(qnp_out, "zzzzzz_S2QD.cfg"),
        "// NOLA quest item drop toggle (gen_pak.py)\n" + "\n".join(qd_blocks) + "\n",
    )
    counts["s2qd"] = len(qd_blocks)

    # 5. S2QI from data/s2u_qitems.tsv (S minus norm)
    qi_rows = read_tsv(os.path.join(data_dir, "s2u_qitems.tsv"))
    qi_norm = {cell(r[1]) for r in qi_rows if len(r) >= 2 and cell(r[0]) == "norm"}
    qi_sids = sorted(
        {cell(r[1]) for r in qi_rows if len(r) >= 2 and cell(r[0]) == "S"} - qi_norm
    )
    qi_blocks = []
    for s in qi_sids:
        qi_blocks.append(
            f"S2QI_{s} : struct.begin\n"
            f"   SID = S2QI_{s}\n"
            "   NodePrototypeVersion = 1\n"
            "   QuestSID = GDEQ_Global\n"
            "   NodeType = EQuestNodeType::ItemRemove\n"
            "   Repeatable = true\n"
            "   TargetQuestGuid = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n"
            f"   ItemSID = {s}\n"
            "   ItemsCount = 999\n"
            "struct.end"
        )
    write_text(
        os.path.join(qnp_out, "zzzzzz_S2QI_Client.cfg"),
        "// NOLA quest item client remove (gen_pak.py)\n" + "\n".join(qi_blocks) + "\n",
    )
    counts["s2qi"] = len(qi_blocks)

    # 6. S2U_P and S2U_SA from data/loot_sids.tsv
    loot_sids = sorted(
        {
            r[2]
            for r in read_tsv(os.path.join(data_dir, "loot_sids.tsv"))
            if len(r) >= 3 and r[2]
        }
    )
    p_blocks, sa_blocks = [], []
    for item in loot_sids:
        for n in POW2_COUNTS:
            p_blocks.append(
                f"S2U_P_{item}_{n} : struct.begin\n"
                f"   SID = S2U_P_{item}_{n}\n"
                "   NodePrototypeVersion = 1\n"
                "   QuestSID = GDEQ_Global\n"
                "   NodeType = EQuestNodeType::ItemRemove\n"
                "   Repeatable = true\n"
                "   TargetQuestGuid = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n"
                f"   ItemSID = {item}\n"
                f"   ItemsCount = {n}\n"
                "struct.end"
            )
            sa_blocks.append(
                f"S2U_SA_{item}_{n} : struct.begin\n"
                f"   SID = S2U_SA_{item}_{n}\n"
                "   NodePrototypeVersion = 1\n"
                "   QuestSID = GDEQ_Global\n"
                "   NodeType = EQuestNodeType::ItemAdd\n"
                "   Repeatable = true\n"
                "   TargetQuestGuid = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n"
                f"   ItemSID = {item}\n"
                f"   ItemsCount = {n}\n"
                "   AddToPlayerStash = true\n"
                "struct.end"
            )
    write_text(
        os.path.join(qnp_out, "zzzzzz_S2U_Player.cfg"),
        "// NOLA item take-back, player (gen_pak.py)\n" + "\n".join(p_blocks) + "\n",
    )
    write_text(
        os.path.join(qnp_out, "zzzzzz_S2U_Stash.cfg"),
        "// NOLA shared stash add (gen_pak.py)\n" + "\n".join(sa_blocks) + "\n",
    )
    counts["s2u_p"] = len(p_blocks)
    counts["s2u_sa"] = len(sa_blocks)

    # 7. S2U_C and S2U_K from data/s2u_contk.tsv (+ region map from data/s2u_cont.tsv)
    guid_reg = {}
    for r in read_tsv(os.path.join(data_dir, "s2u_cont.tsv")):
        if len(r) >= 7:
            guid_reg[r[0]] = r[6] or "R00_00"
    by_reg_c = collections.defaultdict(list)
    by_reg_k = collections.defaultdict(list)
    for r in read_tsv(os.path.join(data_dir, "s2u_contk.tsv")):
        if len(r) < 6:
            continue
        guid = r[0]
        reg = guid_reg.get(guid, "R00_00")
        items = [x.strip() for x in r[5].split(",") if x.strip()]
        for item in items:
            by_reg_c[reg].append(
                f"S2U_C_{guid}_{item}_1 : struct.begin\n"
                f"   SID = S2U_C_{guid}_{item}_1\n"
                "   NodePrototypeVersion = 1\n"
                "   QuestSID = GDEQ_Global\n"
                "   NodeType = EQuestNodeType::ItemRemove\n"
                "   Repeatable = true\n"
                f"   TargetQuestGuid = {guid}\n"
                f"   ItemSID = {item}\n"
                "   ItemsCount = 1\n"
                "struct.end"
            )
            by_reg_k[reg].append(
                f"S2U_K_{guid}_{item}_1 : struct.begin\n"
                f"   SID = S2U_K_{guid}_{item}_1\n"
                "   NodePrototypeVersion = 1\n"
                "   QuestSID = GDEQ_Global\n"
                "   NodeType = EQuestNodeType::ItemAdd\n"
                "   Repeatable = true\n"
                f"   TargetQuestGuid = {guid}\n"
                f"   ItemSID = {item}\n"
                "   ItemsCount = 1\n"
                "   AddToPlayerStash = false\n"
                "struct.end"
            )
            counts["s2u_ck"] += 1
    emit_family(by_reg_c, "S2U_C1", "NOLA container remove (gen_pak.py)")
    emit_family(by_reg_k, "S2U_K1", "NOLA container add (gen_pak.py)")

    nodes_total = (
        sum(len(v) for v in by_q_s2q.values())
        + sum(len(v) for v in by_q_s2c.values())
        + sum(len(v) for v in by_q_s2sq.values())
        + sum(len(v) for v in by_q_s2sc.values())
        + sum(len(v) for v in by_q_s2xq.values())
        + sum(len(v) for v in by_q_s2xc.values())
        + sum(len(v) for v in by_q_s2e.values())
        + len(qd_blocks)
        + len(qi_blocks)
        + len(p_blocks)
        + len(sa_blocks)
        + sum(len(v) for v in by_reg_c.values())
        + sum(len(v) for v in by_reg_k.values())
    )

    # 8. Runtime pak metadata (schema, node/file counts, static prototype hash)
    entries = sum(len(fs) for _, _, fs in os.walk(stage_root))
    sha16 = static_dir_sha16(STATIC_DIR)
    write_text(
        os.path.join(stage_root, NOLA_META_REL),
        nola_pak_meta_text(nodes_total, entries + 1, sha16),
    )
    stats = {"nodes": nodes_total, "files": entries + 1, "static_sha16": sha16}
    return static_count, counts, stats


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def parse_mod_quests_file(path):
    """Read custom story QuestSIDs from a text file (1 QuestSID per non-empty non-# line)."""
    sids = set()
    with open(path, encoding="utf-8-sig") as fh:
        for raw in fh:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            if "#" in line:
                line = line.split("#", 1)[0].strip()
            if line:
                sids.add(line)
    return sids


def discover_mod_quests_files(mod_data_dir):
    """Return sorted list of mod_quests.txt paths under <mod_data_dir>/*/mod_quests.txt (and direct)."""
    found = []
    if not mod_data_dir or not os.path.isdir(mod_data_dir):
        return found
    direct = os.path.join(mod_data_dir, "mod_quests.txt")
    if os.path.isfile(direct):
        found.append(direct)
    for entry in sorted(os.listdir(mod_data_dir)):
        sub = os.path.join(mod_data_dir, entry)
        if os.path.isdir(sub):
            cand = os.path.join(sub, "mod_quests.txt")
            if os.path.isfile(cand):
                found.append(cand)
    return found


def parse_mod_meta_quest_text(text):
    """Read quest <QuestSID> mirror|local directives from mod_meta.tsv text."""
    mirror, local = set(), set()
    for raw in text.splitlines():
        line = raw.rstrip("\r\n")
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) < 3 or cols[0].strip() != "quest":
            continue
        qsid, mode = cols[1].strip(), cols[2].strip()
        if not qsid:
            continue
        if mode == "mirror":
            mirror.add(qsid)
            local.discard(qsid)
        elif mode == "local":
            local.add(qsid)
            mirror.discard(qsid)
    return mirror, local


def parse_mod_meta_quests(path):
    """Read quest <QuestSID> mirror|local directives from a mod_meta.tsv file."""
    with open(path, encoding="utf-8-sig") as fh:
        return parse_mod_meta_quest_text(fh.read())


def discover_mod_meta_files(mod_data_dir, extra_dirs=None):
    """Return sorted mod_meta.tsv paths under extra_dirs, mod_data_dir, and mod_data_dir/*/."""
    found = []
    seen = set()

    def add_if(p):
        norm = os.path.normcase(os.path.normpath(p))
        if norm not in seen and os.path.isfile(p):
            seen.add(norm)
            found.append(p)

    for d in extra_dirs or ():
        if d and os.path.isdir(d):
            add_if(os.path.join(d, "mod_meta.tsv"))
    if mod_data_dir and os.path.isdir(mod_data_dir):
        add_if(os.path.join(mod_data_dir, "mod_meta.tsv"))
        for entry in sorted(os.listdir(mod_data_dir)):
            sub = os.path.join(mod_data_dir, entry)
            if os.path.isdir(sub):
                add_if(os.path.join(sub, "mod_meta.tsv"))
    return found


def resolve_mod_meta_quests(
    mod_data_dir="",
    extra_meta_dirs=None,
    mods_dir="",
    repak=None,
    list_pak_fn=None,
    read_pak_file_fn=None,
    inpak_meta_texts=None,
):
    """Resolve net (mirror, local) quest SID sets across Layer 3a (in-pak NOLA/) then Layer 3b (mod_data/)."""
    mirror, local = set(), set()

    def apply_text(txt):
        m, loc = parse_mod_meta_quest_text(txt)
        for q in m:
            mirror.add(q)
            local.discard(q)
        for q in loc:
            local.add(q)
            mirror.discard(q)

    if inpak_meta_texts is None and mods_dir and os.path.isdir(mods_dir):
        sys.path.insert(0, TOOLS)
        import mod_overlay

        inpak_meta_texts = [
            txt
            for _, _, txt in mod_overlay.discover_inpak_mod_meta(
                mods_dir,
                repak=repak,
                list_pak_fn=list_pak_fn,
                read_pak_file_fn=read_pak_file_fn,
            )
        ]
    for txt in inpak_meta_texts or ():
        apply_text(txt)

    for fp in discover_mod_meta_files(mod_data_dir, extra_dirs=extra_meta_dirs):
        with open(fp, encoding="utf-8-sig") as fh:
            apply_text(fh.read())

    return mirror, local


def load_mod_quests(
    mod_quests_arg="off",
    mod_quests_files=None,
    mod_data_dir="",
    extra_meta_dirs=None,
    mods_dir="",
    repak=None,
    list_pak_fn=None,
    read_pak_file_fn=None,
    inpak_meta_texts=None,
):
    """Merge custom QuestSIDs from --mod-quests, mod_quests.txt, and L3a/L3b mod_meta.tsv."""
    sids = set()
    if mod_quests_arg and mod_quests_arg.strip().lower() != "off":
        sids.update(x.strip() for x in mod_quests_arg.split(",") if x.strip())
    for fp in mod_quests_files or []:
        if not os.path.isfile(fp):
            sys.exit("ERROR: --mod-quests-file not found: " + fp)
        sids.update(parse_mod_quests_file(fp))
    for fp in discover_mod_quests_files(mod_data_dir):
        sids.update(parse_mod_quests_file(fp))
    mirror, local = resolve_mod_meta_quests(
        mod_data_dir=mod_data_dir,
        extra_meta_dirs=extra_meta_dirs,
        mods_dir=mods_dir,
        repak=repak,
        list_pak_fn=list_pak_fn,
        read_pak_file_fn=read_pak_file_fn,
        inpak_meta_texts=inpak_meta_texts,
    )
    sids.update(mirror)
    sids.difference_update(local)
    return sids


_PAK_REQUIRED_TSVS = (
    "s2u_qevent.tsv",
    "s2u_qdrop.tsv",
    "s2u_qitems.tsv",
    "loot_sids.tsv",
    "s2u_cont.tsv",
    "s2u_contk.tsv",
)


def prepare_effective_data_dir(data_dir, work_dir):
    """If data_dir is a diff-only overlay missing vanilla TSVs, merge it over DATA_DIR in work_dir."""
    abs_data = os.path.abspath(data_dir)
    if all(os.path.isfile(os.path.join(abs_data, fn)) for fn in _PAK_REQUIRED_TSVS):
        return abs_data
    merged_data = os.path.join(work_dir, "eff_data")
    os.makedirs(merged_data, exist_ok=True)
    if os.path.isdir(DATA_DIR):
        for fn in os.listdir(DATA_DIR):
            src = os.path.join(DATA_DIR, fn)
            if os.path.isfile(src):
                shutil.copy2(src, os.path.join(merged_data, fn))
    if os.path.isdir(abs_data):
        for fn in os.listdir(abs_data):
            src = os.path.join(abs_data, fn)
            if os.path.isfile(src):
                shutil.copy2(src, os.path.join(merged_data, fn))
    return merged_data


def pack_stage(repak, stage, out):
    """Pack a staged GameLite tree into a V3/Zlib pak at `out` and print its hash."""
    r = subprocess.run(
        [
            repak,
            "pack",
            "-q",
            "--version",
            "V3",
            "--compression",
            "Zlib",
            "--mount-point",
            "../../../",
            stage,
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if r.returncode != 0:
        sys.exit("ERROR: repak pack failed:\n" + r.stderr + r.stdout)
    out_path = os.path.abspath(out)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    shutil.copy2(stage + ".pak", out_path)
    print(
        f"pak    {out_path} ({os.path.getsize(out_path)} bytes, sha256 {sha256_file(out_path)})"
    )


def base_gamedata(repak, game_dir):
    """Cached vanilla GameData decode; unpacks it from game_dir when absent."""
    cached = os.path.join(
        REPO, ".tools", "gamedata", "cfg", "Stalker2", "Content", "GameLite", "GameData"
    )
    if os.path.isdir(cached):
        return cached
    import refresh_gamedata

    return refresh_gamedata.unpack_and_decode(
        repak, game_dir, os.path.join(REPO, ".tools", "gamedata")
    )


def changed_quest_sids(gamedata, vanilla_gamedata):
    """SIDs of quest nodes that are new in, or differ from, the vanilla GameData."""
    vanilla = {
        sid: lines for sid, lines, *_ in iter_quest_node_blocks(vanilla_gamedata)
    }
    return {
        sid
        for sid, lines, *_ in iter_quest_node_blocks(gamedata)
        if vanilla.get(sid) != lines
    }


def new_relation_factions(gamedata, vanilla_gamedata):
    """Faction SIDs declared by the merged relation tables but absent from vanilla."""
    return faction_sids(relation_paths(gamedata)) - faction_sids(
        relation_paths(vanilla_gamedata)
    )


def relation_delta_text(factions):
    """Relation patch for mod factions: NolaPuppet and NolaCopy stay at 0 against each."""
    rows = [
        f"      {own}<->{f} = 0"
        for f in sorted(factions)
        for own in ("NolaPuppet", "NolaCopy")
    ]
    lines = [
        "Default : struct.begin {bpatch}",
        "   SID = Default",
        "   Relations : struct.begin {bpatch}",
        *rows,
        "   struct.end",
        "struct.end",
    ]
    return "\n".join(lines) + "\n"


def delta_meta_text(pak_sig, quest_input_sha16, nodes, factions):
    """Stalker2/Content/NOLA/mod_pak_meta.txt payload for the mod delta pak (sync skip key)."""
    return (
        f"pak_schema={PAK_SCHEMA}\n"
        "mod_delta=1\n"
        f"pak_sig={pak_sig}\n"
        f"quest_input_sha16={quest_input_sha16}\n"
        f"delta_nodes={nodes}\n"
        f"delta_factions={factions}\n"
    )


def generate_delta_stage(
    gamedata,
    vanilla_gamedata,
    stage_root,
    vanilla_quest_sids=None,
    allow_mod_quests=None,
    pak_sig="",
    quest_input_sha16="",
):
    """Stage only what vanilla lacks: changed or new quest nodes and new faction relations."""
    _, _, stats = generate_stage(
        gamedata,
        "",
        stage_root,
        vanilla_quest_sids=vanilla_quest_sids,
        allow_mod_quests=allow_mod_quests,
        only_sids=changed_quest_sids(gamedata, vanilla_gamedata),
    )
    nodes = stats["nodes"]
    factions = new_relation_factions(gamedata, vanilla_gamedata)
    if factions:
        write_text(
            os.path.join(
                stage_root, GAMEDATA_REL, "RelationPrototypes", DELTA_RELATION_NAME
            ),
            relation_delta_text(factions),
        )
    if nodes or factions:
        write_text(
            os.path.join(stage_root, MOD_META_REL),
            delta_meta_text(pak_sig, quest_input_sha16, nodes, len(factions)),
        )
    return nodes, len(factions)


def main():
    ap = argparse.ArgumentParser(
        description="Generate zzzzzz_Nola_P.pak from GameData configs + data/*.tsv + paksrc/static."
    )
    ap.add_argument("--game-dir", default=os.environ.get("S2_GAME_DIR", DEFAULT_GAME))
    ap.add_argument(
        "--gamedata",
        "--game-data",
        dest="gamedata",
        default="",
        help="Decoded GameData folder (defaults to .tools/gamedata/cfg/.../GameData)",
    )
    ap.add_argument(
        "--mods-dir",
        default="",
        help="Optional third-party ~mods directory (uses merged GameData + filters new mod quests)",
    )
    ap.add_argument(
        "--mod-quests",
        default="off",
        help="Brand-new modded QuestSIDs to mirror: 'off' (default) or comma-separated QuestSID allowlist",
    )
    ap.add_argument(
        "--mod-quests-file",
        action="append",
        default=[],
        help="Optional text file listing custom QuestSIDs (1 per non-empty non-# line; repeatable)",
    )
    ap.add_argument(
        "--mod-data-dir",
        default="",
        help="Optional mod_data directory to scan <mod_data_dir>/*/mod_quests.txt for custom QuestSIDs",
    )
    ap.add_argument("--data", default=DATA_DIR)
    ap.add_argument("--out", default=os.path.join(REPO, "dist", "zzzzzz_Nola_P.pak"))
    ap.add_argument("--skip-verify", action="store_true")
    ap.add_argument("--skip-bad-bin", action="store_true")
    ap.add_argument(
        "--split-files",
        action="store_true",
        help="Emit one .cfg per quest/region instead of one merged .cfg per node family",
    )
    ap.add_argument(
        "--delta-out",
        default="",
        help="Write the mod delta pak (quest nodes and faction relations absent from vanilla) to this path; no file is written when the delta is empty",
    )
    ap.add_argument(
        "--vanilla-gamedata",
        default="",
        help="Vanilla decoded GameData to diff against (defaults to the cached base decode)",
    )
    ap.add_argument(
        "--pak-sig",
        default="",
        help="Mod pak-set signature stamped into mod_pak_meta.txt",
    )
    ap.add_argument(
        "--quest-input-sha16",
        default="",
        help="Delta input hash stamped into mod_pak_meta.txt",
    )
    a = ap.parse_args()

    sys.path.insert(0, TOOLS)
    import repak_bootstrap

    repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))

    gd = a.gamedata
    vanilla_q_sids = None
    allow_mod_quests = load_mod_quests(
        mod_quests_arg=a.mod_quests,
        mod_quests_files=a.mod_quests_file,
        mod_data_dir=a.mod_data_dir,
        extra_meta_dirs=[a.data] if a.data else None,
        mods_dir=a.mods_dir,
        repak=repak,
    )
    if allow_mod_quests:
        print(
            "Allowing {} custom mod QuestSID(s): {}".format(
                len(allow_mod_quests), ", ".join(sorted(allow_mod_quests)[:10])
            )
        )

    if a.mods_dir:
        merged_gd = os.path.join(REPO, ".tools", "gamedata", "merged", "GameData")
        if not gd:
            base_gd = (
                os.path.abspath(a.vanilla_gamedata)
                if a.vanilla_gamedata
                else base_gamedata(repak, a.game_dir)
            )
            import mod_overlay

            mod_overlay.merge_mods_into_gamedata(
                base_gd,
                a.mods_dir,
                out_gamedata=merged_gd,
                dry_run=False,
                skip_bad_bin=a.skip_bad_bin,
            )
            gd = merged_gd
    elif not gd:
        cached = os.path.join(
            REPO,
            ".tools",
            "gamedata",
            "cfg",
            "Stalker2",
            "Content",
            "GameLite",
            "GameData",
        )
        if os.path.isdir(cached):
            gd = cached
        else:
            import refresh_gamedata

            gd = refresh_gamedata.unpack_and_decode(
                repak, a.game_dir, os.path.join(REPO, ".tools", "gamedata")
            )

    for cand in (
        os.path.join(os.path.dirname(os.path.abspath(gd)), "vanilla_quest_sids.txt"),
        os.path.join(os.path.abspath(a.data), "vanilla_quest_sids.txt"),
    ):
        if os.path.isfile(cand):
            with open(cand, encoding="utf-8") as fh:
                vanilla_q_sids = {ln.strip() for ln in fh if ln.strip()}
            break

    work = tempfile.mkdtemp(prefix="nola_pak_")
    try:
        if a.delta_out:
            vanilla_gd = (
                os.path.abspath(a.vanilla_gamedata)
                if a.vanilla_gamedata
                else base_gamedata(repak, a.game_dir)
            )
            stage = os.path.join(work, "zzzzzz_Nola_zMod_P")
            os.makedirs(stage)
            nodes, factions = generate_delta_stage(
                gd,
                vanilla_gd,
                stage,
                vanilla_quest_sids=vanilla_q_sids,
                allow_mod_quests=allow_mod_quests,
                pak_sig=a.pak_sig,
                quest_input_sha16=a.quest_input_sha16,
            )
            out_path = os.path.abspath(a.delta_out)
            if not nodes and not factions:
                if os.path.isfile(out_path):
                    os.remove(out_path)
                print("delta  0 quest node(s), 0 faction(s): no pak written")
                return
            print(f"Staged delta: {nodes} quest node(s), {factions} faction(s)")
            pack_stage(repak, stage, out_path)
            return
        eff_data = prepare_effective_data_dir(a.data, work)
        stage = os.path.join(work, "zzzzzz_Nola_P")
        os.makedirs(stage)
        st_n, counts, stats = generate_stage(
            gd,
            eff_data,
            stage,
            vanilla_quest_sids=vanilla_q_sids,
            allow_mod_quests=allow_mod_quests,
            split_files=a.split_files,
        )
        print(
            "Staged {} static cfgs, {} pak entries, {} nodes: {}".format(
                st_n, stats["files"], stats["nodes"], dict(sorted(counts.items()))
            )
        )

        if not a.skip_verify:
            sys.path.insert(0, os.path.join(REPO, "tools"))
            import check_pak_nodes

            nodes, fails, info = check_pak_nodes.check_tree([stage], eff_data)
            for ln in info:
                print("  " + ln)
            if fails:
                for ln in fails:
                    print("  " + ln)
                sys.exit(f"ERROR: check_pak_nodes failed ({len(fails)} failures)")
            print(f"PASS: check_pak_nodes ({len(nodes)} total nodes verified)")

        pack_stage(repak, stage, a.out)
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
