"""STALKER 2 mod .pak overlay and {bpatch} AST merger for NOLA generators.

Unpacks third-party mod .pak files in UE5 mount precedence order (non-_P paks first,
then _P patch paks, alphabetical within each tier; skipping NOLA's own zzzzzz_Nola*.pak),
discovers configs across all 3 STALKER 2 mod roots:
  - Stalker2/Content/GameLite/GameData/**
  - Stalker2/Content/GameLite/DLCGameData/**
  - Stalker2/Mods/<Plugin>/Content/GameLite/ModGameData/<Plugin>/**
including *.cfg, *.cfg.bin, and *.cfg_patch* files.

Preserves subtable paths (e.g. WeaponData/WeaponGeneralSetupPrototypes,
WeaponData/CharacterWeaponSettingsPrototypes, ItemPrototypes/QuestItemPrototypes),
applies STALKER 2 {bpatch} / {bskipref} / {refkey} / removenode / [*] semantics on a
nested struct AST with subtable-scoped refkey resolution, and writes a clean merged
GameData tree (with DLC folded in and no duplicate sibling DLCGameData).
"""

import argparse
import collections
import concurrent.futures
import contextlib
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)

STRUCT_BEGIN_RE = re.compile(
    r"^([A-Za-z0-9_.\-\[\]\*]+)\s*:\s*struct\.begin(?:\s*\{([^}]*)\})?\s*$"
)
REMOVE_COLON_RE = re.compile(
    r"^([A-Za-z0-9_.\-\[\]\*]+)\s*:\s*removenode\s*$", re.IGNORECASE
)
KV_RE = re.compile(r"^([A-Za-z0-9_.\-\[\]\*]+)\s*=\s*(.*)$")
IDX_RE = re.compile(r"^\[(\d+)\]$")

# Subtables whose files live under a subfolder and MUST stay distinct (never flattened together!)
SUBTABLE_PATTERNS = (
    (
        "WeaponData/WeaponGeneralSetupPrototypes",
        ("weapongeneralsetupprototypes", "weapongeneralsetup"),
    ),
    (
        "WeaponData/CharacterWeaponSettingsPrototypes",
        ("characterweaponsettingsprototypes", "characterweaponsettings"),
    ),
    (
        "WeaponData/WeaponAttributesPrototypes",
        ("weaponattributesprototypes", "weaponattributes"),
    ),
    ("ItemPrototypes/QuestItemPrototypes", ("questitemprototypes",)),
)

# Canonical top-level groups mapped to their output subpath under GameData/
TOP_GROUPS = {
    "ItemPrototypes",
    "ItemGeneratorPrototypes",
    "QuestNodePrototypes",
    "QuestPrototypes",
    "EffectPrototypes",
    "ObjPrototypes",
    "NPCPrototypes",
    "TradePrototypes",
    "StashPrototypes",
    "DialogPrototypes",
    "DialogChainPrototypes",
    "GlobalVariablePrototypes",
    "JournalQuestPrototypes",
    "DifficultyPrototypes",
    "AnomalyPrototypes",
    "ArtifactSpawnerPrototypes",
    "SpawnActorPrototypes",
    "DestructibleObjectPrototypes",
    "MeshGeneratorPrototypes",
    "MeshPrototypes",
    "RelationPrototypes",
    "AIPrototypes",
    "ALifePrototypes",
    "PackOfItemsGroupPrototypes",
    "UpgradePrototypes",
    "NotePrototypes",
    "BackpackPrototypes",
    "DialogPoolPrototypes",
    "AbilityPrototypes",
}

ALL_SUBTABLES = [st for st, _ in SUBTABLE_PATTERNS] + sorted(TOP_GROUPS)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def strip_inline_comment(line):
    """Strip // comments while preserving single/double-quoted strings and UE asset paths."""
    if "//" not in line:
        return line.rstrip()
    in_sq = False
    in_dq = False
    i = 0
    n = len(line)
    while i < n:
        c = line[i]
        if c == "'" and not in_dq:
            in_sq = not in_sq
        elif c == '"' and not in_sq:
            in_dq = not in_dq
        elif (
            c == "/"
            and not in_sq
            and not in_dq
            and i + 1 < n
            and line[i + 1] == "/"
            and (i == 0 or line[i - 1] != ":")
        ):
            return line[:i].rstrip()
        i += 1
    return line.rstrip()


def parse_meta(meta_str):
    meta = {"bpatch": False, "bskipref": False, "refurl": None, "refkey": None}
    if not meta_str:
        return meta
    for part in meta_str.split(";"):
        t = part.strip()
        if not t:
            continue
        low = t.lower()
        if low == "bpatch":
            meta["bpatch"] = True
        elif low == "bskipref":
            meta["bskipref"] = True
        elif "=" in t:
            k, v = t.split("=", 1)
            kl = k.strip().lower()
            if kl in ("refurl", "refkey"):
                meta[kl] = v.strip()
    return meta


def is_cfg_filename(fn):
    low = fn.lower()
    return low.endswith(".cfg") or ".cfg_patch" in low


def normalize_wildcards(node):
    """Replace internal [*#N] keys with sequential [0], [1], ... in a newly added struct tree."""
    new_items = collections.OrderedDict()
    mx = -1
    for k in node.items:
        m = IDX_RE.match(k)
        if m:
            mx = max(mx, int(m.group(1)))
    for k, v in node.items.items():
        if k.startswith("[*#"):
            mx += 1
            nk = f"[{mx}]"
        else:
            nk = k
        if isinstance(v, CfgStruct):
            c = v.clone()
            c.name = nk
            c.meta["bpatch"] = False
            c.meta["bskipref"] = False
            normalize_wildcards(c)
            new_items[nk] = c
        else:
            new_items[nk] = v
    node.items = new_items
    return node


