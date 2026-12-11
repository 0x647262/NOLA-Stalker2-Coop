"""Shared STALKER 2 .cfg parser supporting both monolithic (GameData/*.cfg) and split (ZoneKit) dumps."""

from __future__ import annotations

import os
import re
import sys
import tempfile
from collections.abc import Iterator
from typing import Any

_REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

PLAYER_GUID = "A" * 32
HEX32_RE = re.compile(r"^[0-9A-Fa-f]{32}$")
TEST_QUEST_RE = re.compile(
    r"^(AI2Quest|AI_|ALifeGym|UI_|.*Test|.*Benchmark|A-life)", re.IGNORECASE
)

_TOP_RE = re.compile(r"^([^\s:=]+)\s*:\s*struct\.begin(?:\s*\{([^}]*)\})?")
_OPEN_RE = re.compile(r"^\s*([^\s:=]+)\s*:\s*struct\.begin(?:\s*\{([^}]*)\})?")
_END_RE = re.compile(r"^\s*struct\.end\b")
_GLUED_END_RE = re.compile(r"^(\s*)struct\.end(\S.*)$")
_KV_RE = re.compile(r"^\s*([^\s=]+)\s*=\s*(.*)$")


def split_glued_lines(ln: str) -> tuple[list[str], bool]:
    """Split glued 'struct.end<rest>' (preserving 'struct.end//comment') into ['struct.end', '<rest>']."""
    m = _GLUED_END_RE.match(ln)
    if not m or m.group(2).lstrip().startswith("//"):
        return [ln], False
    return [m.group(1) + "struct.end", m.group(2)], True


def default_gamedata() -> str:
    for env in ("NOLA_GAMEDATA_DIR", "S2_GAMEDATA", "S2_ZONEKIT"):
        v = os.environ.get(env)
        if v:
            gd = normalize_gamedata(v)
            if os.path.isdir(gd) or env == "NOLA_GAMEDATA_DIR":
                return gd
    candidates = [
        os.path.join(
            tempfile.gettempdir(),
            "nola_cfg_full",
            "Stalker2",
            "Content",
            "GameLite",
            "GameData",
        ),
        r"D:\modding\zk_keep\Stalker2\Content\GameLite\GameData",
    ]
    for c in candidates:
        if os.path.isdir(c):
            return c
    return candidates[0]


def default_paksrc(subdir: str = "") -> str:
    sub_parts = [p for p in subdir.replace("\\", "/").split("/") if p] if subdir else []
    for env in ("NOLA_PAKSRC", "S2_PAKSRC"):
        v = os.environ.get(env)
        if v:
            if sub_parts:
                sub = os.path.join(v, *sub_parts)
                return sub if os.path.isdir(sub) else v
            return v
    return os.path.join(_REPO_ROOT, ".tools", "paksrc", *sub_parts)


def normalize_gamedata(path: str) -> str:
    gd = os.path.join(path, "Stalker2", "Content", "GameLite", "GameData")
    return gd if os.path.isdir(gd) else path


def cfg_sources(gd: str, rel_no_ext: str) -> list[str]:
    """Return all .cfg files for a prototype group, supporting both monolithic <rel>.cfg and split <rel>/**/*.cfg.

    Also discovers and folds sibling ../DLCGameData/*/ overlays after base GameData
    (matching tools/mod_overlay.py precedence: base GameData first, then sorted DLCGameData/<dlc>/).
    """
    gd = os.path.normpath(normalize_gamedata(gd))
    roots: list[str] = [gd]
    dlc_root = os.path.join(os.path.dirname(os.path.abspath(gd)), "DLCGameData")
    if os.path.isdir(dlc_root):
        for dlc in sorted(os.listdir(dlc_root)):
            dp = os.path.join(dlc_root, dlc)
            if os.path.isdir(dp):
                roots.append(dp)

    out: list[str] = []
    for root in roots:
        mono = os.path.join(root, rel_no_ext + ".cfg")
        if os.path.isfile(mono):
            out.append(mono)
        sub = os.path.join(root, rel_no_ext)
        if os.path.isdir(sub):
            for dp, dirs, fs in os.walk(sub):
                dirs.sort()
                for f in sorted(fs):
                    if f.lower().endswith(".cfg"):
                        out.append(os.path.join(dp, f))
    return out


