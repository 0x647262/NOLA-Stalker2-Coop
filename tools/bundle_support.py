"""Collect NOLA diagnostics into one redacted .zip for bug reports.

Pure standard library, so it runs under ``python -I``. Text files are passed through
``redact_text`` before they are written: Windows user profile paths (account names may contain
spaces), OneDrive organization folder names, UNC paths, SteamID64 and SteamID3 values, labelled
session identifiers (puid=, token=, EpicAccountId=, ...), peer lists (netpeer=, eospeers=,
steampeers=; loopback endpoints are kept), room codes, Bearer and Authorization credentials, email
addresses, non-loopback IPv4/IPv6 addresses, and the local account and machine names are replaced
with placeholders. Event structure (timestamps, levels, key=value fields) is left intact.

Binary files are copied byte-exact and never decoded or redacted, so their sha256 matches the file
on disk: flight-recorder dumps and rings (``*.frd``, ``fr_*.ring``), ``nola_bread.bin`` and
minidumps (``*.dmp``, only with --include-dumps). Save files are binary too, so --include-saves
bundles their metadata (size, mtime, SHA-256, redacted name) and never their bodies.

Every bundle ends with ``sha256.txt``: one ``<sha256>  <size>  <member>`` line for each other member.

Usage:
  python -I tools/bundle_support.py --game-dir "<Stalker2 install>" --bridge-dir "<bridge>" --out nola_support.zip
"""

import argparse
import collections
import datetime
import glob
import hashlib
import ipaddress
import os
import re
import socket
import sys
import zipfile

DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
EXACT_FILES = (
    "UE4SS.log",
    "flags.txt",
    "pack_manifest.txt",
    "mod_build_manifest.txt",
)
BRIDGE_FILES = ("nola_bread.bin",)
BRIDGE_ROOTS = ("bridge", "saved")
LOG_PATTERNS = ("nola*.log", "nola_report*.txt", "*.frd")
DUMP_PATTERN = "*.dmp"
SAVE_PATTERN = "*.sav"
SAVE_LIMIT = 10
SESSION_LIMIT = 3
SESSION_BYTES_CAP = 64 << 20
RAW_SUFFIXES = (".frd", ".ring", ".bin", ".dmp")
SAVE_INDEX_NAME = "saves/index.txt"
SAVE_INDEX_HEADER = (
    "# NOLA save index: metadata only, save bodies are binary and not redacted\n"
    "# size  mtime_utc  sha256  name\n"
)
SUMMARY_NAME = "bundle_summary.txt"
SHA_NAME = "sha256.txt"

_UNC_RE = re.compile(r"(?<![\\\w:])\\{2,4}[A-Za-z0-9][\w.$-]*\\{1,2}[^\s\"'<>|,;)\]]*")
_FWD_UNC_RE = re.compile(r"(?<![^\s\"'=(])//[A-Za-z0-9][\w.$-]*/[^\s\"'<>|,;)\]]*")
_USER_PATH_RE = re.compile(
    r"(?i)(?<![A-Za-z0-9])[A-Za-z]:[\\/]+Users[\\/]+[^\\/\"'\r\n]+"
)
_ONEDRIVE_RE = re.compile(r"(?i)\bOneDrive - [^\\/\"'\r\n]+")
_BEARER_RE = re.compile(r"(?i)\bBearer[ \t]+[A-Za-z0-9._~+/=-]+")
_LABELLED_KEYS = (
    "puid",
    "epic",
    "epicaccountid",
    "token",
    "auth",
    "authorization",
    "self_id",
    "peer_id",
    "steam_id",
    "lobby",
    "invite",
)
_LABELLED_RE = re.compile(
    r"(?i)\b(" + "|".join(_LABELLED_KEYS) + r")(\"?\s*[=:]\s*)"
    r"(?:\"([^\"\r\n]*)\"|'([^'\r\n]*)'"
    r"|((?:(?:bearer|basic|digest|token)[ \t]+)?[^\s,;&'\"\])}]+))"
)
_PUID_RE = re.compile(r"(?i)\b(peer)(\"?\s*[=:]\s*\"?)[0-9a-z]{16,}")
_ROOM_CODE_RE = re.compile(r"(?i)\b(code)(\"?\s*[=:]\s*\"?)(?!0x)[0-9a-z]{4,}")
_PEER_LIST_RE = re.compile(
    r"(?i)\b(?:netpeer|eospeers|steampeers)\"?[ \t]*[=:][ \t]*[\"']?"
)
_PEER_ITEM_RE = re.compile(r"\[[^\]\s\"']*\](?::\d+)?|[^\s,;\"'\[\]]+")
_PEER_KEY_RE = re.compile(r"[A-Za-z_][\w.]*=[^\s=,;]")
_PEER_SEP_RE = re.compile(r"[ \t,;]+")
_STEAM_ID_RE = re.compile(r"(?<!\d)7656119\d{10}(?!\d)")
_STEAM3_RE = re.compile(r"\[U:[0-9]:\d+\]")
_EMAIL_RE = re.compile(
    r"[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}"
)
_IPV4_RE = re.compile(r"(?<![\d.])(?:\d{1,3}\.){3}\d{1,3}(?!\d|\.\d)")
_IPV6_RE = re.compile(
    r"(?i)(?<![0-9a-z:.])(?:[0-9a-f]{0,4}:){2,7}[0-9a-f]{0,4}(?![0-9a-z:])"
)