class CfgStruct:
    __slots__ = ("items", "meta", "name")

    def __init__(self, name, meta=None):
        self.name = name
        self.meta = meta or {
            "bpatch": False,
            "bskipref": False,
            "refurl": None,
            "refkey": None,
        }
        self.items = collections.OrderedDict()

    def clone(self):
        c = CfgStruct(self.name, dict(self.meta))
        for k, v in self.items.items():
            c.items[k] = v.clone() if isinstance(v, CfgStruct) else v
        return c

    def next_index(self):
        mx = -1
        for k in self.items:
            m = IDX_RE.match(k)
            if m:
                mx = max(mx, int(m.group(1)))
        return f"[{mx + 1}]"


_GLUED_END_RE = re.compile(r"^(\s*)struct\.end(\S.*)$")


def parse_cfg_text(text, *, source="<memory>", warn=True):
    """Parse a STALKER 2 .cfg file into an ordered list of top-level (name, CfgStruct | '__REMOVE__')."""
    roots = []
    stack = []
    anon_counter = 0
    stray_ends = 0
    stray_first = 0

    for lineno, raw in enumerate(text.splitlines(), 1):
        m_glued = _GLUED_END_RE.match(raw)
        if m_glued and not m_glued.group(2).lstrip().startswith("//"):
            if warn:
                print(
                    f"WARN mod_overlay: {source}:{lineno}: glued struct.end "
                    f"({raw.strip()[:80]!r}) -- splitting for vanilla parity",
                    file=sys.stderr,
                )
            parts = [m_glued.group(1) + "struct.end", m_glued.group(2)]
        else:
            parts = [raw]

        for part in parts:
            line = strip_inline_comment(part).strip()
            if not line:
                continue
            if line == "struct.end":
                if stack:
                    finished = stack.pop()
                    if not stack:
                        roots.append((finished.name, finished))
                else:
                    stray_ends += 1
                    stray_first = stray_first or lineno
                continue

            m = STRUCT_BEGIN_RE.match(line)
            if m:
                key, meta_s = m.group(1), m.group(2)
                node = CfgStruct(key, parse_meta(meta_s))
                if stack:
                    parent = stack[-1]
                    store_key = key
                    if key == "[*]":
                        anon_counter += 1
                        store_key = f"[*#{anon_counter}]"
                    parent.items[store_key] = node
                stack.append(node)
                continue

            rm = REMOVE_COLON_RE.match(line)
            if rm:
                key = rm.group(1)
                if stack:
                    stack[-1].items[key] = "__REMOVE__"
                else:
                    roots.append((key, "__REMOVE__"))
                continue

            km = KV_RE.match(line)
            if km and stack:
                k, v = km.group(1), km.group(2).strip()
                if v.lower() == "removenode":
                    stack[-1].items[k] = "__REMOVE__"
                else:
                    store_key = k
                    if k == "[*]":
                        anon_counter += 1
                        store_key = f"[*#{anon_counter}]"
                    stack[-1].items[store_key] = v

    if stray_ends and warn:
        print(
            f"WARN mod_overlay: {source}: {stray_ends} stray struct.end line(s) "
            f"at depth 0 (first at line {stray_first}) -- ignored for vanilla parity",
            file=sys.stderr,
        )

    if stack and warn:
        print(
            f"WARN mod_overlay: {source}: unclosed block {stack[0].name!r} "
            f"(depth={len(stack)}) at EOF",
            file=sys.stderr,
        )
    return roots


# Text the block splitter cannot follow line for line like parse_cfg_text: comments, [*] keys whose numbering
# runs across the file, removenode, and line breaks other than \n (splitlines() breaks on those too).
_SPLIT_UNSAFE_RE = re.compile(
    r"//|\[\*\]|[\r\x0b\x0c\x1c-\x1e\x85\u2028\u2029]|(?i:removenode)"
)
_STRUCT_LINE_RE = re.compile(r"^[^\n]*struct\.(?:begin|end)[^\n]*$", re.M)


def split_top_blocks(text, *, source="<memory>", warn=True):
    """[(name, start, end)] spans of the top-level blocks of `text` (\\n line breaks), or None.

    Gives the same top-level blocks as parse_cfg_text (glued and stray struct.end lines included) while only
    looking at lines that open or close a struct, so a huge table is split without building every node.
    None when the text holds anything only the full parser handles (see _SPLIT_UNSAFE_RE).
    """
    if _SPLIT_UNSAFE_RE.search(text):
        return None
    blocks = []
    depth = 0
    start = 0
    name = None
    stray_ends = 0
    stray_at = 0
    for m in _STRUCT_LINE_RE.finditer(text):
        line = m.group(0)
        at = m.start()
        glued = _GLUED_END_RE.match(line) if "struct.end" in line else None
        if glued:
            if warn:
                print(
                    f"WARN mod_overlay: {source}:{text.count(chr(10), 0, at) + 1}: glued struct.end "
                    f"({line.strip()[:80]!r}) -- splitting for vanilla parity",
                    file=sys.stderr,
                )
            parts = (
                (at, glued.group(1) + "struct.end"),
                (at + glued.start(2), glued.group(2)),
            )
        else:
            parts = ((at, line),)
        for part_at, part in parts:
            s = part.strip()
            if s == "struct.end":
                if depth:
                    depth -= 1
                    if not depth:
                        blocks.append((name, start, part_at + len(part)))
                else:
                    stray_ends += 1
                    stray_at = stray_at or part_at
                continue
            begin = STRUCT_BEGIN_RE.match(s)
            if begin:
                if not depth:
                    start = part_at
                    name = begin.group(1)
                depth += 1
    if warn and stray_ends:
        print(
            f"WARN mod_overlay: {source}: {stray_ends} stray struct.end line(s) at depth 0 "
            f"(first at line {text.count(chr(10), 0, stray_at) + 1}) -- ignored for vanilla parity",
            file=sys.stderr,
        )
    if warn and depth:
        print(
            f"WARN mod_overlay: {source}: unclosed block {name!r} (depth={depth}) at EOF",
            file=sys.stderr,
        )
    return blocks


