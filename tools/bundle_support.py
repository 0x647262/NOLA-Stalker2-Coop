"""Collect NOLA diagnostics into one redacted .zip for bug reports.

Pure standard library, so it runs under ``python -I``. Every text file is passed through
``redact_text`` before it is written: Windows user profile paths, SteamID64 values, labelled
session identifiers (puid=, token=, ...), non-loopback IPv4/IPv6 addresses and the local account
name are replaced with placeholders. Event structure (timestamps, levels, key=value fields) is
left intact. Binary minidumps cannot be redacted, so they are only included with --include-dumps.

Usage:
  python -I tools/bundle_support.py --game-dir "<Stalker2 install>" --out nola_support.zip
"""

import argparse
import collections
import datetime
import glob
import ipaddress
import os
import re
import sys
import zipfile

DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
EXACT_FILES = ("UE4SS.log", "flags.txt", "pack_manifest.txt", "mod_build_manifest.txt")
LOG_PATTERNS = ("nola*.log", "fr_*.log")
DUMP_PATTERN = "*.dmp"

_USER_PATH_RE = re.compile(
    r"(?i)(?<![A-Za-z0-9])[A-Za-z]:[\\/]+Users[\\/]+[^\\/\s\"'<>|*?]+[\\/]*"
)
_STEAM_ID_RE = re.compile(r"(?<!\d)7656119\d{10}(?!\d)")
_LABELLED_RE = re.compile(
    r"(?i)\b(puid|epic|token|auth|self_id|peer_id|steam_id|lobby|invite)"
    r"(\s*[=:]\s*)(['\"]?)[^\s,;&'\"\])}]+"
)
_IPV4_RE = re.compile(r"(?<![\d.])(?:\d{1,3}\.){3}\d{1,3}(?!\d|\.\d)")
_IPV6_RE = re.compile(
    r"(?i)(?<![0-9a-z:.])(?:[0-9a-f]{0,4}:){2,7}[0-9a-f]{0,4}(?![0-9a-z:])"
)


def _names(extra_names):
    return [os.environ.get("USERNAME", ""), *(extra_names or [])]


def _name_re(names):
    alts = sorted({n for n in names if n and len(n) >= 2}, key=len, reverse=True)
    if not alts:
        return None
    body = "|".join(re.escape(n) for n in alts)
    return re.compile(r"(?i)(?<![A-Za-z0-9_])(?:" + body + r")(?![A-Za-z0-9_])")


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


def _redact(text, names):
    """Return (redacted text, Counter of redaction kinds)."""
    counts = collections.Counter()

    def count_sub(rx, repl, key, s):
        s, n = rx.subn(repl, s)
        if n:
            counts[key] += n
        return s

    text = count_sub(_USER_PATH_RE, "<USER_DIR>/", "user_path", text)
    text = count_sub(_STEAM_ID_RE, "<STEAM_ID>", "steam_id", text)
    text = count_sub(_LABELLED_RE, r"\1\2\3<REDACTED>", "labelled_id", text)
    text = _redact_ip(text, counts)
    name_rx = _name_re(names)
    if name_rx is not None:
        text = count_sub(name_rx, "<USER>", "username", text)
    return text, counts


def redact_text(text, extra_names=None):
    """Redact user paths, SteamIDs, labelled session IDs, non-loopback IPs and account names."""
    return _redact(text, _names(extra_names))[0]


def _decode(data):
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", "replace")
    return data.decode("utf-8", "replace")


def _fmt(counts):
    return ", ".join(f"{k}={v}" for k, v in sorted(counts.items())) or "none"