def _names(extra_names):
    return [os.environ.get("USERNAME", ""), *(extra_names or [])]


def _hosts(extra_hosts):
    """Machine names to redact: COMPUTERNAME, the gethostname() value and ``extra_hosts``."""
    return [
        os.environ.get("COMPUTERNAME", ""),
        socket.gethostname(),
        *(extra_hosts or []),
    ]


def _word_re(names, min_len=2):
    alts = sorted({n for n in names if n and len(n) >= min_len}, key=len, reverse=True)
    if not alts:
        return None
    body = "|".join(re.escape(n) for n in alts)
    return re.compile(r"(?i)(?<![A-Za-z0-9_])(?:" + body + r")(?![A-Za-z0-9_])")


def _is_loopback_endpoint(value):
    """True for ``localhost`` or a loopback address, with an optional port."""
    if value.startswith("["):
        host = value[1 : value.find("]")] if "]" in value else value
    elif value.count(":") == 1:
        host = value.split(":", 1)[0]
    else:
        host = value
    if host.lower() == "localhost":
        return True
    try:
        return ipaddress.ip_address(host).is_loopback
    except ValueError:
        return False


def _labelled_repl(m):
    key, sep, dq, sq, _bare = m.groups()
    if dq is not None:
        return f'{key}{sep}"<REDACTED>"'
    if sq is not None:
        return f"{key}{sep}'<REDACTED>'"
    return f"{key}{sep}<REDACTED>"


def _redact_peer_lists(text, counts):
    """Redact every non-loopback entry of a netpeer=, eospeers= or steampeers= list.

    A list runs over commas, semicolons and whitespace until the next key=value token or the end
    of the line, so each entry after the first is redacted too.
    """
    out = []
    pos = 0
    for m in _PEER_LIST_RE.finditer(text):
        if m.start() < pos:
            continue
        i = m.end()
        while not _PEER_KEY_RE.match(text, i):
            item = _PEER_ITEM_RE.match(text, i)
            if item is None:
                break
            if not _is_loopback_endpoint(item.group()):
                out.append(text[pos : item.start()])
                out.append("<REDACTED>")
                pos = item.end()
                counts["peer_list"] += 1
            sep = _PEER_SEP_RE.match(text, item.end())
            if sep is None:
                break
            i = sep.end()
    out.append(text[pos:])
    return "".join(out)


def _redact_ip(text, counts):
    def v4(m):
        try:
            ip = ipaddress.IPv4Address(m.group(0))
        except ValueError:
            return m.group(0)
        if ip.is_loopback or ip.is_unspecified:
            return m.group(0)
        counts["ip"] += 1
        return "<IP>"

    def v6(m):
        try:
            ip = ipaddress.IPv6Address(m.group(0))
        except ValueError:
            return m.group(0)
        if ip.is_loopback or ip.is_unspecified:
            return m.group(0)
        counts["ipv6"] += 1
        return "<IPV6>"

    return _IPV6_RE.sub(v6, _IPV4_RE.sub(v4, text))


def _sub(rx, repl, key, text, counts):
    text, n = rx.subn(repl, text)
    if n:
        counts[key] += n
    return text