def quest_paths(
    gd: str, spec: str | None = None, rel: str = "QuestNodePrototypes"
) -> list[str]:
    """Resolve .cfg source files from an optional explicit spec (file/GameData/dir) or GameData root."""
    target = spec if spec else gd
    if not target:
        return []
    if os.path.isfile(target):
        return [target]
    paths = cfg_sources(target, rel)
    if paths:
        return paths
    if os.path.isdir(target):
        out: list[str] = []
        for dp, dirs, fs in os.walk(target):
            dirs.sort()
            for f in sorted(fs):
                if f.lower().endswith(".cfg"):
                    out.append(os.path.join(dp, f))
        return out
    return []


def d1_esc(s: str) -> str:
    return (
        s.replace("\\", "\\\\")
        .replace("\t", "\\t")
        .replace("\r", "\\r")
        .replace("\n", "\\n")
    )


def is_valid_npc_guid(g: str) -> bool:
    if not g or len(g) != 32:
        return False
    u = g.upper()
    return u != PLAYER_GUID and bool(u.strip("0")) and bool(HEX32_RE.match(u))


def is_template_sid(sid: str) -> bool:
    sl = sid.lower()
    return "template" in sl or "tamplate" in sl


def is_equip_nonquest_name(sid: str) -> bool:
    return sid == "empty" or sid.startswith("Gun") or sid.endswith("_Armor")


def walk_dicts(obj: Any) -> Iterator[dict[str, Any]]:
    if isinstance(obj, dict):
        yield obj
        for v in obj.values():
            if isinstance(v, dict):
                yield from walk_dicts(v)


def load_quest_item_meta(
    gd: str,
) -> tuple[set[str], set[str], set[str], set[str], set[str]]:
    """Return (questflag, iqp_only, gd_items, weapon_sids, all_item_sids) from ItemPrototypes."""
    ip_paths = cfg_sources(gd, "ItemPrototypes")
    nodes: dict[str, dict[str, Any]] = {}
    sid_of: dict[str, str] = {}
    for k, attrs, lines in iter_top_blocks(ip_paths):
        d = parse_block(lines, attrs)
        d["__key__"] = k
        nodes[k] = d
        sid_of[k] = (
            d.get("SID", k) if isinstance(d.get("SID"), str) and d.get("SID") else k
        )

    questflag: set[str] = set()
    iqp_only: set[str] = set()
    gd_items: set[str] = set()
    weapon_sids: set[str] = set()
    all_sids: set[str] = set()

    for k, d in nodes.items():
        sid = sid_of[k]
        all_sids.add(sid)
        itype = resolve_get(nodes, k, "Type")
        if isinstance(itype, str) and itype.endswith("::Weapon"):
            weapon_sids.add(sid)
        if is_template_sid(sid):
            continue
        iqi = resolve_get(nodes, k, "IsQuestItem")
        iqp = resolve_get(nodes, k, "IsQuestItemPrototype")
        rk = (d.get("__attrs__") or {}).get("refkey", "")
        if isinstance(iqi, str) and iqi.lower() == "true":
            questflag.add(sid)
        elif isinstance(iqp, str) and iqp.lower() == "true":
            iqp_only.add(sid)
        if rk == "GDItemTemplate":
            gd_items.add(sid)

    return questflag, iqp_only, gd_items, weapon_sids, all_sids


