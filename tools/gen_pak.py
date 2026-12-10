"""Generate zzzzzz_Nola_P.pak from decoded STALKER 2 GameData configs, data/*.tsv, and paksrc/static/.

Merges all 7 handcrafted NOLA prototypes (including NolaNpcCopy/NolaCopy) and all generated
QuestNodePrototypes (S2Q/S2C, S2SQ/S2SC, S2XQ/S2XC, S2P, S2E, S2U, S2QD, S2QI) into a single
UE5 V3 pak using trumank's repak CLI, then verifies every required node family with
modwork/s2coop/tools/check_pak_nodes.py.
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


def iter_quest_node_blocks(gamedata):
    """Yield (sid, raw_lines, props, launchers_block, conn_targets) from QuestNodePrototypes."""
    cands = []
    qnp_dir = os.path.join(gamedata, "QuestNodePrototypes")
    qnp_mono = os.path.join(gamedata, "QuestNodePrototypes.cfg")
    if os.path.isdir(qnp_dir):
        for r, _, fs in os.walk(qnp_dir):
            for f in sorted(fs):
                if f.lower().endswith(".cfg"):
                    cands.append(os.path.join(r, f))
    if os.path.isfile(qnp_mono):
        cands.append(qnp_mono)
    # Also include DLC QuestNodePrototypes next to GameData (../DLCGameData/*/QuestNodePrototypes.cfg)
    gl_root = os.path.dirname(gamedata)
    dlc_root = os.path.join(gl_root, "DLCGameData")
    if os.path.isdir(dlc_root):
        for r, _, fs in os.walk(dlc_root):
            for f in sorted(fs):
                if f.lower() == "questnodeprototypes.cfg":
                    cands.append(os.path.join(r, f))
    if not cands:
        sys.exit("ERROR: no QuestNodePrototypes found under " + gamedata)

    seen_sids = set()
    for path in cands:
        with open(path, encoding="utf-8-sig", errors="replace") as fh:
            depth = 0
            cur_sid = None
            cur_lines = []
            for raw in fh:
                ln = raw.rstrip("\r\n")
                t = ln.strip()
                if depth == 0:
                    m = TOP_RE.match(t)
                    if m:
                        cur_sid = m.group(1)
                        cur_lines = [ln]
                        depth = 1
                    continue
                cur_lines.append(ln)
                if t.endswith("struct.begin"):
                    depth += 1
                elif t == "struct.end":
                    depth -= 1
                    if depth == 0:
                        if cur_sid and cur_sid not in seen_sids:
                            seen_sids.add(cur_sid)
                            yield parse_node_block(cur_sid, cur_lines)
                        cur_sid = None
                        cur_lines = []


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
            if t.endswith("struct.begin"):
                depth += 1
                if depth == l_depth + 3:
                    in_conn = True
                    c_sid = ""
                    c_name = ""
            elif t == "struct.end":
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
        if t.endswith("struct.begin"):
            depth += 1
        elif t == "struct.end":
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
    }

    for ln in lines[1:-1]:
        t = ln.strip()
        if skip_depth:
            if t.endswith("struct.begin"):
                depth += 1
            elif t == "struct.end":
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
        if t.endswith("struct.begin"):
            depth += 1
        elif t == "struct.end":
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


def generate_stage(
    gamedata, data_dir, stage_root, vanilla_quest_sids=None, allow_mod_quests=None
):
    gd_out = os.path.join(stage_root, GAMEDATA_REL)
    qnp_out = os.path.join(gd_out, "QuestNodePrototypes")
    os.makedirs(qnp_out, exist_ok=True)
    allow_mod_quests = allow_mod_quests or set()

    # 1. Copy static NOLA prototypes (avatar, puppet, downed, npccopy, relation)
    static_count = 0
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

    # 2. Scan all decoded stock QuestNodePrototypes
    by_q_s2q = collections.defaultdict(list)
    by_q_s2c = collections.defaultdict(list)
    by_q_s2sq = collections.defaultdict(list)
    by_q_s2sc = collections.defaultdict(list)
    by_q_s2xq = collections.defaultdict(list)
    by_q_s2xc = collections.defaultdict(list)
    by_q_s2p = collections.defaultdict(list)

    dialog_nodes = {}  # sid -> quest_sid
    dialog_pins = collections.defaultdict(
        list
    )  # dialog_sid -> ordered unique pin names
    dialog_pin_seen = collections.defaultdict(set)

    counts = collections.Counter()

    for sid, lines, props, launchers, conns in iter_quest_node_blocks(gamedata):
        nt = props.get("NodeType", "")
        qsid = props.get("QuestSID", "").strip()
        if not qsid or not nt:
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

        for c_sid, c_name in conns:
            if c_name:
                if c_name not in dialog_pin_seen[c_sid]:
                    dialog_pin_seen[c_sid].add(c_name)
                    dialog_pins[c_sid].append(c_name)

        if nt == "EQuestNodeType::SetDialog":
            dialog_nodes[sid] = qsid

        # S2Q / S2C (Journal & GlobalVariable)
        observed = False
        if nt in QUEST_TYPES:
            cmd = s2q_cmd(sid, props)
            by_q_s2q[qsid].append(
                observer_node(
                    f"{sid}_S2Q", qsid, launchers, cmd, repeatable=rep, broken_filter=bf
                )
            )
            by_q_s2c[qsid].append(strip_for_replay(sid, lines))
            counts["s2q"] += 1
            observed = True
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
            observed = True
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
            observed = True

        # S2P L (quest pick observer on observed nodes with launchers)
        if observed and conns:
            by_q_s2p[qsid].append(
                observer_node(
                    f"{sid}_S2L",
                    qsid,
                    launchers,
                    f"s2q L {sid}",
                    repeatable=rep,
                    broken_filter=bf,
                )
            )
            counts["s2p_l"] += 1

    # S2P D (dialog branch observers for SetDialog output pins)
    for dsid, qsid in sorted(dialog_nodes.items()):
        pins = dialog_pins.get(dsid, [])
        for idx, pname in enumerate(pins, 1):
            by_q_s2p[qsid].append(
                observer_node(
                    f"{dsid}_S2D{idx}",
                    qsid,
                    conn_launcher(dsid, pname),
                    f"s2q D {dsid} {idx}",
                )
            )
            counts["s2p_d"] += 1

    def flush_group(mapping, prefix, hdr):
        for qsid, blocks in sorted(mapping.items()):
            safe_q = re.sub(r"[^A-Za-z0-9_.\-]", "_", qsid)
            write_text(
                os.path.join(qnp_out, f"zzzzzz_{prefix}_{safe_q}.cfg"),
                f"// {hdr} ({qsid})\n" + "\n".join(blocks) + "\n",
            )

    flush_group(by_q_s2q, "S2Q", "NOLA quest observer (gen_pak.py)")
    flush_group(by_q_s2c, "S2C", "NOLA quest replay (gen_pak.py)")
    flush_group(by_q_s2sq, "S2SQ_scene", "NOLA scene observer (gen_pak.py)")
    flush_group(by_q_s2sc, "S2SC_scene", "NOLA scene replay (gen_pak.py)")
    flush_group(by_q_s2xq, "S2XQ_world", "NOLA world observer (gen_pak.py)")
    flush_group(by_q_s2xc, "S2XC_world", "NOLA world replay (gen_pak.py)")
    flush_group(by_q_s2p, "S2P", "NOLA quest/dialog pick observer (gen_pak.py)")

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
            )
        )
        counts["s2e"] += 1
    flush_group(by_q_s2e, "S2E", "NOLA quest event relay (gen_pak.py)")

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
    for reg, blocks in sorted(by_reg_c.items()):
        write_text(
            os.path.join(qnp_out, f"zzzzzz_S2U_C1_{reg}.cfg"),
            f"// NOLA container remove {reg} (gen_pak.py)\n" + "\n".join(blocks) + "\n",
        )
    for reg, blocks in sorted(by_reg_k.items()):
        write_text(
            os.path.join(qnp_out, f"zzzzzz_S2U_K1_{reg}.cfg"),
            f"// NOLA container add {reg} (gen_pak.py)\n" + "\n".join(blocks) + "\n",
        )

    return static_count, counts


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
            "Allowing %d custom mod QuestSID(s): %s"
            % (len(allow_mod_quests), ", ".join(sorted(allow_mod_quests)[:10]))
        )

    if a.mods_dir:
        merged_gd = os.path.join(REPO, ".tools", "gamedata", "merged", "GameData")
        if not gd:
            base_gd = os.path.join(
                REPO,
                ".tools",
                "gamedata",
                "cfg",
                "Stalker2",
                "Content",
                "GameLite",
                "GameData",
            )
            if not os.path.isdir(base_gd):
                import refresh_gamedata

                base_gd = refresh_gamedata.unpack_and_decode(
                    repak, a.game_dir, os.path.join(REPO, ".tools", "gamedata")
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
        eff_data = prepare_effective_data_dir(a.data, work)
        stage = os.path.join(work, "zzzzzz_Nola_P")
        os.makedirs(stage)
        st_n, counts = generate_stage(
            gd,
            eff_data,
            stage,
            vanilla_quest_sids=vanilla_q_sids,
            allow_mod_quests=allow_mod_quests,
        )
        print(
            "Staged %d static cfgs + nodes: %s" % (st_n, dict(sorted(counts.items())))
        )

        if not a.skip_verify:
            sys.path.insert(0, os.path.join(REPO, "modwork", "s2coop", "tools"))
            import check_pak_nodes

            nodes, fails, info = check_pak_nodes.check_tree([stage], eff_data)
            for ln in info:
                print("  " + ln)
            if fails:
                for ln in fails:
                    print("  " + ln)
                sys.exit("ERROR: check_pak_nodes failed (%d failures)" % len(fails))
            print("PASS: check_pak_nodes (%d total nodes verified)" % len(nodes))

        r = subprocess.run(
            [
                repak,
                "pack",
                "-q",
                "--version",
                "V3",
                "--mount-point",
                "../../../",
                stage,
            ],
            capture_output=True,
            text=True,
        )
        if r.returncode != 0:
            sys.exit("ERROR: repak pack failed:\n" + r.stderr + r.stdout)

        built = stage + ".pak"
        out_path = os.path.abspath(a.out)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        shutil.copy2(built, out_path)
        print(
            "pak    %s (%d bytes, sha256 %s)"
            % (out_path, os.path.getsize(out_path), sha256_file(out_path))
        )
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