def _redact(text, names, hosts=()):
    """Return (redacted text, Counter of redaction kinds).

    Order matters: UNC and user paths first, then Bearer tokens before the labelled-key pass so
    a quoted or spaced credential is redacted whole, and peer lists before the generic pass.
    """
    counts = collections.Counter()
    text = _sub(_UNC_RE, "<UNC_PATH>", "unc_path", text, counts)
    text = _sub(_FWD_UNC_RE, "<UNC_PATH>", "unc_path", text, counts)
    text = _sub(_USER_PATH_RE, "<USER_DIR>", "user_path", text, counts)
    text = _sub(_ONEDRIVE_RE, "OneDrive - <ORG>", "onedrive_org", text, counts)
    text = _sub(_BEARER_RE, "Bearer <REDACTED>", "auth_token", text, counts)
    text = _redact_peer_lists(text, counts)
    text = _sub(_PUID_RE, r"\1\2<REDACTED>", "labelled_id", text, counts)
    text = _sub(_ROOM_CODE_RE, r"\1\2<REDACTED>", "room_code", text, counts)
    text, n = _LABELLED_RE.subn(_labelled_repl, text)
    if n:
        counts["labelled_id"] += n
    text = _sub(_STEAM_ID_RE, "<STEAM_ID>", "steam_id", text, counts)
    text = _sub(_STEAM3_RE, "<STEAM_ID>", "steam_id", text, counts)
    text = _sub(_EMAIL_RE, "<EMAIL>", "email", text, counts)
    text = _redact_ip(text, counts)
    name_rx = _word_re(names)
    if name_rx is not None:
        text = _sub(name_rx, "<USER>", "username", text, counts)
    host_rx = _word_re(hosts, min_len=3)
    if host_rx is not None:
        text = _sub(host_rx, "<HOST>", "hostname", text, counts)
    return text, counts


def redact_text(text, extra_names=None, extra_hosts=None):
    """Redact user paths, UNC paths, OneDrive org names, SteamIDs, labelled session IDs, peer lists,
    credentials, emails, non-loopback IPs, and the account and machine names. Loopback addresses
    are kept."""
    return _redact(text, _names(extra_names), _hosts(extra_hosts))[0]


def _decode(data):
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", "replace")
    return data.decode("utf-8", "replace")


def _is_raw(path):
    return os.path.splitext(path)[1].lower() in RAW_SUFFIXES


def _fmt(counts):
    return ", ".join(f"{k}={v}" for k, v in sorted(counts.items())) or "none"


def _session_files(roots):
    """``[(arcname, path)]`` of the flight-recorder dumps and rings of the newest sessions.

    Sessions are ``nola_debug/sessions/<session>/`` under each root, newest first, capped at
    SESSION_LIMIT sessions and SESSION_BYTES_CAP bytes. The arcname keeps the path relative to the
    root, so the same session under two roots collapses to one member.
    """
    seen = set()
    sessions = []
    for _label, root in roots:
        pattern = os.path.join(glob.escape(root), "nola_debug", "sessions", "*")
        for d in glob.glob(pattern):
            if not os.path.isdir(d):
                continue
            key = os.path.normcase(os.path.realpath(d))
            if key not in seen:
                seen.add(key)
                sessions.append(d)
    sessions.sort(key=os.path.getmtime, reverse=True)
    picked = []
    total = 0
    for sdir in sessions[:SESSION_LIMIT]:
        session = os.path.basename(sdir)
        for name in sorted(os.listdir(sdir)):
            path = os.path.join(sdir, name)
            wanted = name.endswith(".frd") or (
                name.startswith("fr_") and name.endswith(".ring")
            )
            if not wanted or not os.path.isfile(path):
                continue
            size = os.path.getsize(path)
            if total + size > SESSION_BYTES_CAP:
                continue
            total += size
            picked.append((f"nola_debug/sessions/{session}/{name}", path))
    return picked