class RawBlock:
    """A top-level block kept as its source text until something reads or patches it."""

    __slots__ = ("source", "text")

    def __init__(self, text, source):
        self.text = text
        self.source = source

    def parse(self):
        return parse_cfg_text(self.text, source=self.source, warn=False)[0][1]


class LazyStore(collections.OrderedDict):
    """sid -> CfgStruct, where base blocks nobody touched stay RawBlock text.

    Indexing or get() parses a RawBlock in place (keeping its position), so merge code always sees a
    CfgStruct; values()/items() hand out RawBlocks as they are, and write_subtable copies those verbatim.
    """

    def __getitem__(self, key):
        v = super().__getitem__(key)
        if type(v) is RawBlock:
            v = v.parse()
            super().__setitem__(key, v)
        return v

    def get(self, key, default=None):
        try:
            return self[key]
        except KeyError:
            return default


def render_struct(node, indent=0):
    pad = "   " * indent
    m_parts = []
    if node.meta.get("refurl"):
        m_parts.append("refurl=" + node.meta["refurl"])
    if node.meta.get("refkey"):
        m_parts.append("refkey=" + node.meta["refkey"])
    m_str = (" {" + ";".join(m_parts) + "}") if m_parts else ""
    lines = [f"{pad}{node.name} : struct.begin{m_str}"]
    for k, v in node.items.items():
        if v == "__REMOVE__":
            continue
        if isinstance(v, CfgStruct):
            v_out = v
            if v_out.name != k:
                v_out = v.clone()
                v_out.name = k
            lines.extend(render_struct(v_out, indent + 1))
        else:
            if v == "":
                lines.append(f"{pad}   {k} =")
            else:
                lines.append(f"{pad}   {k} = {v}")
    lines.append(f"{pad}struct.end")
    return lines


def apply_bpatch(target, patch, stats):
    """Apply STALKER 2 {bpatch} AST overlay from `patch` onto `target` in-place."""
    for raw_k, val in patch.items.items():
        is_wildcard = raw_k.startswith("[*#")
        if val == "__REMOVE__":
            if raw_k in target.items:
                del target.items[raw_k]
                stats["removenode"] += 1
            continue

        if is_wildcard:
            nk = target.next_index()
            if isinstance(val, CfgStruct):
                c = val.clone()
                c.name = nk
                c.meta["bpatch"] = False
                c.meta["bskipref"] = False
                normalize_wildcards(c)
                target.items[nk] = c
            else:
                target.items[nk] = val
            stats["wildcard_append"] += 1
            continue

        if isinstance(val, CfgStruct):
            if val.meta.get("bskipref"):
                c = val.clone()
                c.meta["bpatch"] = False
                c.meta["bskipref"] = False
                normalize_wildcards(c)
                target.items[raw_k] = c
                stats["bskipref_replace"] += 1
            elif isinstance(target.items.get(raw_k), CfgStruct):
                apply_bpatch(target.items[raw_k], val, stats)
            else:
                c = val.clone()
                c.meta["bpatch"] = False
                c.meta["bskipref"] = False
                normalize_wildcards(c)
                target.items[raw_k] = c
        else:
            target.items[raw_k] = val
            stats["scalar_patch"] += 1


def merge_inherited_struct(parent, child):
    """In S2 refkey inheritance, child structs WITHOUT bskipref merge into parent sub-structs."""
    out = parent.clone()
    out.name = child.name
    for raw_k, val in child.items.items():
        if val == "__REMOVE__":
            out.items.pop(raw_k, None)
            continue
        if raw_k.startswith("[*#"):
            nk = out.next_index()
            if isinstance(val, CfgStruct):
                c = val.clone()
                c.name = nk
                normalize_wildcards(c)
                out.items[nk] = c
            else:
                out.items[nk] = val
            continue
        if isinstance(val, CfgStruct):
            if val.meta.get("bskipref") or not isinstance(
                out.items.get(raw_k), CfgStruct
            ):
                c = val.clone()
                c.meta["bpatch"] = False
                c.meta["bskipref"] = False
                normalize_wildcards(c)
                out.items[raw_k] = c
            else:
                out.items[raw_k] = merge_inherited_struct(out.items[raw_k], val)
        else:
            out.items[raw_k] = val
    return out


def classify_subtable(rel_path):
    """Map any of the 3 STALKER 2 config root paths to its exact subtable key."""
    p = rel_path.replace("\\", "/")
    low = p.lower()
    fname = os.path.basename(low)
    stem = fname.split(".cfg", 1)[0]

    # 1. Exact subtables that MUST stay separate from parent directory
    for subtable, needles in SUBTABLE_PATTERNS:
        if any(n in stem or n in low for n in needles):
            return subtable

    # 2. WeaponData files without explicit subtable filename: infer by directory + keywords
    if "/weapondata/" in low or low.startswith("weapondata/"):
        if "character" in stem or "settings" in stem:
            return "WeaponData/CharacterWeaponSettingsPrototypes"
        if "attr" in stem:
            return "WeaponData/WeaponAttributesPrototypes"
        return "WeaponData/WeaponGeneralSetupPrototypes"

    # 3. Canonical top-level groups
    parts = [x for x in p.split("/") if x]
    for seg in parts:
        base = seg.split(".cfg", 1)[0] if ".cfg" in seg.lower() else seg
        if base in TOP_GROUPS:
            return base
    return None


