#!/usr/bin/env python3
"""Generate row-level minimal NOLA compatibility patches from third-party mod .pak/.utoc files.

Features:
  - Scans UE5.5 .utoc v8 FIoDirectoryIndexResource (UTF-8, zero .ucas Oodle decode)
    and AssetRegistry.bin (LoadNameBatch) for UModWorldSubsystem, AnimSequence,
    AnimMontage, and BP_AI_* classes.
  - Unpacks .cfg/.cfg.bin from --mod-pak (+ optional --dep-pak) via repak + bin2cfg,
    runs NOLA generators against vanilla GameData when available, and emits strictly
    row-level minimal diffs matching src/s2x_overlay_logic.h schema_for().
  - Scaffolds & validates pup_actions.tsv (7-col v2: blank slot auto-hashes to
    z<4 base36>, explicit legacy x/y slots kept), pup_wreload_anim.tsv,
    pup_wshot_anim.tsv, mod_meta.tsv, and nat_classes.tsv.
  - Writes loose patch files or packs companion Pak V11 (--pack-into) / --in-place.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
REPO_DATA = os.path.join(REPO, "data")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import refresh_gamedata

DENY_TABLES = frozenset(
    (
        "flags.tsv",
        "flags_tsv",
        "mc_tags.tsv",
        "mc_tags_tsv",
        "nola_runtime.tsv",
        "nola_runtime_tsv",
    )
)

D1_EAV_TABLES = frozenset(
    (
        "weapons_main.tsv",
        "diff_weapon_mult_main.tsv",
        "revive_heal.tsv",
        "revive_dot.tsv",
        "revive_immune.tsv",
        "s2u_choice.tsv",
        "nat_classes.tsv",
        "nat_abilities.tsv",
        "s2u_cine.tsv",
        "s2u_actions.tsv",
        "s2u_anomaly.tsv",
        "s2u_destruct.tsv",
        "s2u_wshot.tsv",
        "s2u_qevent.tsv",
        "s2u_qdrop.tsv",
    )
)

KEYED_1_NOHDR = frozenset(
    (
        "pup_armor_gen.tsv",
        "s2u_cont.tsv",
        "s2u_contk.tsv",
        "s2u_lootsp.tsv",
        "s2u_equip.tsv",
        "s2u_kit.tsv",
        "s2u_qcatch.tsv",
        "s2u_trade.tsv",
        "s2u_triggers.tsv",
        "s2u_lockbrk.tsv",
        "s2u_hubs.tsv",
    )
)

KEYED_1_HDR = frozenset(
    (
        "s2u_drop.tsv",
        "s2u_qshare.tsv",
        "s2u_detector.tsv",
        "pup_wshot_anim.tsv",
        "pup_wreload_anim.tsv",
    )
)

KEYED_2_HDR = frozenset(("pup_actions.tsv", "s2u_qspeaker.tsv"))

KEYED_2_NOHDR = frozenset(
    (
        "qmute_client.txt",
        "s2u_b164.tsv",
        "s2u_qbranch.tsv",
        "mod_meta.tsv",
    )
)

LINE_SET_TABLES = frozenset(("s2c_skip.txt", "s2u_questitems.txt"))
APPEND_INDEXED_TABLES = frozenset(("loot_sids.tsv", "s2u_vendor.tsv"))

PUP_ACTIONS_HDR = "match\tfam\ttarget\tslot\tdur\tmode\tlayer"
PUP_ACTIONS_HDR_LEGACY = "match\tfam\ttarget\tslot\tdur"
PUP_WRELOAD_HDR = "skel\tchr\twpn\tadd\tlen\trate"
PUP_WSHOT_HDR = "skel\tchr\tadd\tlen\trate\twpn\tbi\tbo"

_SLOT_RE = re.compile(r"^(?:[xy][0-9a-z]|z[0-9a-z]{4})$")
_1P_CLIP_RE = re.compile(r"(?:^as_fp_|(?:^|[_/.\-])fp[_/.\-])", re.IGNORECASE)


def _mont_key(stem: str) -> str:
    """Normalize a montage asset stem for 3P clip pairing (mg_/pg_mg_/am_ prefixes dropped)."""
    low = stem.lower()
    for pre in ("pg_mg_", "mg_", "am_"):
        if low.startswith(pre):
            return low[len(pre) :]
    return low


def _clip_key(ue: str) -> str:
    low = ue.rsplit(".", 1)[-1].lower()
    return low.removeprefix("as_tp_")


def _pair_tp_clip(key: str, tp_clips: list[str]) -> str:
    """Pick the mod's own 3P AS_tp_* clip for a montage key; short keys never substring match."""
    if not key:
        return ""
    ordered = sorted(tp_clips)
    for c in ordered:
        if _clip_key(c) == key:
            return c
    if len(key) < 4:
        return ""
    for c in ordered:
        ck = _clip_key(c)
        if key in ck or ck in key:
            return c
    return ""


_UTOC_MAGIC = b"-==--==--==--==-"
_SAFE_NAME_RE = re.compile(r"^[A-Za-z0-9_.-]{1,64}$")


def schema_for(table_name: str) -> tuple[str, int, bool]:
    """Mirror src/s2x_overlay_logic.h schema_for() -> (mode, key_cols, has_header)."""
    low = table_name.lower()
    if low in DENY_TABLES:
        return ("deny", 0, False)
    if low in D1_EAV_TABLES:
        return ("d1_eav", 0, True)
    if low in KEYED_1_NOHDR:
        return ("keyed_tsv", 1, False)
    if low in KEYED_1_HDR:
        return ("keyed_tsv", 1, True)
    if low in KEYED_2_HDR:
        return ("keyed_tsv", 2, True)
    if low in KEYED_2_NOHDR:
        return ("keyed_tsv", 2, False)
    if low in LINE_SET_TABLES:
        return ("line_set", 0, False)
    if low in APPEND_INDEXED_TABLES:
        return ("append_indexed", 0, True)
    return ("full_replace", 0, False)