def write_or_check(target_path: str, content: str, check: bool) -> int:
    """Write UTF-8 LF content to target_path, or compare against existing file when check=True."""
    if check:
        if not os.path.isfile(target_path):
            print(f"MISSING {target_path}")
            return 1
        with open(target_path, encoding="utf-8", newline="") as f:
            if f.read() != content:
                print(f"DIFF {target_path}")
                return 1
        print(f"OK {target_path}")
        return 0
    parent = os.path.dirname(os.path.abspath(target_path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(target_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)
    return 0


def is_item_refurl(refurl: str) -> bool:
    """Return True if refurl is an allowed non-quest ItemPrototypes reference (base, @BaseGame, or DLCGameData relative)."""
    if not refurl:
        return True
    norm = refurl.replace("\\", "/")
    low = norm.lower()
    if low.endswith("/questitemprototypes.cfg") or low == "questitemprototypes.cfg":
        return False
    if norm == "../ItemPrototypes.cfg":
        return True
    if norm.startswith("@BaseGame/ItemPrototypes"):
        return True
    if "/gamedata/itemprototypes/" in low or low.startswith("gamedata/itemprototypes/"):
        return True
    return bool(
        low.endswith("/gamedata/itemprototypes.cfg")
        or low == "gamedata/itemprototypes.cfg"
    )


def parse_attrs(attr_str: str | None) -> dict[str, Any]:
    d: dict[str, Any] = {}
    if not attr_str:
        return d
    for part in attr_str.split(";"):
        part = part.strip()
        if not part:
            continue
        if "=" in part:
            k, v = part.split("=", 1)
            d[k.strip()] = v.strip()
        else:
            d[part] = True
    return d


def strip_comment(val: str) -> str:
    in_sq = False
    in_dq = False
    n = len(val)
    i = 0
    while i < n:
        c = val[i]
        if c == "'" and not in_dq:
            in_sq = not in_sq
        elif c == '"' and not in_sq:
            in_dq = not in_dq
        elif (
            c == "/"
            and i + 1 < n
            and val[i + 1] == "/"
            and not in_sq
            and not in_dq
            and (i == 0 or val[i - 1] != ":")
        ):
            return val[:i].strip()
        i += 1
    return val.strip()


def iter_top_blocks(
    paths: list[str],
    *,
    warn: bool = True,
) -> Iterator[tuple[str, dict[str, Any], list[str]]]:
    """Stream top-level `Key : struct.begin ... struct.end` blocks without loading huge files into RAM."""
    for path in paths:
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8-sig", errors="replace") as f:
            key: str | None = None
            attrs: dict[str, Any] = {}
            buf: list[str] = []
            depth = 0
            for lineno, raw in enumerate(f, 1):
                parts, was_glued = split_glued_lines(raw.rstrip("\r\n"))
                if was_glued and warn:
                    print(
                        f"WARN s2cfg: {path}:{lineno}: glued struct.end "
                        f"({raw.strip()[:80]!r}) -- splitting for vanilla parity",
                        file=sys.stderr,
                    )
                for part in parts:
                    s = part.strip()
                    if not s or s.startswith("//"):
                        continue
                    code = strip_comment(s)
                    if not code:
                        continue
                    if key is None:
                        if _END_RE.match(code):
                            if warn:
                                print(
                                    f"WARN s2cfg: {path}:{lineno}: stray struct.end "
                                    f"at depth 0 -- ignoring for vanilla parity",
                                    file=sys.stderr,
                                )
                            continue
                        m = _TOP_RE.match(code)
                        if m:
                            key = m.group(1)
                            attrs = parse_attrs(m.group(2))
                            buf = []
                            depth = 1
                        continue
                    if _END_RE.match(code):
                        depth -= 1
                        if depth <= 0:
                            yield key, attrs, buf
                            key = None
                            attrs = {}
                            buf = []
                            depth = 0
                        else:
                            buf.append(s)
                        continue
                    if (
                        ": struct.begin" in code or ":struct.begin" in code
                    ) and _OPEN_RE.match(code):
                        depth += 1
                    buf.append(s)
            if key is not None and warn:
                print(
                    f"WARN s2cfg: {path}: unclosed block {key!r} (depth={depth}) at EOF",
                    file=sys.stderr,
                )


def parse_block(
    lines: list[str], attrs: dict[str, Any] | None = None
) -> dict[str, Any]:
    """Parse body lines of a top-level block into a nested dict."""
    root: dict[str, Any] = {}
    if attrs:
        root["__attrs__"] = attrs
    stack: list[dict[str, Any]] = [root]
    for s in lines:
        if _END_RE.match(s):
            if len(stack) > 1:
                stack.pop()
            continue
        m = _OPEN_RE.match(s)
        if m:
            child: dict[str, Any] = {}
            ca = parse_attrs(m.group(2))
            if ca:
                child["__attrs__"] = ca
            k = m.group(1)
            stack[-1][k] = child
            stack.append(child)
            continue
        kv = _KV_RE.match(s)
        if kv:
            stack[-1][kv.group(1)] = strip_comment(kv.group(2))
    return root


def load_cfg(paths: list[str], key_by_sid: bool = False) -> dict[str, dict[str, Any]]:
    """Load one or more .cfg files into {top_key_or_SID: nested_dict}."""
    nodes: dict[str, dict[str, Any]] = {}
    for key, attrs, lines in iter_top_blocks(paths):
        d = parse_block(lines, attrs)
        d["__key__"] = key
        nodes[key] = d
        if key_by_sid:
            sid = d.get("SID")
            if isinstance(sid, str) and sid and sid != key and sid not in nodes:
                nodes[sid] = d
    return nodes


def _ref_parent(nodes: dict[str, dict[str, Any]], key: str) -> str | None:
    node = nodes.get(key)
    if not node:
        return None
    attrs = node.get("__attrs__")
    if not isinstance(attrs, dict):
        return None
    rk = attrs.get("refkey")
    if not rk:
        return None
    if rk in nodes:
        return rk
    if rk.startswith("[") and rk.endswith("]") and rk[1:-1] in nodes:
        return rk[1:-1]
    return None


def _has_bskipref(node: dict[str, Any]) -> bool:
    attrs = node.get("__attrs__")
    if not isinstance(attrs, dict):
        return False
    return any(k.lower() == "bskipref" and v for k, v in attrs.items())


def resolve_get(
    nodes: dict[str, dict[str, Any]], key: str, *field_path: str, default: Any = None
) -> Any:
    """Resolve a possibly-nested field following top-level refkey inheritance."""
    cur: str | None = key
    seen = set()
    while cur and cur not in seen and cur in nodes:
        seen.add(cur)
        obj: Any = nodes[cur]
        ok = True
        skip_parent = _has_bskipref(obj)
        for fp in field_path:
            if isinstance(obj, dict) and fp in obj:
                obj = obj[fp]
                if isinstance(obj, dict) and _has_bskipref(obj):
                    skip_parent = True
            else:
                ok = False
                break
        if ok:
            return obj
        if skip_parent:
            break
        cur = _ref_parent(nodes, cur)
    return default


def resolve_merged(nodes: dict[str, dict[str, Any]], key: str) -> dict[str, Any]:
    """Return shallow+nested merged dict following refkey chain from root ancestor down to key."""
    chain: list[dict[str, Any]] = []
    cur: str | None = key
    seen = set()
    while cur and cur not in seen and cur in nodes:
        seen.add(cur)
        node = nodes[cur]
        chain.append(node)
        if _has_bskipref(node):
            break
        cur = _ref_parent(nodes, cur)

    def _merge(dst: dict[str, Any], src: dict[str, Any]) -> None:
        for k, v in src.items():
            if k in ("__attrs__", "__key__"):
                continue
            if (
                isinstance(v, dict)
                and isinstance(dst.get(k), dict)
                and not _has_bskipref(v)
            ):
                _merge(dst[k], v)
            elif isinstance(v, dict):
                sub: dict[str, Any] = {}
                _merge(sub, v)
                dst[k] = sub
            else:
                dst[k] = v

    out: dict[str, Any] = {}
    for node in reversed(chain):
        _merge(out, node)
    return out


def list_values(obj: Any) -> list[Any]:
    """Extract ordered values from a `[0]..[N]` or `[*]` dict struct."""
    if not isinstance(obj, dict):
        return []
    indexed: list[tuple[int, Any]] = []
    other: list[Any] = []
    for k, v in obj.items():
        if k in ("__attrs__", "__key__"):
            continue
        if k.startswith("[") and k.endswith("]"):
            inner = k[1:-1]
            if inner.isdigit():
                indexed.append((int(inner), v))
            else:
                other.append(v)
        else:
            other.append(v)
    indexed.sort(key=lambda t: t[0])
    return [v for _, v in indexed] + other


def asset_name(ref_str: str) -> str:
    """Extract final object name from UE asset path like StaticMesh'/Game/.../Foo.Foo' -> Foo."""
    if not ref_str:
        return ""
    s = ref_str.strip()
    if "'" in s:
        parts = s.split("'")
        if len(parts) >= 2:
            s = parts[1]
    if "." in s:
        s = s.rsplit(".", 1)[-1]
    elif "/" in s:
        s = s.rsplit("/", 1)[-1]
    return s.strip()


def asset_path(ref_str: str) -> str:
    """Extract /Game/... path from UE asset ref like NiagaraSystem'/Game/.../NS.NS'."""
    if not ref_str:
        return ""
    s = ref_str.strip()
    if "'" in s:
        parts = s.split("'")
        if len(parts) >= 2:
            return parts[1].strip()
    return s