def refurl_to_subtable(refurl, default_subtable):
    if not refurl:
        return default_subtable
    st = classify_subtable(refurl)
    return st or default_subtable


def pak_sort_key(path):
    """UE5 FPakPlatformFile order: non-_P base/NC/OC paks first, then _P patch paks, alphabetical within each."""
    base = os.path.basename(path).lower()
    stem = base.removesuffix(".pak")
    is_p = 1 if stem.endswith("_p") else 0
    return (is_p, base, path.lower())


def extract_pak_nola_target(entry_path, mount_point=""):
    """Match src/s2x_overlay_logic.h extract_pak_nola_target(): return (mod_name, file_name) or None."""

    def strip_rel(p):
        p = (p or "").replace("\\", "/")
        while p.startswith(("./", "../", "/")):
            if p.startswith("../"):
                p = p[3:]
            elif p.startswith("./"):
                p = p[2:]
            else:
                p = p[1:]
        return p

    mp = strip_rel(mount_point)
    ep = strip_rel(entry_path)
    full = f"{mp.rstrip('/')}/{ep}" if mp and ep else (mp or ep)
    full = strip_rel(full)
    if not full:
        return None
    low = full.lower()

    def check_pair(m0, m1, f0):
        if m1 <= m0 or f0 >= len(full):
            return None
        fn = full[f0:]
        if not fn or "/" in fn or "\\" in fn or ":" in fn or ".." in fn or "\x00" in fn:
            return None
        return (full[m0:m1], fn)

    for pref in (
        "stalker2/content/gamelite/modgamedata/",
        "content/gamelite/modgamedata/",
    ):
        if low.startswith(pref):
            m0 = len(pref)
            sl1 = low.find("/", m0)
            if sl1 < 0 or sl1 == m0 or not low.startswith("/nola/", sl1):
                return None
            return check_pair(m0, sl1, sl1 + len("/nola/"))

    for pref in ("stalker2/content/nola/", "nola/"):
        if low.startswith(pref):
            m0 = len(pref)
            sl1 = low.find("/", m0)
            if sl1 < 0 or sl1 == m0:
                return None
            return check_pair(m0, sl1, sl1 + 1)

    return None


def iter_non_nola_paks(mods_dir):
    """Yield non-NOLA .pak paths under mods_dir sorted in UE5 mount order (non-_P then _P)."""
    if not mods_dir or not os.path.isdir(mods_dir):
        return []
    paks = []
    for root, _, fs in os.walk(mods_dir):
        for fn in fs:
            if not fn.lower().endswith(".pak"):
                continue
            low = fn.lower()
            if low.startswith(("zzzzzz_nola", "zzzzzzz_nola")):
                continue
            paks.append(os.path.join(root, fn))
    paks.sort(key=pak_sort_key)
    return paks


_PAK_MAGIC = b"\xe1\x12\x6f\x5a"
_PAK_FOOTER_SCAN = 512
_PAK_INDEX_HEAD = 2048


def pak_has_entries(pak_path):
    """True when `pak_path` is an UE pak whose index lists at least one entry.

    Reads the footer magic, version and index location, then the entry count at the head of the
    index (mount point string, then a u32 count), so a tiny but real pak (a one-file fix) passes
    while a stub, a truncated download or a non-pak file does not. An encrypted index cannot be
    read here, so it counts as populated.
    """
    try:
        size = os.path.getsize(pak_path)
        with open(pak_path, "rb") as fh:
            fh.seek(max(0, size - _PAK_FOOTER_SCAN))
            tail = fh.read(_PAK_FOOTER_SCAN)
            at = tail.rfind(_PAK_MAGIC)
            if at < 0 or at + 24 > len(tail):
                return False
            version, idx_off, idx_size = struct.unpack_from("<Iqq", tail, at + 4)
            if not 1 <= version <= 64 or idx_size <= 0 or idx_off < 0:
                return False
            if idx_off + idx_size > size:
                return False
            if version >= 4 and at > 0 and tail[at - 1] == 1:
                return True
            fh.seek(idx_off)
            head = fh.read(min(idx_size, _PAK_INDEX_HEAD))
    except OSError:
        return False
    if len(head) < 4:
        return False
    (n,) = struct.unpack_from("<i", head, 0)
    str_len = -2 * n if n < 0 else n
    if n == 0 or str_len + 8 > len(head):
        return False
    (count,) = struct.unpack_from("<I", head, 4 + str_len)
    return count > 0


def _repak_mount_point(repak, pak_path):
    r = subprocess.run(
        [repak, "info", pak_path], capture_output=True, text=True, check=False
    )
    if r.returncode != 0:
        return ""
    for line in r.stdout.splitlines():
        if line.lower().startswith("mount point:"):
            return line.split(":", 1)[1].strip()
    return ""