def _norm_lines(text: str) -> list[str]:
    text = text.removeprefix("\ufeff")
    return text.replace("\r\n", "\n").replace("\r", "\n").split("\n")


def _nonempty_lines(text: str) -> list[str]:
    return [
        ln for ln in _norm_lines(text) if ln.strip() and not ln.lstrip().startswith("#")
    ]


def _diff_d1_eav(base_text: str, mod_text: str) -> str | None:
    def parse(txt: str):
        hdr = None
        rows: dict[tuple[str, ...], tuple[str, str]] = {}
        order: list[tuple[str, ...]] = []
        for ln in _nonempty_lines(txt):
            cols = ln.split("\t")
            if (
                hdr is None
                and len(cols) >= 3
                and cols[0] == "k1"
                and cols[-2] == "t"
                and cols[-1] == "v"
            ):
                hdr = cols
                continue
            if len(cols) < 3:
                continue
            ks: list[str] = []
            for cell in cols[:-2]:
                if not cell:
                    break
                ks.append(cell)
            if not ks:
                continue
            key = tuple(ks)
            if key not in rows:
                order.append(key)
            rows[key] = (cols[-2], cols[-1])
        return hdr, rows, order

    bhdr, brows, border = parse(base_text)
    mhdr, mrows, morder = parse(mod_text)
    max_k = max(
        [len(mhdr) - 2 if mhdr else 0, len(bhdr) - 2 if bhdr else 0]
        + [len(k) for k in mrows]
        + [len(k) for k in brows]
    )
    hdr = [f"k{i}" for i in range(1, max(1, max_k) + 1)] + ["t", "v"]

    deleted = [k for k in border if k not in mrows]
    deleted_set = set(deleted)

    def shadowed_by_deleted(k: tuple[str, ...]) -> bool:
        return any(len(k) >= len(tk) and k[: len(tk)] == tk for tk in deleted_set)

    out: list[str] = ["-" + "\t".join(k) for k in deleted]
    for k in morder:
        if k not in brows or brows[k] != mrows[k] or shadowed_by_deleted(k):
            t, v = mrows[k]
            pad = [""] * (max(1, max_k) - len(k))
            out.append("\t".join([*k, *pad, t, v]))
    if not out:
        return None
    return "\t".join(hdr) + "\n" + "\n".join(out) + "\n"


def _diff_keyed_tsv(
    base_text: str, mod_text: str, key_cols: int, has_header: bool
) -> str | None:
    def parse(txt: str):
        hdr = None
        rows: dict[tuple[str, ...], str] = {}
        order: list[tuple[str, ...]] = []
        first = True
        for ln in _nonempty_lines(txt):
            if first and has_header:
                first = False
                hdr = ln
                continue
            first = False
            cols = ln.split("\t")
            if len(cols) < key_cols:
                continue
            key = tuple(cols[:key_cols])
            if key not in rows:
                order.append(key)
            rows[key] = ln
        return hdr, rows, order

    bhdr, brows, border = parse(base_text)
    mhdr, mrows, morder = parse(mod_text)
    out: list[str] = []
    for k in morder:
        if k not in brows or brows[k] != mrows[k]:
            out.append(mrows[k])
    for k in border:
        if k not in mrows:
            out.append("-" + "\t".join(k))
    if not out:
        return None
    hdr = mhdr or bhdr
    if has_header and hdr:
        return hdr + "\n" + "\n".join(out) + "\n"
    return "\n".join(out) + "\n"


def _diff_line_set(base_text: str, mod_text: str) -> str | None:
    base_lines = _nonempty_lines(base_text)
    mod_lines = _nonempty_lines(mod_text)
    bset = set(base_lines)
    mset = set(mod_lines)
    out = [ln for ln in mod_lines if ln not in bset]
    out.extend(f"-{ln}" for ln in base_lines if ln not in mset)
    if not out:
        return None
    return "\n".join(out) + "\n"