def _select(roots, logs, include_dumps):
    """Return ``[(arcname, path)]`` for the diagnostic files under each (label, dir) root.

    Arcnames are ``<label>/<name>`` except flight-recorder sessions (see _session_files). A path or
    arcname already picked is skipped, so the first root listed wins.
    """
    picked = []
    arcs = set()
    paths = set()

    def add(arc, path):
        key = os.path.normcase(os.path.realpath(path))
        if arc in arcs or key in paths or not os.path.isfile(path):
            return
        arcs.add(arc)
        paths.add(key)
        picked.append((arc, path))

    for label, root in roots:
        for name in EXACT_FILES:
            add(f"{label}/{name}", os.path.join(root, name))
        if label in BRIDGE_ROOTS:
            for name in BRIDGE_FILES:
                add(f"{label}/{name}", os.path.join(root, name))
        pack = os.path.join(glob.escape(root), "pack_data", "*", "pack_manifest.txt")
        for p in sorted(glob.glob(pack)):
            sig = os.path.basename(os.path.dirname(p))
            add(f"{label}/pack_data/{sig}/pack_manifest.txt", p)
    for arc, path in _session_files(roots):
        add(arc, path)
    patterns = [(p, logs) for p in LOG_PATTERNS]
    if include_dumps:
        patterns.append((DUMP_PATTERN, logs))
    for pattern, limit in patterns:
        seen = set()
        cands = []
        for label, root in roots:
            for p in glob.glob(os.path.join(glob.escape(root), pattern)):
                key = os.path.normcase(os.path.realpath(p))
                if key not in seen:
                    seen.add(key)
                    cands.append((label, p))
        cands.sort(key=lambda lp: os.path.getmtime(lp[1]), reverse=True)
        for label, p in cands[:limit]:
            add(f"{label}/{os.path.basename(p)}", p)
    return picked


def _save_index(saves_root, names, hosts):
    """``(bytes, counts)`` for the metadata index of the newest save files under ``saves_root``."""
    counts = collections.Counter()
    rows = [SAVE_INDEX_HEADER]
    paths = []
    if saves_root and os.path.isdir(saves_root):
        pattern = os.path.join(glob.escape(saves_root), "**", SAVE_PATTERN)
        paths = [p for p in glob.glob(pattern, recursive=True) if os.path.isfile(p)]
        paths.sort(key=os.path.getmtime, reverse=True)
        paths = paths[:SAVE_LIMIT]
    for p in paths:
        st = os.stat(p)
        with open(p, "rb") as f:
            digest = hashlib.file_digest(f, "sha256").hexdigest()
        rel = os.path.relpath(p, saves_root).replace("\\", "/")
        rel, c = _redact(rel, names, hosts)
        counts.update(c)
        mtime = datetime.datetime.fromtimestamp(st.st_mtime, datetime.UTC)
        rows.append(
            f"{st.st_size}  {mtime.isoformat(timespec='seconds')}  {digest}  {rel}\n"
        )
    return "".join(rows).encode("utf-8"), counts


def _write_member(z, hashes, arc, data):
    z.writestr(arc, data)
    hashes.append(f"{hashlib.sha256(data).hexdigest()}  {len(data)}  {arc}")