def discover_inpak_mod_meta(
    mods_dir, repak=None, list_pak_fn=None, read_pak_file_fn=None
):
    """Discover and read L3a NOLA/<Mod>/mod_meta.tsv entries from ~mods/*.pak in UE5 mount order."""
    paks = iter_non_nola_paks(mods_dir)
    if not paks:
        return []

    def ensure_repak():
        nonlocal repak
        if not repak:
            sys.path.insert(0, TOOLS)
            import repak_bootstrap

            repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
        return repak

    if list_pak_fn is None:

        def list_pak_fn(pak_path):
            if not pak_has_entries(pak_path):
                return []
            r = subprocess.run(
                [ensure_repak(), "list", pak_path],
                capture_output=True,
                text=True,
                check=False,
            )
            return r.stdout.splitlines() if r.returncode == 0 else []

    if read_pak_file_fn is None:

        def read_pak_file_fn(pak_path, entry_path):
            r = subprocess.run(
                [ensure_repak(), "get", pak_path, entry_path],
                capture_output=True,
                text=True,
                encoding="utf-8-sig",
                errors="replace",
                check=False,
            )
            return r.stdout if r.returncode == 0 else ""

    out = []
    for pak in paks:
        matches = []
        mp = None
        for ep in list_pak_fn(pak):
            parsed = extract_pak_nola_target(ep, "")
            if not parsed and repak is not None:
                if mp is None:
                    mp = _repak_mount_point(repak, pak)
                if mp:
                    parsed = extract_pak_nola_target(ep, mp)
            if parsed and parsed[1].lower() == "mod_meta.tsv":
                matches.append((parsed[0].lower(), parsed[0], ep))
        matches.sort(key=lambda x: (x[0], x[2].lower()))
        pname = os.path.basename(pak)
        for _, mod_name, ep in matches:
            txt = read_pak_file_fn(pak, ep)
            if txt:
                out.append((pname, mod_name, txt))
    return out


def _read_unpacked_cfgs(u_dir):
    """[(rel_path, text)] of the GameLite cfgs under an unpacked pak folder, in walk order."""
    out = []
    for rdir, _, fs in os.walk(u_dir):
        for fn in sorted(fs):
            if not is_cfg_filename(fn):
                continue
            full = os.path.join(rdir, fn)
            rel = os.path.relpath(full, u_dir).replace("\\", "/")
            if "gamelite/" not in rel.lower():
                continue
            with open(full, encoding="utf-8-sig", errors="replace") as fh:
                out.append((rel, fh.read()))
    return out


# Bump when what a pak cache file holds changes; bin2cfg.py's own bytes are part of the key too.
_PAK_CACHE_SCHEMA = 1


def pak_cache_tag():
    """Suffix of pak cache file names: the cache schema and the decoder that produced the texts."""
    h = hashlib.sha256(f"schema={_PAK_CACHE_SCHEMA}\n".encode())
    with open(os.path.join(TOOLS, "bin2cfg.py"), "rb") as fh:
        h.update(fh.read())
    return h.hexdigest()[:12]


def _unpack_pak(idx, pak, repak, work_dir, cache_dir=None, cache_tag=""):
    """Hash, unpack (decoding any .cfg.bin) and read one pak: (manifest row, cfgs, error, bin2cfg error).

    With `cache_dir`, the cfgs of a pak whose bytes were already unpacked are read back from one cache file
    named by the pak's SHA-256, and a clean unpack is stored there.
    """
    pname = os.path.basename(pak)
    row = (pname, os.path.getsize(pak), sha256_file(pak))
    if not pak_has_entries(pak):
        return row, [], "", ""
    cache_path = (
        os.path.join(cache_dir, f"{row[2]}_{cache_tag}.json") if cache_dir else ""
    )
    if cache_path and os.path.isfile(cache_path):
        try:
            with open(cache_path, encoding="utf-8") as fh:
                return row, [tuple(e) for e in json.load(fh)], "", ""
        except (OSError, ValueError):
            pass
    u_dir = os.path.join(
        work_dir, f"mod_{idx:03d}_{re.sub(r'[^A-Za-z0-9_.-]', '_', pname)}"
    )
    os.makedirs(u_dir, exist_ok=True)
    r = subprocess.run(
        [repak, "unpack", "-q", "-f", "-o", u_dir, pak],
        capture_output=True,
        text=True,
        check=False,
    )
    if r.returncode != 0:
        return (
            row,
            [],
            f"repak unpack failed on {pname}: {(r.stderr or r.stdout).strip()[:200]}",
            "",
        )
    has_bin = any(
        f.lower().endswith(".cfg.bin") for _, _, fs in os.walk(u_dir) for f in fs
    )
    if has_bin:
        br = subprocess.run(
            [sys.executable, "-I", os.path.join(TOOLS, "bin2cfg.py"), u_dir],
            capture_output=True,
            text=True,
            check=False,
        )
        if br.returncode != 0:
            return (
                row,
                _read_unpacked_cfgs(u_dir),
                "",
                f"bin2cfg failed on {pname}: {(br.stderr or br.stdout).strip()[-200:]}",
            )
    cfgs = _read_unpacked_cfgs(u_dir)
    if cache_path:
        tmp = cache_path + f".{os.getpid()}_{idx}.tmp"
        with open(tmp, "w", encoding="utf-8", newline="\n") as fh:
            json.dump(cfgs, fh, ensure_ascii=False)
        os.replace(tmp, cache_path)
    return row, cfgs, "", ""


def collect_mod_cfgs(mods_dir, repak, work_dir, skip_bad_bin=False, cache_dir=None):
    """Unpack all non-NOLA .pak files in mods_dir and read their cfgs, listed in UE5 precedence order.

    `cache_dir` keeps one file per unpacked pak (see _unpack_pak); files of paks no longer present go.
    """
    paks = iter_non_nola_paks(mods_dir)
    cache_tag = ""
    if cache_dir:
        os.makedirs(cache_dir, exist_ok=True)
        cache_tag = pak_cache_tag()
    # Each pak unpacks into its own folder, so unpacking and reading run in parallel; the results are
    # consumed in mount order.
    with concurrent.futures.ThreadPoolExecutor(
        max_workers=max(1, min(8, os.cpu_count() or 1))
    ) as ex:
        unpacked = list(
            ex.map(
                lambda ip: _unpack_pak(
                    ip[0], ip[1], repak, work_dir, cache_dir, cache_tag
                ),
                enumerate(paks),
            )
        )

    pak_manifest = []
    mod_cfgs = []  # (pak_name, subtable, rel_path, text)
    for (pname, sz, sha), cfgs, err, bin_err in unpacked:
        pak_manifest.append((pname, sz, sha))
        if err:
            sys.exit("ERROR: " + err)
        if bin_err:
            if skip_bad_bin:
                print("WARN:", bin_err, file=sys.stderr)
            else:
                sys.exit("ERROR: " + bin_err)
        for rel, txt in cfgs:
            sub = classify_subtable(rel)
            if sub:
                mod_cfgs.append((pname, sub, rel, txt))
    if cache_dir:
        keep = {f"{sha}_{cache_tag}.json" for _, _, sha in pak_manifest}
        for fn in os.listdir(cache_dir):
            if fn not in keep:
                with contextlib.suppress(OSError):
                    os.remove(os.path.join(cache_dir, fn))
    return pak_manifest, mod_cfgs