def _diff_append_indexed(base_text: str, mod_text: str) -> str | None:
    def parse_table(txt: str):
        hdr = None
        is_srows = False
        vals: list[str] = []
        seen: set[str] = set()
        srows_groups: list[tuple[str, list[tuple[str, ...]]]] = []
        srows_map: dict[str, list[tuple[str, ...]]] = {}
        for ln in _nonempty_lines(txt):
            cols = ln.split("\t")
            if (
                hdr is None
                and len(cols) >= 3
                and cols[0] == "k1"
                and cols[-2] == "t"
                and cols[-1] == "v"
            ):
                hdr = ln
                continue
            if len(cols) >= 5 and cols[0] == "sn":
                is_srows = True
                continue
            if len(cols) >= 5 and cols[0] == "srows":
                is_srows = True
                gid = cols[1]
                row_sig = tuple(cols[2:])
                if gid not in srows_map:
                    srows_map[gid] = []
                    srows_groups.append((gid, srows_map[gid]))
                srows_map[gid].append(row_sig)
                continue
            if len(cols) == 3 and cols[0].startswith("i"):
                v = cols[-1]
            elif len(cols) == 1:
                v = cols[0]
            else:
                continue
            if v and v not in seen:
                seen.add(v)
                vals.append(v)
        return hdr, is_srows, vals, seen, srows_groups

    bhdr, b_srows, _bvals, bset, bgroups = parse_table(base_text)
    mhdr, m_srows, mvals, mset, mgroups = parse_table(mod_text)

    if b_srows or m_srows:
        b_sigs = [tuple(sig) for _, sig in bgroups]
        m_sigs = [tuple(sig) for _, sig in mgroups]
        if b_sigs == m_sigs:
            return None
        b_sig_set = set(b_sigs)
        m_sig_set = set(m_sigs)
        if not b_sig_set.issubset(m_sig_set):
            norm_mod = "\n".join(_nonempty_lines(mod_text)).strip()
            return f"#replace\n{norm_mod}\n" if norm_mod else "#replace\n"
        added_groups = [
            (gid, sig) for gid, sig in mgroups if tuple(sig) not in b_sig_set
        ]
        if not added_groups:
            return None
        hdr = mhdr or bhdr or "k1\tk2\tk3\tt\tv"
        out = [hdr]
        for idx, (_gid, sig) in enumerate(added_groups, 1):
            for rest in sig:
                out.append("\t".join(["srows", f"i{idx}", *rest]))
        return "\n".join(out) + "\n"

    if not bset.issubset(mset):
        norm_mod = "\n".join(_nonempty_lines(mod_text)).strip()
        return f"#replace\n{norm_mod}\n" if norm_mod else "#replace\n"
    added = [v for v in mvals if v not in bset]
    if not added:
        return None
    return "\n".join(added) + "\n"


def diff_table_rows(table_name: str, base_text: str, mod_text: str) -> str | None:
    """Return minimal row-level overlay text for table_name, or None if unchanged/denied."""
    mode, key_cols, has_header = schema_for(table_name)
    if mode == "deny":
        return None
    if mode == "d1_eav":
        return _diff_d1_eav(base_text, mod_text)
    if mode == "keyed_tsv":
        return _diff_keyed_tsv(base_text, mod_text, key_cols, has_header)
    if mode == "line_set":
        return _diff_line_set(base_text, mod_text)
    if mode == "append_indexed":
        return _diff_append_indexed(base_text, mod_text)
    # full_replace
    b_norm = "\n".join(_norm_lines(base_text)).strip()
    m_norm = "\n".join(_norm_lines(mod_text)).strip()
    if not m_norm or b_norm == m_norm:
        return None
    return mod_text.replace("\r\n", "\n").rstrip("\n") + "\n"


def _read_fstr(buf: bytes, pos: int) -> tuple[str, int]:
    (n,) = struct.unpack_from("<i", buf, pos)
    pos += 4
    if n == 0:
        return "", pos
    if n > 0:
        s = buf[pos : pos + n].rstrip(b"\x00").decode("utf-8", "replace")
        return s, pos + n
    cnt = -n
    s = buf[pos : pos + cnt * 2].decode("utf-16-le", "replace").rstrip("\x00")
    return s, pos + cnt * 2


def parse_utoc_directory(utoc_path: str) -> tuple[str, list[str]]:
    """Parse UE 5.5 FIoStoreTocHeader (Version=8) and unencrypted UTF-8 FIoDirectoryIndexResource."""
    with open(utoc_path, "rb") as fh:
        data = fh.read()
    if len(data) < 144 or data[:16] != _UTOC_MAGIC:
        return "", []
    (
        ver,
        hdr_sz,
        entry_cnt,
        blk_cnt,
        blk_sz,
        meth_cnt,
        meth_len,
        _comp_blk_sz,
        dir_sz,
        _part_cnt,
    ) = struct.unpack_from("<B3xIIIIIIIII", data, 16)
    if ver != 8 or hdr_sz < 144 or dir_sz == 0:
        return "", []
    cont_flags = data[80]
    if (cont_flags & 2) != 0 or (cont_flags & 4) != 0:
        return "", []  # Encrypted / Signed (signature blocks shift the index)
    (seed_cnt,) = struct.unpack_from("<I", data, 84)
    (without_hash_cnt,) = struct.unpack_from("<I", data, 96)
    doff = (
        hdr_sz
        + entry_cnt * 12
        + entry_cnt * 10
        + seed_cnt * 4
        + without_hash_cnt * 4
        + blk_cnt * blk_sz
        + meth_cnt * meth_len
    )
    if doff + dir_sz > len(data):
        return "", []
    db = data[doff : doff + dir_sz]
    pos = 0
    mount, pos = _read_fstr(db, pos)
    (dir_cnt,) = struct.unpack_from("<I", db, pos)
    pos += 4
    dirs = [struct.unpack_from("<IIII", db, pos + i * 16) for i in range(dir_cnt)]
    pos += dir_cnt * 16
    (file_cnt,) = struct.unpack_from("<I", db, pos)
    pos += 4
    files = [struct.unpack_from("<III", db, pos + i * 12) for i in range(file_cnt)]
    pos += file_cnt * 12
    (str_cnt,) = struct.unpack_from("<I", db, pos)
    pos += 4
    strs: list[str] = []
    for _ in range(str_cnt):
        s, pos = _read_fstr(db, pos)
        strs.append(s)

    out: list[str] = []
    mount_clean = mount.rstrip("/")

    if dirs:
        seen_dirs: set[int] = set()
        seen_files: set[int] = set()
        stack: list[tuple[int, str]] = [(0, "")]
        while stack:
            didx, prefix = stack.pop()
            while didx != 0xFFFFFFFF and didx < len(dirs) and didx not in seen_dirs:
                seen_dirs.add(didx)
                name_i, first_child, next_sib, first_file = dirs[didx]
                dname = (
                    strs[name_i] if name_i != 0xFFFFFFFF and name_i < len(strs) else ""
                )
                cur = f"{prefix}{dname}/" if dname else prefix
                fi = first_file
                while fi != 0xFFFFFFFF and fi < len(files) and fi not in seen_files:
                    seen_files.add(fi)
                    fn_i, next_f, _ = files[fi]
                    fname = strs[fn_i] if fn_i < len(strs) else ""
                    if fname:
                        out.append(f"{mount_clean}/{cur.lstrip('/')}{fname}")
                    fi = next_f
                if (
                    first_child != 0xFFFFFFFF
                    and first_child < len(dirs)
                    and first_child not in seen_dirs
                ):
                    stack.append((first_child, cur))
                didx = next_sib

    return mount, sorted(out)