def collect_bundle(
    out_zip,
    game_dir=None,
    ue4ss_dir=None,
    saved_dir=None,
    logs=3,
    include_dumps=False,
    include_saves=False,
    saves_dir=None,
    extra_names=None,
    bridge_dir=None,
    extra_hosts=None,
):
    """Write a redacted support .zip and return {"files": n, "redactions": Counter, "out": path}.

    ``ue4ss_dir`` defaults to ``<game_dir>/Stalker2/Binaries/Win64/ue4ss``, ``saved_dir`` to
    ``%LOCALAPPDATA%/Stalker2/Saved/NOLA`` and ``saves_dir`` (scanned recursively for ``*.sav``
    metadata when ``include_saves`` is set) to ``%LOCALAPPDATA%/Stalker2/Saved``. The ``logs``
    subfolder and ``Mods/NolaNative`` under the UE4SS directory are scanned too, and ``bridge_dir``
    (the NOLA bridge) when given.
    """
    game = game_dir or os.environ.get("S2_GAME_DIR", DEFAULT_GAME)
    ue4ss = ue4ss_dir or os.path.join(game, "Stalker2", "Binaries", "Win64", "ue4ss")
    local = os.environ.get("LOCALAPPDATA", "")
    if saved_dir is None and local:
        saved_dir = os.path.join(local, "Stalker2", "Saved", "NOLA")
    if saves_dir is None and local:
        saves_dir = os.path.join(local, "Stalker2", "Saved")
    roots = [
        ("ue4ss", ue4ss),
        ("ue4ss-logs", os.path.join(ue4ss, "logs")),
        ("ue4ss-mods", os.path.join(ue4ss, "Mods", "NolaNative")),
    ]
    if saved_dir:
        roots.append(("saved", saved_dir))
    if bridge_dir:
        roots.append(("bridge", bridge_dir))
    roots = [(label, d) for label, d in roots if os.path.isdir(d)]

    names = _names(extra_names)
    hosts = _hosts(extra_hosts)
    totals = collections.Counter()
    entries = []
    hashes = []
    with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for arc, path in _select(roots, logs, include_dumps):
            with open(path, "rb") as f:
                data = f.read()
            if _is_raw(path):
                counts = collections.Counter()
            else:
                text, counts = _redact(_decode(data), names, hosts)
                data = text.encode("utf-8")
            _write_member(z, hashes, arc, data)
            totals.update(counts)
            entries.append((arc, len(data), counts))
        if include_saves:
            data, counts = _save_index(saves_dir, names, hosts)
            _write_member(z, hashes, SAVE_INDEX_NAME, data)
            totals.update(counts)
            entries.append((SAVE_INDEX_NAME, len(data), counts))
        created = datetime.datetime.now(datetime.UTC).isoformat(timespec="seconds")
        lines = [
            "NOLA support bundle",
            f"created_utc: {created}",
            f"logs_per_pattern: {logs}",
            "dumps_included: "
            + ("yes (binary, NOT redacted)" if include_dumps else "no"),
            "saves_included: " + ("metadata only" if include_saves else "no"),
            "binary members (.frd, .ring, .bin, .dmp): byte-exact, not redacted",
            f"files: {len(entries)}",
            "",
            "included:",
        ]
        lines += [
            f"  {arc}  {size} bytes  redactions: {_fmt(c)}" for arc, size, c in entries
        ]
        lines += ["", "redaction totals: " + _fmt(totals), ""]
        _write_member(z, hashes, SUMMARY_NAME, "\n".join(lines).encode("utf-8"))
        z.writestr(SHA_NAME, ("\n".join(hashes) + "\n").encode("utf-8"))
    return {"files": len(entries), "redactions": totals, "out": out_zip}


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Collect NOLA logs, flags and manifests into a redacted support .zip."
    )
    ap.add_argument(
        "--game-dir",
        default=None,
        help="STALKER 2 install root (default: $S2_GAME_DIR or the Steam path)",
    )
    ap.add_argument(
        "--ue4ss-dir",
        default=None,
        help="UE4SS directory (default: <game-dir>/Stalker2/Binaries/Win64/ue4ss)",
    )
    ap.add_argument(
        "--saved-dir",
        default=None,
        help="NOLA saved dir (default: %%LOCALAPPDATA%%/Stalker2/Saved/NOLA)",
    )
    ap.add_argument(
        "--bridge-dir",
        default=None,
        help="NOLA bridge dir: nola_bread.bin, nola_debug/sessions and pack_data are read from it",
    )
    ap.add_argument("--out", required=True, help="Output .zip path")
    ap.add_argument(
        "--logs",
        type=int,
        default=3,
        help="Newest N files per nola*.log / *.frd pattern (default 3)",
    )
    ap.add_argument(
        "--include-dumps",
        action="store_true",
        help="Include the newest N *.dmp minidumps (binary, not redacted; off by default)",
    )
    ap.add_argument(
        "--include-saves",
        action="store_true",
        help="Include a redacted metadata index of the newest save files (no save bodies; off by default)",
    )
    ap.add_argument(
        "--saves-dir",
        default=None,
        help="Root scanned for *.sav metadata (default: %%LOCALAPPDATA%%/Stalker2/Saved)",
    )
    ap.add_argument(
        "--redact-name",
        action="append",
        default=[],
        dest="extra_names",
        help="Additional account name to redact (repeatable)",
    )
    ap.add_argument(
        "--redact-host",
        action="append",
        default=[],
        dest="extra_hosts",
        help="Additional machine name to redact (repeatable)",
    )
    a = ap.parse_args(argv)
    out = os.path.abspath(a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    res = collect_bundle(
        out,
        game_dir=a.game_dir,
        ue4ss_dir=a.ue4ss_dir,
        saved_dir=a.saved_dir,
        logs=a.logs,
        include_dumps=a.include_dumps,
        include_saves=a.include_saves,
        saves_dir=a.saves_dir,
        extra_names=a.extra_names,
        bridge_dir=a.bridge_dir,
        extra_hosts=a.extra_hosts,
    )
    print(f"bundle {out} ({res['files']} files, redactions: {_fmt(res['redactions'])})")
    if res["files"] == 0:
        print(
            "WARN: no diagnostic files found; check --game-dir / --ue4ss-dir / --bridge-dir",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