def base_files_for_subtable(gamedata, subtable):
    """Collect all stock + DLCGameData files belonging to `subtable`."""
    files = []
    gl_root = os.path.dirname(gamedata)
    roots = [gamedata]
    dlc_root = os.path.join(gl_root, "DLCGameData")
    if os.path.isdir(dlc_root):
        for dlc in sorted(os.listdir(dlc_root)):
            dp = os.path.join(dlc_root, dlc)
            if os.path.isdir(dp):
                roots.append(dp)

    if "/" in subtable:
        # Subtable like WeaponData/WeaponGeneralSetupPrototypes or ItemPrototypes/QuestItemPrototypes
        parts = subtable.split("/")
        for root in roots:
            mono = os.path.join(root, *parts) + ".cfg"
            sub = os.path.join(root, *parts)
            if os.path.isfile(mono):
                files.append(mono)
            if os.path.isdir(sub):
                for r, _, fs in os.walk(sub):
                    for fn in sorted(fs):
                        if fn.lower().endswith(".cfg"):
                            files.append(os.path.join(r, fn))
    else:
        for root in roots:
            mono = os.path.join(root, subtable + ".cfg")
            sub = os.path.join(root, subtable)
            if os.path.isfile(mono):
                files.append(mono)
            if os.path.isdir(sub):
                for r, _, fs in os.walk(sub):
                    for fn in sorted(fs):
                        if not fn.lower().endswith(".cfg"):
                            continue
                        full = os.path.join(r, fn)
                        # Keep QuestItemPrototypes.cfg out of base ItemPrototypes!
                        if (
                            subtable == "ItemPrototypes"
                            and fn.lower() == "questitemprototypes.cfg"
                        ):
                            continue
                        files.append(full)
    return files


def load_subtables(gamedata, subtables):
    """Load ONLY the requested subtables into {subtable: LazyStore(sid -> CfgStruct | RawBlock)}."""
    db = {}
    for st in subtables:
        store = LazyStore()
        for fp in base_files_for_subtable(gamedata, st):
            with open(fp, encoding="utf-8-sig", errors="replace") as fh:
                txt = fh.read()
            text = txt.replace("\r\n", "\n")
            spans = split_top_blocks(text, source=fp)
            if spans is not None:
                for name, a, b in spans:
                    store[name] = RawBlock(text[a:b], fp)
                continue
            for name, node in parse_cfg_text(txt, source=fp):
                if node == "__REMOVE__":
                    store.pop(name, None)
                else:
                    store[name] = node
        db[st] = store
    return db


def is_template_or_patch_sid(sid):
    low = sid.lower()
    if "template" in low:
        return True
    return bool(low.endswith(("patch", "_patch")) or "basepatch" in low)


def resolve_refkey_scoped(node, subtable, db, patch_templates=None, depth=0):
    """Resolve refkey inheritance scoped to refurl's subtable (then current subtable) without wiping refkey."""
    rk = node.meta.get("refkey")
    if not rk or depth > 8:
        c = node.clone()
        normalize_wildcards(c)
        return c

    tgt_sub = refurl_to_subtable(node.meta.get("refurl"), subtable)
    parent = None
    if tgt_sub in db and rk in db[tgt_sub]:
        parent = db[tgt_sub][rk]
    elif subtable in db and rk in db[subtable]:
        parent = db[subtable][rk]
    elif patch_templates and rk in patch_templates.get(subtable, {}):
        parent = patch_templates[subtable][rk]

    if parent is None or parent is node:
        c = node.clone()
        normalize_wildcards(c)
        return c

    resolved_parent = resolve_refkey_scoped(
        parent, tgt_sub, db, patch_templates, depth + 1
    )
    merged = merge_inherited_struct(resolved_parent, node)
    # Preserve refkey so downstream generators (gen_weapons_main chain depth, gen_loot_sids MoneyCardTemplate)
    # keep accurate inheritance chains! Normalize @BaseGame/... refurl to canonical form only when target is same group.
    merged.meta = dict(node.meta)
    merged.meta["bpatch"] = False
    merged.meta["bskipref"] = False
    if merged.meta.get("refurl") and tgt_sub == subtable:
        merged.meta["refurl"] = None
    return merged


def apply_bpatch_with_templates(
    tgt, patch, subtable, patch_templates, stats, seen=None
):
    """Apply a {bpatch} block, first applying any refkey patch template chain."""
    if seen is None:
        seen = set()
    rk = patch.meta.get("refkey")
    if rk and rk not in seen:
        tpl = patch_templates.get(subtable, {}).get(rk)
        if tpl is not None and tpl is not patch:
            seen.add(rk)
            apply_bpatch_with_templates(
                tgt, tpl, subtable, patch_templates, stats, seen
            )
    apply_bpatch(tgt, patch, stats)