def parse_asset_registry_names(raw: bytes) -> list[str]:
    """Extract UE5 FAssetRegistryState LoadNameBatch strings (with ASCII fallback)."""
    if len(raw) >= 40:
        ver, flag, num_names, num_bytes, _ = struct.unpack_from("<IIIIQ", raw, 16)
        hdr_pos = 40 + num_names * 8
        str_pos = hdr_pos + num_names * 2
        if (
            ver >= 14
            and flag <= 1
            and num_names > 0
            and str_pos + num_bytes <= len(raw)
        ):
            headers = struct.unpack_from(f"<{num_names}H", raw, hdr_pos)
            pos = str_pos
            names: list[str] = []
            ok = True
            for h in headers:
                is_utf16 = (h & 0x80) != 0
                ln = ((h & 0x7F) << 8) | (h >> 8)
                byte_len = ln * 2 if is_utf16 else ln
                if pos + byte_len > str_pos + num_bytes:
                    ok = False
                    break
                if is_utf16:
                    names.append(
                        raw[pos : pos + byte_len].decode("utf-16-le", "replace")
                    )
                else:
                    names.append(raw[pos : pos + byte_len].decode("utf-8", "replace"))
                pos += byte_len
            if ok and pos == str_pos + num_bytes:
                return names
    return [
        m.decode("ascii", "ignore") for m in re.findall(rb"[A-Za-z0-9_./'-]{4,}", raw)
    ]


def _to_ue_game_path(rel_path: str) -> str | None:
    p = rel_path.replace("\\", "/")
    while p.startswith(("../", "./")):
        p = p[3:] if p.startswith("../") else p[2:]
    p = p.lstrip("/")
    if not p.lower().endswith(".uasset"):
        return None
    stem_path = p[:-7]
    m_mod = re.match(
        r"^(?:Stalker2/)?Mods/([^/]+)/Content/(.+)$", stem_path, re.IGNORECASE
    )
    if m_mod:
        plugin, rest = m_mod.group(1), m_mod.group(2)
        return f"/{plugin}/{rest}.{rest.rsplit('/', 1)[-1]}"
    m_plug = re.match(
        r"^(?:Stalker2/)?Plugins/([^/]+)/Content/(.+)$", stem_path, re.IGNORECASE
    )
    if m_plug:
        plugin, rest = m_plug.group(1), m_plug.group(2)
        return f"/{plugin}/{rest}.{rest.rsplit('/', 1)[-1]}"
    m_game = re.match(r"^(?:Stalker2/)?Content/(.+)$", stem_path, re.IGNORECASE)
    if m_game:
        rest = m_game.group(1)
        return f"/Game/{rest}.{rest.rsplit('/', 1)[-1]}"
    return None


def _is_subsystem_asset_name(name: str, has_sub_marker: bool) -> bool:
    """True when an asset/class name is a ZoneKit ``UModWorldSubsystem`` subclass, not a data asset."""
    stem = name.removesuffix("_C")
    low = stem.lower()
    if low.startswith("autogenerated_"):
        return False
    if "subsystemdata" in low:
        return False
    if low.endswith(("_data", "dataasset", "subsystemdata")):
        return False
    if "modworldsubsystem" in low or low.startswith("mws_"):
        return True
    return has_sub_marker and "subsystem" in low


def scan_mod_assets(
    utoc_files: list[str], registry_names: list[str]
) -> dict[str, list[str]]:
    """Classify subsystems, animation montages/sequences, and BP_AI_* classes from .utoc + AssetRegistry."""
    subsystems: set[str] = set()
    anim_actions: set[str] = set()
    anim_wreload: set[str] = set()
    anim_wshot: set[str] = set()
    ai_classes: set[str] = set()

    has_sub_marker = any("ModWorldSubsystem" in n for n in registry_names)
    has_anim_marker = any(n in ("AnimMontage", "AnimSequence") for n in registry_names)

    folder_paths = {
        n.rsplit("/", 1)[0]
        for n in registry_names
        if n.startswith("/") and "/" in n[1:]
    }
    shot_re = re.compile(r"(?:^|_)(?:wshot|shot|shoot|fire)")

    def classify_anim(low: str, ue: str) -> None:
        if "reload" in low:
            anim_wreload.add(ue)
        elif shot_re.search(low):
            anim_wshot.add(ue)
        else:
            anim_actions.add(ue)

    for n in registry_names:
        if n.endswith("_C"):
            if _is_subsystem_asset_name(n, False):
                subsystems.add(n)
            elif n.startswith("BP_AI_"):
                ai_classes.add(n)
        elif (
            n.startswith("/")
            and not n.startswith(("/Script/", "/Engine/", "/Game/"))
            and "." not in n
            and n not in folder_paths
        ):
            stem = n.rsplit("/", 1)[-1]
            low = stem.lower()
            low_path = n.lower()
            ue = f"{n}.{stem}"
            is_anim = (
                low.startswith(("pg_mg_", "mg_", "as_", "am_", "anim_"))
                or "/animations/" in low_path
            )
            if is_anim and stem and not low.startswith("__"):
                classify_anim(low, ue)

    for fp in utoc_files:
        ue = _to_ue_game_path(fp)
        if not ue:
            continue
        asset_name = ue.rsplit(".", 1)[-1]
        low = asset_name.lower()
        low_path = ue.lower()
        if _is_subsystem_asset_name(asset_name, has_sub_marker):
            subsystems.add(f"{asset_name}_C")
        if asset_name.startswith("BP_AI_"):
            ai_classes.add(f"{asset_name}_C")
        is_anim = (
            low.startswith(("pg_mg_", "mg_", "as_", "am_", "anim_"))
            or "/animations/" in low_path
            or (
                has_anim_marker
                and ("montage" in low or "reload" in low or shot_re.search(low))
            )
        )
        if is_anim:
            classify_anim(low, ue)

    return {
        "subsystems": sorted(subsystems),
        "anim_actions": sorted(anim_actions),
        "anim_wreload": sorted(anim_wreload),
        "anim_wshot": sorted(anim_wshot),
        "ai_classes": sorted(ai_classes),
    }


