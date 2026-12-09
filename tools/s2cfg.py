"""Shared STALKER 2 .cfg parser supporting both monolithic (GameData/*.cfg) and split (ZoneKit) dumps."""
from __future__ import annotations

import os
import re
import tempfile
from typing import Any, Dict, Iterator, List, Optional, Tuple

_TOP_RE = re.compile(r"^([^\s:=]+)\s*:\s*struct\.begin(?:\s*\{([^}]*)\})?")
_OPEN_RE = re.compile(r"^\s*([^\s:=]+)\s*:\s*struct\.begin(?:\s*\{([^}]*)\})?")
_END_RE = re.compile(r"^\s*struct\.end\b")
_KV_RE = re.compile(r"^\s*([^\s=]+)\s*=\s*(.*)$")


def default_gamedata() -> str:
    for env in ("S2_GAMEDATA", "S2_ZONEKIT"):
        v = os.environ.get(env)
        if v:
            gd = os.path.join(v, "Stalker2", "Content", "GameLite", "GameData")
            if os.path.isdir(gd):
                return gd
            if os.path.isdir(v):
                return v
    candidates = [
        os.path.join(tempfile.gettempdir(), "nola_cfg_full", "Stalker2", "Content", "GameLite", "GameData"),
        r"D:\modding\zk_keep\Stalker2\Content\GameLite\GameData",
    ]
    for c in candidates:
        if os.path.isdir(c):
            return c
    return candidates[0]


def normalize_gamedata(path: str) -> str:
    gd = os.path.join(path, "Stalker2", "Content", "GameLite", "GameData")
    return gd if os.path.isdir(gd) else path


def cfg_sources(gd: str, rel_no_ext: str) -> List[str]:
    """Return all .cfg files for a prototype group, supporting both monolithic <rel>.cfg and split <rel>/**/*.cfg.

    Also discovers and folds sibling ../DLCGameData/*/ overlays after base GameData
    (matching tools/mod_overlay.py precedence: base GameData first, then sorted DLCGameData/<dlc>/).
    """
    gd = os.path.normpath(normalize_gamedata(gd))
    roots: List[str] = [gd]
    dlc_root = os.path.join(os.path.dirname(os.path.abspath(gd)), "DLCGameData")
    if os.path.isdir(dlc_root):
        for dlc in sorted(os.listdir(dlc_root)):
            dp = os.path.join(dlc_root, dlc)
            if os.path.isdir(dp):
                roots.append(dp)

    out: List[str] = []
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
    if low.endswith("/gamedata/itemprototypes.cfg") or low == "gamedata/itemprototypes.cfg":
        return True
    return False


def parse_attrs(attr_str: Optional[str]) -> Dict[str, Any]:
    d: Dict[str, Any] = {}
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
        elif c == "/" and i + 1 < n and val[i + 1] == "/" and not in_sq and not in_dq:
            if i == 0 or val[i - 1] != ":":
                return val[:i].strip()
        i += 1
    return val.strip()


def iter_top_blocks(paths: List[str]) -> Iterator[Tuple[str, Dict[str, Any], List[str]]]:
    """Stream top-level `Key : struct.begin ... struct.end` blocks without loading huge files into RAM."""
    for path in paths:
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8-sig", errors="replace") as f:
            key: Optional[str] = None
            attrs: Dict[str, Any] = {}
            buf: List[str] = []
            depth = 0
            for raw in f:
                s = raw.strip()
                if not s or s.startswith("//"):
                    continue
                if key is None:
                    m = _TOP_RE.match(s)
                    if m:
                        key = m.group(1)
                        attrs = parse_attrs(m.group(2))
                        buf = []
                        depth = 1
                    continue
                if _END_RE.match(s):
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
                if ": struct.begin" in s or ":struct.begin" in s:
                    if _OPEN_RE.match(s):
                        depth += 1
                buf.append(s)


def parse_block(lines: List[str], attrs: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
    """Parse body lines of a top-level block into a nested dict."""
    root: Dict[str, Any] = {}
    if attrs:
        root["__attrs__"] = attrs
    stack: List[Dict[str, Any]] = [root]
    for s in lines:
        if _END_RE.match(s):
            if len(stack) > 1:
                stack.pop()
            continue
        m = _OPEN_RE.match(s)
        if m:
            child: Dict[str, Any] = {}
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


def load_cfg(paths: List[str], key_by_sid: bool = False) -> Dict[str, Dict[str, Any]]:
    """Load one or more .cfg files into {top_key_or_SID: nested_dict}."""
    nodes: Dict[str, Dict[str, Any]] = {}
    for key, attrs, lines in iter_top_blocks(paths):
        d = parse_block(lines, attrs)
        d["__key__"] = key
        nodes[key] = d
        if key_by_sid:
            sid = d.get("SID")
            if isinstance(sid, str) and sid and sid != key and sid not in nodes:
                nodes[sid] = d
    return nodes


def _ref_parent(nodes: Dict[str, Dict[str, Any]], key: str) -> Optional[str]:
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


def _has_bskipref(node: Dict[str, Any]) -> bool:
    attrs = node.get("__attrs__")
    if not isinstance(attrs, dict):
        return False
    return any(k.lower() == "bskipref" and v for k, v in attrs.items())


def resolve_get(nodes: Dict[str, Dict[str, Any]], key: str, *field_path: str, default: Any = None) -> Any:
    """Resolve a possibly-nested field following top-level refkey inheritance."""
    cur: Optional[str] = key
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


def resolve_merged(nodes: Dict[str, Dict[str, Any]], key: str) -> Dict[str, Any]:
    """Return shallow+nested merged dict following refkey chain from root ancestor down to key."""
    chain: List[Dict[str, Any]] = []
    cur: Optional[str] = key
    seen = set()
    while cur and cur not in seen and cur in nodes:
        seen.add(cur)
        node = nodes[cur]
        chain.append(node)
        if _has_bskipref(node):
            break
        cur = _ref_parent(nodes, cur)

    def _merge(dst: Dict[str, Any], src: Dict[str, Any]) -> None:
        for k, v in src.items():
            if k in ("__attrs__", "__key__"):
                continue
            if isinstance(v, dict) and isinstance(dst.get(k), dict) and not _has_bskipref(v):
                _merge(dst[k], v)
            elif isinstance(v, dict):
                sub: Dict[str, Any] = {}
                _merge(sub, v)
                dst[k] = sub
            else:
                dst[k] = v

    out: Dict[str, Any] = {}
    for node in reversed(chain):
        _merge(out, node)
    return out


def list_values(obj: Any) -> List[Any]:
    """Extract ordered values from a `[0]..[N]` or `[*]` dict struct."""
    if not isinstance(obj, dict):
        return []
    indexed: List[Tuple[int, Any]] = []
    other: List[Any] = []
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