def write_subtable(out_gamedata, subtable, store):
    """Write merged subtable preserving exact subpath layout (never flattening WeaponData or QuestItemPrototypes!)."""
    if "/" in subtable:
        parts = subtable.split("/")
        out_path = os.path.join(out_gamedata, *parts) + ".cfg"
        sub_dir = os.path.join(out_gamedata, *parts)
        if os.path.isdir(sub_dir):
            shutil.rmtree(sub_dir)
    else:
        out_path = os.path.join(out_gamedata, subtable + ".cfg")
        sub_dir = os.path.join(out_gamedata, subtable)
        if subtable == "ItemPrototypes" and os.path.isdir(sub_dir):
            # Preserve ItemPrototypes/QuestItemPrototypes.cfg if split dir existed
            for fn in os.listdir(sub_dir):
                if fn.lower() != "questitemprototypes.cfg":
                    p = os.path.join(sub_dir, fn)
                    if os.path.isdir(p):
                        shutil.rmtree(p)
                    else:
                        os.remove(p)
        elif os.path.isdir(sub_dir):
            shutil.rmtree(sub_dir)

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    lines = []
    for node in store.values():
        if type(node) is RawBlock:
            lines.append(node.text)
        else:
            lines.extend(render_struct(node, 0))
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")


def merge_mods_into_gamedata(
    base_gamedata,
    mods_dir,
    out_gamedata=None,
    dry_run=False,
    skip_bad_bin=False,
    cache_dir=None,
):
    sys.path.insert(0, TOOLS)
    import repak_bootstrap

    repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))

    work = tempfile.mkdtemp(prefix="nola_modov_")
    try:
        pak_manifest, mod_cfgs = collect_mod_cfgs(
            mods_dir, repak, work, skip_bad_bin=skip_bad_bin, cache_dir=cache_dir
        )

        # Lazy loading: only load subtables actually touched by mods (plus QuestNodePrototypes if writing merged output)
        touched = sorted({sub for _, sub, _, _ in mod_cfgs})
        load_list = list(touched)
        if not dry_run and out_gamedata:
            # Discover and fold ALL DLCGameData subtables into out_gamedata so no sibling DLCGameData copy is needed
            dlc_root = os.path.join(
                os.path.dirname(os.path.abspath(base_gamedata)), "DLCGameData"
            )
            if os.path.isdir(dlc_root):
                for r, _, fs in os.walk(dlc_root):
                    for fn in fs:
                        if not fn.lower().endswith(".cfg"):
                            continue
                        rel = os.path.relpath(os.path.join(r, fn), dlc_root).replace(
                            "\\", "/"
                        )
                        st = classify_subtable(rel)
                        if st and st not in load_list:
                            load_list.append(st)
            if "QuestNodePrototypes" not in load_list:
                load_list.append("QuestNodePrototypes")

        if (
            "ItemPrototypes/QuestItemPrototypes" in load_list
            and "ItemPrototypes" not in load_list
        ):
            load_list.append("ItemPrototypes")

        db = load_subtables(base_gamedata, load_list)
        vanilla_quest_sids = set(db.get("QuestNodePrototypes", {}).keys())

        stats = collections.Counter()
        new_by_sub = collections.defaultdict(list)
        patched_by_sub = collections.defaultdict(set)
        replaced_by_sub = collections.defaultdict(set)
        removed_by_sub = collections.defaultdict(set)
        missing_bpatch = collections.defaultdict(list)
        patch_templates = collections.defaultdict(
            dict
        )  # subtable -> {sid -> CfgStruct}

        for pname, sub, rel, txt in mod_cfgs:
            store = db.setdefault(sub, collections.OrderedDict())
            for name, node in parse_cfg_text(txt, source=f"{pname}:{rel}"):
                if node == "__REMOVE__":
                    if name in store:
                        del store[name]
                        removed_by_sub[sub].add(name)
                        stats["root_removed"] += 1
                    continue

                # Index every mod struct in patch_templates so sibling {bpatch; refkey=...} blocks find it
                patch_templates[sub][name] = node

                if node.meta.get("bpatch"):
                    tgt = store.get(name)
                    tgt_sub = sub
                    if (
                        tgt is None
                        and sub == "ItemPrototypes/QuestItemPrototypes"
                        and name in db.get("ItemPrototypes", {})
                    ):
                        tgt = db["ItemPrototypes"][name]
                        tgt_sub = "ItemPrototypes"
                    if tgt is None:
                        if is_template_or_patch_sid(name):
                            stats["bpatch_template_only"] += 1
                        else:
                            missing_bpatch[sub].append((pname, name))
                            stats["bpatch_unmatched"] += 1
                        continue
                    apply_bpatch_with_templates(tgt, node, sub, patch_templates, stats)
                    patched_by_sub[tgt_sub].add(name)
                    stats["bpatch_applied"] += 1
                else:
                    existed = name in store
                    resolved = resolve_refkey_scoped(node, sub, db, patch_templates)
                    store[name] = resolved
                    if existed:
                        replaced_by_sub[sub].add(name)
                        stats["full_replaced"] += 1
                    else:
                        ty = (
                            resolved.items.get("Type")
                            or resolved.items.get("NodeType")
                            or ""
                        )
                        new_by_sub[sub].append(
                            (name, pname, ty if isinstance(ty, str) else "")
                        )
                        stats["new_proto"] += 1

        q_patched = patched_by_sub.get("QuestNodePrototypes", set())
        q_replaced = replaced_by_sub.get("QuestNodePrototypes", set())
        q_removed = removed_by_sub.get("QuestNodePrototypes", set())
        q_store = db.get("QuestNodePrototypes", {})
        quest_vanilla_mutated = any(
            sid in vanilla_quest_sids for sid in (q_patched | q_replaced | q_removed)
        )
        new_quests = new_by_sub.get("QuestNodePrototypes", ())
        if not quest_vanilla_mutated and new_quests:
            # No vanilla quest node was patched, replaced or removed, so the store still holds every vanilla
            # node as loaded: their quest roots can be read now, and only when a mod adds quest nodes.
            vanilla_quest_roots = set()
            for sid in vanilla_quest_sids:
                qsid = q_store[sid].items.get("QuestSID")
                if isinstance(qsid, str) and qsid:
                    vanilla_quest_roots.add(qsid)
            for sid, _, _ in new_quests:
                node = q_store.get(sid)
                qsid = node.items.get("QuestSID") if node is not None else None
                if isinstance(qsid, str) and qsid in vanilla_quest_roots:
                    quest_vanilla_mutated = True
                    break

        report = {
            "paks_found": len(pak_manifest),
            "pak_manifest": pak_manifest,
            "mod_cfgs_read": len(mod_cfgs),
            "subtables_touched": touched,
            "stats": dict(stats),
            "new_by_sub": {g: v for g, v in new_by_sub.items()},
            "patched_counts": {g: len(v) for g, v in patched_by_sub.items()},
            "replaced_counts": {g: len(v) for g, v in replaced_by_sub.items()},
            "removed_counts": {g: len(v) for g, v in removed_by_sub.items()},
            "quest_vanilla_mutated": quest_vanilla_mutated,
            "missing_bpatch": {g: v for g, v in missing_bpatch.items()},
        }

        if not dry_run and out_gamedata:
            out_gd = os.path.abspath(out_gamedata)
            if os.path.isdir(out_gd):
                shutil.rmtree(out_gd)
            # Copy base GameData ONLY (do NOT copy sibling DLCGameData — DLC is already folded into loaded subtables!)
            shutil.copytree(base_gamedata, out_gd)
            # Fold any remaining base DLCGameData files for untouched subtables into out_gd? No: only copy untouched DLC
            # if a generator specifically expects it; all touched + Quest/Item/WeaponData subtables are already folded in db!
            for sub, store in db.items():
                write_subtable(out_gd, sub, store)

            # Record vanilla QuestNodePrototypes SIDs and mod pak manifest next to out_gamedata
            meta_dir = os.path.dirname(out_gd)
            with open(
                os.path.join(meta_dir, "vanilla_quest_sids.txt"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                fh.writelines(s + "\n" for s in sorted(vanilla_quest_sids))
            with open(
                os.path.join(meta_dir, "mod_build_manifest.txt"),
                "w",
                encoding="utf-8",
                newline="\n",
            ) as fh:
                for pname, sz, h in pak_manifest:
                    fh.write(f"{h}  {sz}  {pname}\n")

        return report
    finally:
        shutil.rmtree(work, ignore_errors=True)


def print_report(rep):
    print("MOD OVERLAY SUMMARY")
    print(f"  paks scanned      : {rep['paks_found']}")
    print(f"  mod .cfg read     : {rep['mod_cfgs_read']}")
    print(
        f"  subtables touched : {len(rep['subtables_touched'])} ({', '.join(rep['subtables_touched'])})"
    )
    st = rep["stats"]
    print(f"  new prototypes    : {st.get('new_proto', 0)}")
    print(
        f"  bpatch applied    : {st.get('bpatch_applied', 0)} (scalar={st.get('scalar_patch', 0)}, bskipref={st.get('bskipref_replace', 0)}, removenode={st.get('removenode', 0)}, wildcard={st.get('wildcard_append', 0)})"
    )
    print(f"  full replacements : {st.get('full_replaced', 0)}")
    print(f"  bpatch templates  : {st.get('bpatch_template_only', 0)}")
    print(f"  bpatch unmatched  : {st.get('bpatch_unmatched', 0)}")
    for sub in sorted(
        set(rep["new_by_sub"])
        | set(rep["patched_counts"])
        | set(rep["replaced_counts"])
    ):
        nw = rep["new_by_sub"].get(sub, [])
        pt = rep["patched_counts"].get(sub, 0)
        rp = rep["replaced_counts"].get(sub, 0)
        print(f"  [{sub}] new={len(nw)} bpatched={pt} replaced={rp}")
        if nw:
            by_ty = collections.Counter(t or "(template/other)" for _, _, t in nw)
            print("    new by type:", dict(by_ty.most_common(8)))
            print("    samples    :", [s for s, _, _ in nw[:8]])


def main():
    ap = argparse.ArgumentParser(
        description="Overlay STALKER 2 mod paks ({bpatch} + new protos) onto decoded GameData."
    )
    ap.add_argument(
        "--gamedata",
        default=os.path.join(
            REPO,
            ".tools",
            "gamedata",
            "cfg",
            "Stalker2",
            "Content",
            "GameLite",
            "GameData",
        ),
    )
    ap.add_argument(
        "--mods-dir", required=True, help="Directory of mod .pak files (e.g. ~mods)"
    )
    ap.add_argument(
        "--out",
        default="",
        help="Output merged GameData directory (omit with --dry-run)",
    )
    ap.add_argument(
        "--dry-run",
        action="store_true",
        help="Analyze and print report without writing merged files",
    )
    ap.add_argument(
        "--skip-bad-bin",
        action="store_true",
        help="Warn instead of failing if a mod .cfg.bin fails decode",
    )
    a = ap.parse_args()
    rep = merge_mods_into_gamedata(
        a.gamedata,
        a.mods_dir,
        out_gamedata=a.out or None,
        dry_run=a.dry_run,
        skip_bad_bin=a.skip_bad_bin,
    )
    print_report(rep)


if __name__ == "__main__":
    main()