def _load_vanilla_nat_classes(data_dir: str) -> set[str]:
    p = os.path.join(data_dir, "nat_classes.tsv")
    if not os.path.isfile(p):
        return set()
    out: set[str] = set()
    with open(p, encoding="utf-8") as fh:
        for ln in fh:
            cols = ln.rstrip("\r\n").split("\t")
            if cols and cols[0].startswith("s") and cols[0] != "k1":
                out.add(cols[0][1:])
    return out


def _infer_ai_kind(cls_name: str) -> str:
    low = cls_name.lower()
    if "phantom" in low:
        return "human_phantom" if "human" in low else "mutant_phantom"
    if "human" in low or "stalker" in low or "bandit" in low or "npc" in low:
        return "human"
    return "mutant"


def build_scaffold_tables(
    assets: dict[str, list[str]], data_dir: str = REPO_DATA
) -> dict[str, str]:
    """Generate mod_meta.tsv, pup_*.tsv, and nat_classes.tsv scaffolds from scanned assets."""
    out: dict[str, str] = {}

    if assets["subsystems"]:
        lines = ["# kind\ttarget\tmode\textra"]
        for sub in assets["subsystems"]:
            low = sub.lower()
            mode = (
                "world"
                if any(k in low for k in ("world", "stash", "global"))
                else "player"
            )
            lines.append(f"subsystem\t{sub}\t{mode}\tauto")
        out["mod_meta.tsv"] = "\n".join(lines) + "\n"

    if assets["anim_actions"]:
        montages: list[str] = []
        tp_clips: list[str] = []
        for ue in assets["anim_actions"]:
            stem = ue.rsplit(".", 1)[-1]
            low = stem.lower()
            if low.startswith("as_"):
                if low.startswith("as_tp_"):
                    tp_clips.append(ue)
                continue
            if low.startswith(("mg_", "pg_mg_", "am_")) or "montage" in low:
                montages.append(ue)
        lines = [PUP_ACTIONS_HDR]
        for ue in montages:
            stem = ue.rsplit(".", 1)[-1]
            target = _pair_tp_clip(_mont_key(stem), tp_clips)
            if target:
                lines.append(f"{stem}\t*\t{target}\t\t0.0\tonce\tfull")
            else:
                lines.append(
                    f"# TODO: map 3P AS_tp_* clip for {stem} (1P *_fp_* assets never fit puppets)"
                )
        out["pup_actions.tsv"] = "\n".join(lines) + "\n"

    if assets["anim_wreload"]:
        lines = [PUP_WRELOAD_HDR]
        for ue in assets["anim_wreload"]:
            lines.append(f"SK_Custom\t{ue}\t\t1\t3.0\t1.0")
        out["pup_wreload_anim.tsv"] = "\n".join(lines) + "\n"

    if assets["anim_wshot"]:
        lines = [PUP_WSHOT_HDR]
        for ue in assets["anim_wshot"]:
            lines.append(f"SK_Custom\t{ue}\t2\t0.15\t1.0\t\t0.025\t0.025")
        out["pup_wshot_anim.tsv"] = "\n".join(lines) + "\n"

    vanilla_cls = _load_vanilla_nat_classes(data_dir)
    new_ai = [c for c in assets["ai_classes"] if c not in vanilla_cls]
    if new_ai:
        lines = ["k1\tk2\tt\tv"]
        for c in new_ai:
            lines.append(f"s{c}\tskind\ts\t{_infer_ai_kind(c)}")
        out["nat_classes.tsv"] = "\n".join(lines) + "\n"

    return out