def _select(roots, logs, include_dumps):
    """Return [(arcname, path, is_dump)] for the diagnostic files under each (label, dir) root."""
    picked = []
    seen = set()

    def add(label, path, is_dump):
        key = os.path.normcase(os.path.abspath(path))
        if key in seen:
            return
        seen.add(key)
        picked.append((f"{label}/{os.path.basename(path)}", path, is_dump))

    for label, root in roots:
        for name in EXACT_FILES:
            p = os.path.join(root, name)
            if os.path.isfile(p):
                add(label, p, False)
    patterns = [(p, False, logs) for p in LOG_PATTERNS]
    if include_dumps:
        patterns.append((DUMP_PATTERN, True, logs))
    for pattern, is_dump, limit in patterns:
        cands = []
        for label, root in roots:
            cands.extend((label, p) for p in glob.glob(os.path.join(root, pattern)))
        cands.sort(key=lambda lp: os.path.getmtime(lp[1]), reverse=True)
        for label, p in cands[:limit]:
            if os.path.isfile(p):
                add(label, p, is_dump)
    return picked


def collect_bundle(
    out_zip,
    game_dir=None,
    ue4ss_dir=None,
    saved_dir=None,
    logs=3,
    include_dumps=False,
    extra_names=None,
):
    """Write a redacted support .zip and return {"files": n, "redactions": Counter, "out": path}.

    ``ue4ss_dir`` defaults to ``<game_dir>/Stalker2/Binaries/Win64/ue4ss`` and ``saved_dir`` to
    ``%LOCALAPPDATA%/Stalker2/Saved/NOLA``; the ``logs`` subfolder and ``Mods/NolaNative`` under
    the UE4SS directory are scanned too.
    """
    game = game_dir or os.environ.get("S2_GAME_DIR", DEFAULT_GAME)
    ue4ss = ue4ss_dir or os.path.join(game, "Stalker2", "Binaries", "Win64", "ue4ss")
    if saved_dir is None and os.environ.get("LOCALAPPDATA"):
        saved_dir = os.path.join(
            os.environ["LOCALAPPDATA"], "Stalker2", "Saved", "NOLA"
        )
    roots = [
        ("ue4ss", ue4ss),
        ("ue4ss-logs", os.path.join(ue4ss, "logs")),
        ("ue4ss-mods", os.path.join(ue4ss, "Mods", "NolaNative")),
    ]
    if saved_dir:
        roots.append(("saved", saved_dir))
    roots = [(label, d) for label, d in roots if os.path.isdir(d)]

    names = _names(extra_names)
    totals = collections.Counter()
    entries = []
    with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for arc, path, is_dump in _select(roots, logs, include_dumps):
            with open(path, "rb") as f:
                data = f.read()
            if is_dump:
                z.writestr(arc, data)
                counts = collections.Counter()
            else:
                text, counts = _redact(_decode(data), names)
                z.writestr(arc, text.encode("utf-8"))
            totals.update(counts)
            entries.append((arc, len(data), counts))
        created = datetime.datetime.now(datetime.UTC).isoformat(timespec="seconds")
        lines = [
            "NOLA support bundle",
            f"created_utc: {created}",
            f"logs_per_pattern: {logs}",
            "dumps_included: "
            + ("yes (binary, NOT redacted)" if include_dumps else "no"),
            f"files: {len(entries)}",
            "",
            "included:",
        ]
        lines += [
            f"  {arc}  {size} bytes  redactions: {_fmt(c)}" for arc, size, c in entries
        ]
        lines += ["", "redaction totals: " + _fmt(totals), ""]
        z.writestr("bundle_summary.txt", "\n".join(lines).encode("utf-8"))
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
    ap.add_argument("--out", required=True, help="Output .zip path")
    ap.add_argument(
        "--logs",
        type=int,
        default=3,
        help="Newest N files per nola*.log / fr_*.log pattern (default 3)",
    )
    ap.add_argument(
        "--include-dumps",
        action="store_true",
        help="Include the newest N *.dmp minidumps (binary, not redacted; off by default)",
    )
    ap.add_argument(
        "--redact-name",
        action="append",
        default=[],
        dest="extra_names",
        help="Additional account/machine name to redact (repeatable)",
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
        extra_names=a.extra_names,
    )
    print(f"bundle {out} ({res['files']} files, redactions: {_fmt(res['redactions'])})")
    if res["files"] == 0:
        print(
            "WARN: no diagnostic files found; check --game-dir / --ue4ss-dir",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