def validate_patch_dir(patch_dir: str) -> list[str]:
    """Validate generated patch files against NOLA schema & safety invariants."""
    errs: list[str] = []
    if not os.path.isdir(patch_dir):
        return [f"missing patch dir: {patch_dir}"]
    for fn in sorted(os.listdir(patch_dir)):
        full = os.path.join(patch_dir, fn)
        if not os.path.isfile(full):
            continue
        low = fn.lower()
        if low in DENY_TABLES:
            errs.append(
                f"{fn}: deny-listed core table must never be shipped in mod patch"
            )
            continue
        with open(full, encoding="utf-8", errors="replace") as fh:
            txt = fh.read()
        if "\r" in txt:
            errs.append(f"{fn}: contains CR bytes (must be LF)")
        lines = _nonempty_lines(txt)
        if low == "mod_meta.tsv":
            seen = set()
            for idx, ln in enumerate(lines, 1):
                cols = ln.split("\t")
                if len(cols) not in (3, 4):
                    errs.append(
                        f"mod_meta.tsv:{idx}: expected 3-4 cols, got {len(cols)}"
                    )
                    continue
                kind, target, mode = cols[0], cols[1], cols[2]
                if kind == "subsystem" and mode not in ("player", "world", "profile"):
                    errs.append(f"mod_meta.tsv:{idx}: invalid subsystem mode {mode!r}")
                elif kind == "quest" and mode not in ("host_only", "mirror", "local"):
                    errs.append(f"mod_meta.tsv:{idx}: invalid quest mode {mode!r}")
                elif kind not in ("subsystem", "quest"):
                    errs.append(f"mod_meta.tsv:{idx}: invalid kind {kind!r}")
                if not target or (kind, target) in seen:
                    errs.append(
                        f"mod_meta.tsv:{idx}: empty or duplicate target {target!r}"
                    )
                seen.add((kind, target))
        elif low == "pup_actions.tsv":
            hdr = lines[0] if lines else ""
            if hdr not in (PUP_ACTIONS_HDR, PUP_ACTIONS_HDR_LEGACY):
                errs.append(
                    f"pup_actions.tsv: header must be {PUP_ACTIONS_HDR!r} "
                    f"(legacy {PUP_ACTIONS_HDR_LEGACY!r} accepted)"
                )
            ncols = 5 if hdr == PUP_ACTIONS_HDR_LEGACY else 7
            for idx, ln in enumerate(lines[1:], 2):
                cols = ln.split("\t")
                if ln.startswith("-"):
                    # 2-key tombstone: -<match>\t<fam>
                    if len(cols) < 2 or not cols[0][1:].strip() or not cols[1].strip():
                        errs.append(f"pup_actions.tsv:{idx}: malformed tombstone")
                    continue
                if len(cols) < 3:
                    errs.append(f"pup_actions.tsv:{idx}: expected >=3 cols")
                    continue
                if len(cols) > ncols:
                    errs.append(
                        f"pup_actions.tsv:{idx}: expected <={ncols} cols, got {len(cols)}"
                    )
                target = cols[2].strip()
                slot = cols[3].lower() if len(cols) >= 4 and cols[3].strip() else ""
                mode = cols[5].lower() if len(cols) >= 6 else ""
                layer = cols[6].lower() if len(cols) >= 7 else ""
                if not target:
                    errs.append(f"pup_actions.tsv:{idx}: empty target")
                elif target != "-" and _1P_CLIP_RE.search(target):
                    errs.append(
                        f"pup_actions.tsv:{idx}: 1P target {target!r} rejected "
                        "(use a 3P AS_tp_* clip or '-' to suppress)"
                    )
                if slot and not _SLOT_RE.match(slot):
                    errs.append(
                        f"pup_actions.tsv:{idx}: invalid slot {slot!r} "
                        "(must be x0..xz, y0..yz or z<4 base36>)"
                    )
                if mode not in ("", "once", "hold"):
                    errs.append(f"pup_actions.tsv:{idx}: invalid mode {mode!r}")
                if layer not in ("", "full", "upper"):
                    errs.append(f"pup_actions.tsv:{idx}: invalid layer {layer!r}")
        elif low == "pup_wreload_anim.tsv":
            if not lines or lines[0] != PUP_WRELOAD_HDR:
                errs.append(f"pup_wreload_anim.tsv: header must be {PUP_WRELOAD_HDR!r}")
            for idx, ln in enumerate(lines[1:], 2):
                if len(ln.split("\t")) < 2:
                    errs.append(f"pup_wreload_anim.tsv:{idx}: expected >=2 cols")
        elif low == "pup_wshot_anim.tsv":
            if not lines or lines[0] != PUP_WSHOT_HDR:
                errs.append(f"pup_wshot_anim.tsv: header must be {PUP_WSHOT_HDR!r}")
            for idx, ln in enumerate(lines[1:], 2):
                if len(ln.split("\t")) < 2:
                    errs.append(f"pup_wshot_anim.tsv:{idx}: expected >=2 cols")
        elif low in ("nat_classes.tsv", "nat_abilities.tsv") and (
            not lines
            or not (lines[0].startswith("k1\t") and lines[0].endswith("\tt\tv"))
        ):
            errs.append(f"{low}: invalid D1 EAV header")
    return errs


def _ensure_repak(repak_arg: str | None) -> str:
    if repak_arg and os.path.isfile(repak_arg):
        return repak_arg
    import repak_bootstrap

    return repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))


def _unpack_pak_assets(
    repak: str, pak_paths: list[str], work_dir: str
) -> tuple[list[str], list[str], bool]:
    """Inspect .utoc siblings + unpack AssetRegistry.bin and detect .cfg/.cfg.bin from paks."""
    utoc_files: list[str] = []
    reg_names: list[str] = []
    has_cfg = False

    for i, pak in enumerate(pak_paths):
        utoc = os.path.splitext(pak)[0] + ".utoc"
        if os.path.isfile(utoc):
            _, files = parse_utoc_directory(utoc)
            utoc_files.extend(files)
        sub = os.path.join(work_dir, f"pak_{i}")
        os.makedirs(sub, exist_ok=True)
        subprocess.run([repak, "unpack", "-q", "-f", "-o", sub, pak], check=True)
        for root, _, fs in os.walk(sub):
            for fn in fs:
                low = fn.lower()
                if low == "assetregistry.bin":
                    with open(os.path.join(root, fn), "rb") as fh:
                        reg_names.extend(parse_asset_registry_names(fh.read()))
                elif low.endswith((".cfg", ".cfg.bin")) or ".cfg_patch" in low:
                    has_cfg = True
    return utoc_files, reg_names, has_cfg


_SUBTABLE_GEN_MAP = {
    "ItemPrototypes": {
        "gen_loot_sids.py",
        "gen_drop_data.py",
        "gen_equip.py",
        "gen_cont.py",
        "gen_qitems.py",
    },
    "ItemPrototypes/QuestItemPrototypes": {"gen_qitems.py", "gen_qbranch.py"},
    "ItemGeneratorPrototypes": {"gen_loot_sids.py", "gen_drop_data.py", "gen_cont.py"},
    "PackOfItemsGroupPrototypes": {"gen_loot_sids.py", "gen_drop_data.py"},
    "WeaponData/WeaponGeneralSetupPrototypes": {"gen_weapons_main.py"},
    "WeaponData/CharacterWeaponSettingsPrototypes": {"gen_weapons_main.py"},
    "WeaponData/WeaponAttributesPrototypes": {"gen_weapons_main.py"},
    "DifficultyPrototypes": {"gen_weapons_main.py"},
    "EffectPrototypes": {"gen_revive_heal.py"},
    "ObjPrototypes": {
        "gen_nat_classes.py",
        "gen_detector.py",
        "gen_cont.py",
        "gen_qspeaker.py",
    },
    "NPCPrototypes": {"gen_nat_classes.py"},
    "TradePrototypes": {"gen_vendor.py", "gen_qspeaker.py"},
    "SpawnActorPrototypes": {"gen_qspeaker.py", "gen_lootsp.py"},
    "QuestNodePrototypes": {
        "gen_cine.py",
        "gen_triggers.py",
        "gen_lockbehind.py",
        "gen_qitems.py",
        "gen_qevent.py",
        "gen_qbranch.py",
        "gen_qcatch.py",
        "gen_qobj.py",
        "gen_qmute.py",
        "gen_b164.py",
        "gen_qspeaker.py",
    },
    "QuestPrototypes": {"gen_qitems.py", "gen_qmute.py", "gen_qobj.py"},
    "DialogPrototypes": {"gen_cine.py", "gen_qmute.py"},
    "DialogChainPrototypes": {"gen_cine.py", "gen_qmute.py"},
    "GlobalVariablePrototypes": {"gen_qbranch.py", "gen_qcatch.py"},
}


def _select_generators(touched_subtables: list[str]) -> set[str] | None:
    """Return subset of generator script names affected by touched_subtables, or None for all."""
    if not touched_subtables:
        return set()
    needed: set[str] = set()
    for st in touched_subtables:
        mapped = _SUBTABLE_GEN_MAP.get(st)
        if mapped is None:
            return None
        needed.update(mapped)
    if "gen_drop_data.py" in needed:
        needed.add("gen_loot_sids.py")
    if "gen_lockbehind.py" in needed:
        needed.add("gen_triggers.py")
    if "gen_qbranch.py" in needed:
        needed.add("gen_qitems.py")
    return needed


def _run_cfg_diffs(
    mod_paks: list[str],
    dep_paks: list[str],
    game_data: str | None,
    work_dir: str,
    vanilla_data: str = REPO_DATA,
) -> dict[str, str]:
    """Build merged GameData from dep_paks + mod_paks and emit row-level diffs vs vanilla."""
    if not game_data or not os.path.isdir(game_data):
        return {}
    import mod_overlay

    mods_stage = os.path.join(work_dir, "mods_stage")
    os.makedirs(mods_stage, exist_ok=True)
    for idx, p in enumerate(dep_paks):
        shutil.copy2(p, os.path.join(mods_stage, f"00_dep_{idx}_{os.path.basename(p)}"))
    for idx, p in enumerate(mod_paks):
        shutil.copy2(p, os.path.join(mods_stage, f"50_mod_{idx}_{os.path.basename(p)}"))

    merged_gd = os.path.join(work_dir, "merged_gd")
    rep = mod_overlay.merge_mods_into_gamedata(
        game_data, mods_stage, out_gamedata=merged_gd
    )
    needed = _select_generators(rep.get("subtables_touched", []))
    if needed is not None and not needed:
        return {}

    def run_subset(gd_dir: str, out_dir: str) -> None:
        os.makedirs(out_dir, exist_ok=True)
        for fn in os.listdir(vanilla_data):
            src = os.path.join(vanilla_data, fn)
            if os.path.isfile(src):
                shutil.copy2(src, os.path.join(out_dir, fn))
        cmds = refresh_gamedata.build_generator_commands(
            gd_dir, out_dir, is_custom_out=True, check_mode=False, include_pinned=False
        )
        if needed is not None:
            cmds = [c for c in cmds if c[0] in needed]
        wave1 = [c for c in cmds if c[0] not in refresh_gamedata.WAVE2_GENERATORS]
        wave2 = [c for c in cmds if c[0] in refresh_gamedata.WAVE2_GENERATORS]
        failed = refresh_gamedata.run_generator_wave(wave1)
        if not failed:
            failed = refresh_gamedata.run_generator_wave(wave2)
        if failed:
            raise RuntimeError(f"generator(s) failed: {failed}")

    van_out = os.path.join(work_dir, "van_data")
    gen_out = os.path.join(work_dir, "gen_data")
    run_subset(game_data, van_out)
    run_subset(merged_gd, gen_out)

    diffs: dict[str, str] = {}
    for fn in sorted(os.listdir(gen_out)):
        if fn.lower() in DENY_TABLES:
            continue
        gen_path = os.path.join(gen_out, fn)
        van_path = os.path.join(van_out, fn)
        if not os.path.isfile(gen_path):
            continue
        with open(gen_path, encoding="utf-8", errors="replace") as fh:
            mod_txt = fh.read()
        if os.path.isfile(van_path):
            with open(van_path, encoding="utf-8", errors="replace") as fh:
                van_txt = fh.read()
        else:
            van_txt = ""
        diff = diff_table_rows(fn, van_txt, mod_txt)
        if diff is not None:
            diffs[fn] = diff
    return diffs


def pack_patch_v11(
    repak: str,
    patch_dir: str,
    mod_name: str,
    out_pak: str,
    zonekit_plugin: str | None = None,
) -> None:
    """Pack patch_dir into a UE5 Pak V11 archive (no Oodle DLL required)."""
    with tempfile.TemporaryDirectory() as td:
        if zonekit_plugin:
            rel_dir = os.path.join(
                td,
                "Stalker2",
                "Mods",
                zonekit_plugin,
                "Content",
                "GameLite",
                "ModGameData",
                mod_name,
                "NOLA",
            )
        else:
            rel_dir = os.path.join(td, "Stalker2", "Content", "NOLA", mod_name)
        os.makedirs(rel_dir, exist_ok=True)
        for fn in sorted(os.listdir(patch_dir)):
            src = os.path.join(patch_dir, fn)
            if os.path.isfile(src):
                shutil.copy2(src, os.path.join(rel_dir, fn))
        os.makedirs(os.path.dirname(os.path.abspath(out_pak)), exist_ok=True)
        subprocess.run(
            [repak, "pack", "--version", "V11", "--compression", "Zlib", td, out_pak],
            check=True,
        )


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Generate row-level minimal NOLA mod patches from .pak/.utoc mods."
    )
    ap.add_argument("--mod-pak", required=True, nargs="+", help="Mod .pak path(s)")
    ap.add_argument("--mod-name", required=True, help="Patch folder / mod identifier")
    ap.add_argument(
        "--dep-pak", nargs="*", default=[], help="Optional dependency .pak(s)"
    )
    ap.add_argument(
        "--out-dir", default="", help="Loose output directory for NOLA TSVs"
    )
    ap.add_argument(
        "--pack-into", default="", help="Write companion Pak V11 (.pak) path"
    )
    ap.add_argument(
        "--in-place",
        action="store_true",
        help="Inject NOLA patch into the first --mod-pak and repack as V11",
    )
    ap.add_argument(
        "--game-data",
        default="",
        help="Decoded vanilla GameData directory for .cfg diffing (optional)",
    )
    ap.add_argument("--repak", default="", help="Path to repak.exe (optional)")
    args = ap.parse_args(argv)

    if not _SAFE_NAME_RE.match(args.mod_name):
        sys.exit(
            f"ERROR: invalid --mod-name {args.mod_name!r} (must match [A-Za-z0-9_.-]{{1,64}})"
        )
    for p in [*args.mod_pak, *args.dep_pak]:
        if not os.path.isfile(p):
            sys.exit(f"ERROR: pak not found: {p}")

    repak = _ensure_repak(args.repak or None)
    game_data = args.game_data or os.path.join(
        REPO, ".tools", "gamedata", "cfg", "Stalker2", "Content", "GameLite", "GameData"
    )
    if not os.path.isdir(game_data):
        game_data = ""

    out_dir = args.out_dir or os.path.join(REPO, "dist", "mod_patches", args.mod_name)
    os.makedirs(out_dir, exist_ok=True)

    with tempfile.TemporaryDirectory() as td:
        utoc_files, reg_names, has_cfg = _unpack_pak_assets(repak, args.mod_pak, td)
        assets = scan_mod_assets(utoc_files, reg_names)
        tables = build_scaffold_tables(assets)
        if has_cfg:
            cfg_diffs = _run_cfg_diffs(args.mod_pak, args.dep_pak, game_data, td)
            for k, v in cfg_diffs.items():
                tables[k] = v

        for fn, content in sorted(tables.items()):
            with open(
                os.path.join(out_dir, fn), "w", encoding="utf-8", newline="\n"
            ) as fh:
                fh.write(content)

        errs = validate_patch_dir(out_dir)
        if errs:
            for e in errs:
                print(f"FAIL {e}", file=sys.stderr)
            return 1

        if args.pack_into:
            pack_patch_v11(repak, out_dir, args.mod_name, args.pack_into)
        if args.in_place:
            target_pak = args.mod_pak[0]
            unpack_dir = os.path.join(td, "inplace")
            os.makedirs(unpack_dir, exist_ok=True)
            subprocess.run(
                [repak, "unpack", "-q", "-f", "-o", unpack_dir, target_pak], check=True
            )
            dst_nola = os.path.join(
                unpack_dir, "Stalker2", "Content", "NOLA", args.mod_name
            )
            os.makedirs(dst_nola, exist_ok=True)
            for fn in sorted(tables):
                shutil.copy2(os.path.join(out_dir, fn), os.path.join(dst_nola, fn))
            subprocess.run(
                [
                    repak,
                    "pack",
                    "--version",
                    "V11",
                    "--compression",
                    "Zlib",
                    unpack_dir,
                    target_pak,
                ],
                check=True,
            )

    print(
        f"OK gen_mod_patch: mod={args.mod_name} files={len(tables)} "
        f"subsystems={len(assets['subsystems'])} anims={len(assets['anim_actions']) + len(assets['anim_wreload']) + len(assets['anim_wshot'])} "
        f"ai={len(assets['ai_classes'])} out={out_dir}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
