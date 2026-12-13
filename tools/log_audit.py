#!/usr/bin/env python3
"""Offline multi-peer UE4SS.log logfmt performance & diagnostics analyzer for NOLA-Stalker2-Coop.

Usage:
    python tools/log_audit.py path/to/host/UE4SS.log [path/to/client/UE4SS.log ...]
    python tools/log_audit.py --top 10 UE4SS.log
    python tools/log_audit.py --lint UE4SS.log [tests/items/scen_cpp/98_cs1_deposit.expect ...]
    python tools/log_audit.py --self-test

Parses canonical NOLA logfmt lines:
    [YYYY-MM-DD HH:MM:SS.fff] [NOLA:<role>] [<DBG|WARN|ERR>] <mod>.<event> [k=v ...]

Supported telemetry events:
  - sys.stat60       RAM / handles / UObjects / CPU / threads / hangs trends
  - perf.framegap10  FPS / framegap buckets / NOLA frame time share
  - perf.stat60      hotspots, FindAllOf scans, drops & faults
  - perf.stall       worst stalls with mod/nat attribution
  - net.relay10      relay throughput, MTU, loss, fragmentation, jitter
  - net.rel10        reliable channel pending, resends, recovery, drops
  - net.sdr30        Steam SDR ping, local/remote quality, connection state
  - net.sx / lshold  join save transfer duration/rate/dups & load-screen hold
  - body.armor_*     local armor snapshot & peer armor redress
  - vault.*          vault restore / upload outcomes
  - session.mod      mod manifest match / mismatch
  - clock.sync       RTT, offset, jitter, wall skew
  - role.switch      runtime host/client role transitions
  - WARN / ERR       aggregated by <mod>.<event>
  - LOGFMT LINT      non-logfmt lines & duplicate keys
"""

from __future__ import annotations

import argparse
import contextlib
import os
import re
import sys
from collections import Counter, defaultdict
from collections.abc import Iterable
from dataclasses import dataclass, field

RE_TS = re.compile(r"^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}(?:\.\d+)?)\]\s*")
RE_NOLA_PREFIX = re.compile(
    r"\[NOLA:([A-Za-z0-9_]+)\]\s+(?:\[(DBG|WARN|ERR)\]\s+)?(.*)$"
)
RE_EXPECT_LOG = re.compile(r"^(?:(?:h|c\d+)\s+)?LOG\s+(.*)$")
RE_EVENT_BODY = re.compile(r"^([a-z][a-z0-9_]*\.[a-z0-9_]+)(?:\s+(.*))?$")
RE_KEY = re.compile(r"^[A-Za-z_][A-Za-z0-9_.-]*$")
RE_ENVELOPE = re.compile(
    r"\[NOLA:([A-Za-z0-9_]+)\]\s+(?:\[(DBG|WARN|ERR)\]\s+)?([a-z][a-z0-9_]*\.[a-z0-9_]+)(?:\s+(.*))?$"
)


@dataclass
class LintViolation:
    path: str
    lineno: int
    kind: str  # "non_logfmt" | "duplicate_key"
    detail: str
    event: str = ""
    line: str = ""


_SIMPLE_ESCAPES = {"n": "\n", "r": "\r", "t": "\t", '"': '"', "\\": "\\"}
_LOWER_HEX = "0123456789abcdef"


def decode_escape(rest: str, i: int, strict: bool = False) -> tuple[str, int] | None:
    """Decode the backslash escape at ``rest[i]`` as ``nola::lf_q`` writes it.

    ``lf_q`` emits ``\\"``, ``\\\\``, ``\\n``, ``\\r``, ``\\t`` and ``\\xHH`` (two lowercase hex
    digits) for every other control byte and 0x7F. Returns ``(text, next_index)``. A
    malformed or unknown escape returns ``None`` when ``strict``; otherwise it decodes
    to the escaped character alone, as hand-written lines may carry any ``\\c``.
    """
    nxt = rest[i + 1]
    if nxt == "x":
        hh = rest[i + 2 : i + 4]
        if len(hh) == 2 and hh[0] in _LOWER_HEX and hh[1] in _LOWER_HEX:
            return chr(int(hh, 16)), i + 4
        return None if strict else (nxt, i + 2)
    if nxt in _SIMPLE_ESCAPES:
        return _SIMPLE_ESCAPES[nxt], i + 2
    return None if strict else (nxt, i + 2)


def parse_logfmt_strict(rest: str) -> tuple[dict[str, str], list[str], str | None]:
    """Parse logfmt k=v pairs strictly, returning (kv, dup_keys, syntax_err)."""
    out: dict[str, str] = {}
    dups: list[str] = []
    seen: set[str] = set()
    n = len(rest)
    i = 0
    while i < n:
        while i < n and rest[i] in " \t":
            i += 1
        if i >= n:
            break
        ks = i
        while i < n and rest[i] not in "= \t":
            i += 1
        key = rest[ks:i]
        if not key or i >= n or rest[i] != "=":
            tok = rest[ks : min(n, ks + 32)].split()[0] if ks < n else ""
            return out, dups, f"bare_token={tok!r}"
        if not RE_KEY.match(key):
            return out, dups, f"bad_key={key!r}"
        i += 1  # skip '='
        if i < n and rest[i] == '"':
            i += 1
            buf: list[str] = []
            closed = False
            while i < n:
                ch = rest[i]
                if ch == "\\" and i + 1 < n:
                    dec = decode_escape(rest, i, strict=True)
                    if dec is None:
                        return out, dups, f"bad_escape={key}"
                    buf.append(dec[0])
                    i = dec[1]
                    continue
                if ch == '"':
                    i += 1
                    closed = True
                    break
                buf.append(ch)
                i += 1
            if not closed:
                return out, dups, f"unclosed_quote={key}"
            if i < n and rest[i] not in " \t":
                return out, dups, f"trailing_after_quote={key}"
            val = "".join(buf)
        else:
            vs = i
            while i < n and rest[i] not in " \t":
                i += 1
            if i == vs:
                return out, dups, f"empty_value={key}"
            val = rest[vs:i]
        if key in seen and key not in dups:
            dups.append(key)
        seen.add(key)
        out[key] = val
    return out, dups, None


def lint_body(body: str, path: str, lineno: int, raw_line: str) -> LintViolation | None:
    """Validate `<mod>.<event> [k=v ...]` logfmt payload (syntax + unique keys)."""
    em = RE_EVENT_BODY.match(body)
    if not em:
        return LintViolation(
            path=path,
            lineno=lineno,
            kind="non_logfmt",
            detail="missing_or_invalid_event",
            line=raw_line,
        )
    event = em.group(1)
    rest = em.group(2) or ""
    _, dups, err = parse_logfmt_strict(rest)
    if err is not None:
        return LintViolation(
            path=path,
            lineno=lineno,
            kind="non_logfmt",
            detail=err,
            event=event,
            line=raw_line,
        )
    if dups:
        return LintViolation(
            path=path,
            lineno=lineno,
            kind="duplicate_key",
            detail="dup=" + ",".join(dups),
            event=event,
            line=raw_line,
        )
    return None


def lint_lines(
    lines: Iterable[str], path: str = "<memory>", expect_mode: bool = False
) -> tuple[int, list[LintViolation]]:
    """Lint NOLA logfmt lines in UE4SS.log or test `.expect` format.

    Returns (checked_lines, violations).
    """
    checked = 0
    violations: list[LintViolation] = []
    for lineno, raw in enumerate(lines, 1):
        s = raw.rstrip("\r\n")
        body: str | None = None
        nm = RE_NOLA_PREFIX.search(s)
        if nm:
            body = nm.group(3)
        elif expect_mode:
            lm = RE_EXPECT_LOG.match(s)
            if lm:
                body = lm.group(1)
        if body is None:
            continue
        checked += 1
        v = lint_body(body, path, lineno, s)
        if v is not None:
            violations.append(v)
    return checked, violations


def lint_file(path: str) -> tuple[int, list[LintViolation]]:
    expect_mode = path.endswith(".expect")
    with open(path, encoding="utf-8", errors="replace") as f:
        return lint_lines(f, path=path, expect_mode=expect_mode)


def tokenize_logfmt(rest: str) -> dict[str, str]:
    """Parse logfmt key=value pairs (unquoted tokens and double-quoted strings with escapes)."""
    out: dict[str, str] = {}
    n = len(rest)
    i = 0
    while i < n:
        while i < n and rest[i] in " \t":
            i += 1
        if i >= n:
            break
        ks = i
        while i < n and rest[i] not in "= \t":
            i += 1
        key = rest[ks:i]
        if i >= n or rest[i] != "=":
            while i < n and rest[i] not in " \t":
                i += 1
            continue
        i += 1  # skip '='
        if i < n and rest[i] == '"':
            i += 1
            buf: list[str] = []
            while i < n:
                ch = rest[i]
                if ch == "\\" and i + 1 < n:
                    dec = decode_escape(rest, i)
                    buf.append(dec[0])
                    i = dec[1]
                    continue
                if ch == '"':
                    i += 1
                    break
                buf.append(ch)
                i += 1
            val = "".join(buf)
        else:
            vs = i
            while i < n and rest[i] not in " \t":
                i += 1
            val = rest[vs:i]
        if key:
            out[key] = val
    return out


def parse_line(line: str) -> tuple[str, str, str, str, dict[str, str]] | None:
    """Return (ts, role, level, event, kv) for a NOLA logfmt line, or None."""
    ts = ""
    tm = RE_TS.match(line)
    if tm:
        ts = tm.group(1)
    m = RE_ENVELOPE.search(line)
    if not m:
        return None
    role = m.group(1)
    lvl = m.group(2) or "INF"
    event = m.group(3)
    kv = tokenize_logfmt(m.group(4) or "")
    return ts, role, lvl, event, kv


def _int(kv: dict[str, str], *keys: str, default: int = 0) -> int:
    for k in keys:
        if k in kv:
            try:
                return int(float(kv[k]))
            except ValueError:
                return default
    return default


def _float(kv: dict[str, str], *keys: str, default: float = 0.0) -> float:
    for k in keys:
        if k in kv:
            try:
                return float(kv[k])
            except ValueError:
                return default
    return default


def _opt_float(kv: dict[str, str], *keys: str) -> float | None:
    for k in keys:
        if k in kv:
            try:
                return float(kv[k])
            except ValueError:
                return None
    return None


def _parse_top_list(blob: str, dest: dict[str, float]) -> None:
    s = blob.strip()
    if not s or s == "-":
        return
    for item in re.split(r"[,;]\s*", s):
        part = item.strip()
        if not part:
            continue
        m = re.match(r"^([^\s:=]+)(?:[:=]|\s+)([\d.]+)", part)
        if m:
            with contextlib.suppress(ValueError):
                dest[m.group(1)] += float(m.group(2))


@dataclass
class PeerDigest:
    path: str
    role: str = "unknown"
    lines: int = 0
    nola_lines: int = 0

    clock_samples: int = 0
    clock_offset_ms: float | None = None
    clock_rtt_ms: float | None = None
    clock_jitter_ms: float | None = None
    wall_skew_ms: float | None = None

    role_switches: list[tuple[str, str, str, str, str]] = field(default_factory=list)

    fg_windows: int = 0
    fg_frames_total: int = 0
    fg_max_ms: float = 0.0
    fg_buckets: list[int] = field(default_factory=lambda: [0, 0, 0, 0, 0])
    fg_nola_avg_sum: float = 0.0
    fg_nola_avg_n: int = 0
    fg_nola_max_ms: float = 0.0

    stalls: list[tuple[float, str, str]] = field(default_factory=list)
    perf_windows: int = 0
    perf_row_ms: dict[str, float] = field(default_factory=lambda: defaultdict(float))
    perf_nat_ms: dict[str, float] = field(default_factory=lambda: defaultdict(float))
    findall_calls: int = 0
    findall_hits: int = 0
    findall_ms: float = 0.0
    findall_max_ms: float = 0.0
    findall_tops: Counter = field(default_factory=Counter)
    max_drops: tuple[int, int] = (0, 0)
    max_pe_fail: tuple[int, int] = (0, 0)
    max_no_fn: int = 0
    max_tcb_exc: int = 0

    sys_first: dict[str, float] | None = None
    sys_last: dict[str, float] | None = None
    sys_peak_mb_max: float = 0.0
    sys_cpu_max: float | None = None
    sys_max_hangs: int = 0

    relay_windows: int = 0
    relay_tx_total: int = 0
    relay_rx_total: int = 0
    relay_tx_kbps_max: float = 0.0
    relay_rx_kbps_max: float = 0.0
    relay_max_b: int = 0
    relay_rx_max_b: int = 0
    relay_over_mtu: int = 0
    relay_rtt_ms_max: float | None = None
    relay_loss_pct_max: float = 0.0
    relay_tag_drop: int = 0
    relay_frag_tx: int = 0
    relay_frag_rx: int = 0
    relay_frag_drop: int = 0
    relay_hdr_lost: int = 0
    relay_coal: int = 0
    relay_iat_max: float = 0.0
    relay_jit_max: float = 0.0

    rel_windows: int = 0
    rel_max_pend: int = 0
    rel_resend: int = 0
    rel_rx_recover: int = 0
    rel_dup: int = 0
    rel_drop: int = 0
    rel_unapplied: int = 0
    rel_last_err: str = ""

    sdr_pings: list[int] = field(default_factory=list)
    sdr_min_q_local: float | None = None
    sdr_min_q_remote: float | None = None
    sdr_states: Counter = field(default_factory=Counter)

    sx_pkg_ready: int = 0
    sx_pkg_ready_max_b: int = 0
    sx_complete: list[tuple[int, float, float, int, int]] = field(default_factory=list)
    sx_stalled: int = 0
    sx_crc_bad: int = 0
    sx10_dup_max: int = 0
    sx10_crc_retry_max: int = 0
    lshold_pkg_recv: int = 0
    lshold_pkg_max_b: int = 0
    lshold_modes: Counter = field(default_factory=Counter)
    lshold_releases: int = 0
    lshold_held_max_s: float = 0.0
    lshold_hows: Counter = field(default_factory=Counter)

    armor_local_n: int = 0
    armor_local_last: str = ""
    armor_redress_ok: int = 0
    armor_redress_fail: int = 0
    armor_redress_gen: str = ""
    vault_restore_ok: int = 0
    vault_restore_fail: int = 0
    vault_restore_tx: int = 0
    vault_restore_fails: Counter = field(default_factory=Counter)
    vault_upload_ok: int = 0
    vault_upload_fail: int = 0
    vault_upload_start: int = 0
    session_mod_ok: int = 0
    session_mod_fail: int = 0
    session_mod_whys: Counter = field(default_factory=Counter)
    session_mod_manifest: str = ""

    threads_windows: int = 0
    threads_net_splice_n: int = 0
    threads_net_splice_max_ms: float = 0.0
    threads_net_idle_skip: int = 0
    threads_mi_hold_max_us: int = 0
    threads_flag_dyn: int = 0
    threads_flag_epoch_rebind: int = 0
    threads_vault_hwm_max: int = 0
    threads_vault_writes: int = 0
    threads_vault_mem_hits: int = 0
    threads_vault_max_ms: float = 0.0
    threads_log_hwm_max: int = 0
    threads_log_sent: int = 0
    threads_log_drop_max: int = 0
    threads_log_max_ms: float = 0.0
    threads_manifest_last: str = ""

    net_splice_slow_n: int = 0
    vault_io_slow_n: int = 0
    log_async_drop_events: int = 0
    log_async_drop_total: int = 0
    flags_unpinned_hot: Counter = field(default_factory=Counter)

    event_counts: Counter = field(default_factory=Counter)
    lint_non_logfmt: int = 0
    lint_dup_keys: int = 0
    lint_dup_events: Counter = field(default_factory=Counter)
    lint_samples: list[LintViolation] = field(default_factory=list)

    log_file_path: str = ""
    log_session_id: str = ""
    log_hardlink: int = 0
    log_fallback: int = 0
    hot_log_count: int = 0
    self_ids: list[str] = field(default_factory=list)
    peer_ids: list[str] = field(default_factory=list)

    lvl_counts: Counter = field(default_factory=Counter)
    warn_events: Counter = field(default_factory=Counter)
    err_events: Counter = field(default_factory=Counter)


def parse_lines(lines: Iterable[str], path: str = "<memory>") -> PeerDigest:
    d = PeerDigest(path=path)
    for lineno, raw in enumerate(lines, 1):
        d.lines += 1
        s = raw.rstrip("\r\n")
        nm = RE_NOLA_PREFIX.search(s)
        if not nm:
            continue
        ts = ""
        tm = RE_TS.match(s)
        if tm:
            ts = tm.group(1)
        role = nm.group(1)
        lvl = nm.group(2) or "INF"
        body = nm.group(3)
        d.nola_lines += 1
        if d.role == "unknown":
            d.role = role
        d.lvl_counts[lvl] += 1

        lv = lint_body(body, path, lineno, s)
        if lv is not None:
            if lv.kind == "non_logfmt":
                d.lint_non_logfmt += 1
            elif lv.kind == "duplicate_key":
                d.lint_dup_keys += 1
                d.lint_dup_events[f"{lv.event}({lv.detail})"] += 1
            if len(d.lint_samples) < 20:
                d.lint_samples.append(lv)

        em = RE_EVENT_BODY.match(body)
        if not em:
            continue
        event = em.group(1)
        kv = tokenize_logfmt(em.group(2) or "")
        d.event_counts[event] += 1
        if lvl == "WARN":
            d.warn_events[event] += 1
        elif lvl == "ERR":
            d.err_events[event] += 1

        if event == "clock.sync":
            d.clock_samples += 1
            off = _opt_float(kv, "offset_ms")
            rtt = _opt_float(kv, "rtt_ms")
            jit = _opt_float(kv, "jitter_ms")
            skew = _opt_float(kv, "wall_skew_ms")
            if off is not None:
                d.clock_offset_ms = off
            if rtt is not None:
                d.clock_rtt_ms = rtt
            if jit is not None:
                d.clock_jitter_ms = jit
            if skew is not None:
                d.wall_skew_ms = skew
        elif event == "role.switch":
            frm = kv.get("from", "?")
            to = kv.get("to", "?")
            why = kv.get("why", "-")
            boot = kv.get("boot", "?")
            d.role_switches.append((ts, frm, to, why, boot))
            if to in ("host", "client"):
                d.role = to
        elif event == "perf.framegap10":
            d.fg_windows += 1
            b = [_int(kv, f"b{i}") for i in range(5)]
            frames = _int(kv, "frames", default=sum(b))
            d.fg_frames_total += frames
            d.fg_max_ms = max(d.fg_max_ms, _float(kv, "max_ms"))
            for i in range(5):
                d.fg_buckets[i] += b[i]
            navg = _opt_float(kv, "nola_avg_ms")
            if navg is not None:
                d.fg_nola_avg_sum += navg
                d.fg_nola_avg_n += 1
            d.fg_nola_max_ms = max(d.fg_nola_max_ms, _float(kv, "nola_max_ms"))
        elif event == "perf.stall":
            ms = _float(kv, "ms")
            parts: list[str] = []
            mod_ms = _opt_float(kv, "mod_ms", "mod_prev_ms")
            if mod_ms is not None:
                parts.append(f"mod={mod_ms:.1f}ms")
            if "top" in kv:
                top_ms = _opt_float(kv, "top_ms")
                parts.append(
                    f"top={kv['top']}({top_ms:.1f}ms)"
                    if top_ms is not None
                    else f"top={kv['top']}"
                )
            nat_ms = _opt_float(kv, "nat_ms", "nat_prev_ms")
            if nat_ms is not None:
                parts.append(f"nat={nat_ms:.1f}ms")
            if "nat_top" in kv:
                nt_ms = _opt_float(kv, "nat_top_ms")
                parts.append(
                    f"nat_top={kv['nat_top']}({nt_ms:.1f}ms)"
                    if nt_ms is not None
                    else f"nat_top={kv['nat_top']}"
                )
            d.stalls.append((ms, ts, " ".join(parts)))
        elif event == "perf.stat60":
            d.perf_windows += 1
            _parse_top_list(kv.get("top", ""), d.perf_row_ms)
            _parse_top_list(kv.get("nat", ""), d.perf_nat_ms)
            d.max_tcb_exc = max(d.max_tcb_exc, _int(kv, "tcb_exc"))
            d.max_drops = (
                max(d.max_drops[0], _int(kv, "post_drop", "drop_post")),
                max(d.max_drops[1], _int(kv, "hook_drop", "drop_hook")),
            )
            d.max_pe_fail = (
                max(d.max_pe_fail[0], _int(kv, "pe_fail")),
                max(d.max_pe_fail[1], _int(kv, "nat_pe")),
            )
            d.max_no_fn = max(d.max_no_fn, _int(kv, "no_fn"))
            d.findall_calls += _int(kv, "findall")
            d.findall_hits += _int(kv, "findall_hit")
            d.findall_ms += _float(kv, "findall_ms")
            d.findall_max_ms = max(d.findall_max_ms, _float(kv, "findall_max_ms"))
            top_f = kv.get("findall_top", "-")
            if top_f and top_f != "-":
                d.findall_tops[top_f.split(":")[0]] += 1
        elif event == "sys.stat60":
            rec: dict[str, float] = {
                "ws_mb": _float(kv, "ws_mb"),
                "peak_mb": _float(kv, "peak_mb"),
                "priv_mb": _float(kv, "priv_mb"),
                "hnd": _float(kv, "hnd"),
                "uobj": _float(kv, "uobj"),
                "thd": _float(kv, "thd"),
                "epoch": _float(kv, "epoch"),
            }
            if d.sys_first is None:
                d.sys_first = rec
            d.sys_last = rec
            d.sys_peak_mb_max = max(d.sys_peak_mb_max, rec["peak_mb"])
            cpu = _opt_float(kv, "cpu_pct")
            if cpu is not None:
                d.sys_cpu_max = (
                    cpu if d.sys_cpu_max is None else max(d.sys_cpu_max, cpu)
                )
            d.sys_max_hangs = max(d.sys_max_hangs, _int(kv, "hangs"))
        elif event == "net.relay10":
            d.relay_windows += 1
            d.relay_tx_total += _int(kv, "tx")
            d.relay_rx_total += _int(kv, "rx")
            d.relay_tx_kbps_max = max(d.relay_tx_kbps_max, _float(kv, "tx_kbps"))
            d.relay_rx_kbps_max = max(d.relay_rx_kbps_max, _float(kv, "rx_kbps"))
            d.relay_max_b = max(d.relay_max_b, _int(kv, "max_b"))
            d.relay_rx_max_b = max(d.relay_rx_max_b, _int(kv, "rx_max_b"))
            d.relay_over_mtu += _int(kv, "over_mtu")
            rtt = _opt_float(kv, "rtt_ms")
            if rtt is not None and rtt >= 0.0:
                d.relay_rtt_ms_max = (
                    rtt if d.relay_rtt_ms_max is None else max(d.relay_rtt_ms_max, rtt)
                )
            d.relay_loss_pct_max = max(d.relay_loss_pct_max, _float(kv, "loss_pct"))
            d.relay_tag_drop += _int(kv, "tag_drop")
            d.relay_frag_tx += _int(kv, "frag_tx")
            d.relay_frag_rx += _int(kv, "frag_rx")
            d.relay_frag_drop += _int(kv, "frag_drop")
            d.relay_hdr_lost += _int(kv, "hdr_lost")
            d.relay_coal += _int(kv, "coal")
            d.relay_iat_max = max(d.relay_iat_max, _float(kv, "iat_max_ms"))
            d.relay_jit_max = max(d.relay_jit_max, _float(kv, "jit_ms"))
        elif event == "net.rel10":
            d.rel_windows += 1
            d.rel_max_pend = max(d.rel_max_pend, _int(kv, "pend"))
            d.rel_resend += _int(kv, "resend")
            d.rel_rx_recover += _int(kv, "rx_recover")
            d.rel_dup += _int(kv, "dup")
            d.rel_drop += _int(kv, "drop")
            d.rel_unapplied += _int(kv, "unapplied")
            le = kv.get("last_err", "")
            if le and le != "-" and le != "none":
                d.rel_last_err = le
        elif event == "net.sdr30":
            ping = _int(kv, "ping_ms", default=-1)
            if ping >= 0:
                d.sdr_pings.append(ping)
            ql = _opt_float(kv, "quality_local")
            qr = _opt_float(kv, "quality_remote")
            if ql is not None and ql >= 0.0:
                d.sdr_min_q_local = (
                    ql if d.sdr_min_q_local is None else min(d.sdr_min_q_local, ql)
                )
            if qr is not None and qr >= 0.0:
                d.sdr_min_q_remote = (
                    qr if d.sdr_min_q_remote is None else min(d.sdr_min_q_remote, qr)
                )
            st = kv.get("state")
            if st:
                d.sdr_states[st] += 1
        elif event == "net.sx":
            act = kv.get("act", "")
            if act == "pkg_ready":
                d.sx_pkg_ready += 1
                d.sx_pkg_ready_max_b = max(d.sx_pkg_ready_max_b, _int(kv, "size_b"))
            elif act == "complete":
                d.sx_complete.append(
                    (
                        _int(kv, "size_b"),
                        _float(kv, "dur_s"),
                        _float(kv, "rate_kbps"),
                        _int(kv, "dup"),
                        _int(kv, "crc_retry"),
                    )
                )
            elif act == "stalled":
                d.sx_stalled += 1
            elif act == "crc_bad":
                d.sx_crc_bad += 1
        elif event == "net.sx10":
            d.sx10_dup_max = max(d.sx10_dup_max, _int(kv, "dup"))
            d.sx10_crc_retry_max = max(d.sx10_crc_retry_max, _int(kv, "crc_retry"))
        elif event == "lshold.pkg_recv":
            d.lshold_pkg_recv += 1
            d.lshold_pkg_max_b = max(d.lshold_pkg_max_b, _int(kv, "pkg_b"))
            mode = kv.get("mode", "")
            if mode:
                d.lshold_modes[mode] += 1
        elif event == "lshold.release":
            d.lshold_releases += 1
            d.lshold_held_max_s = max(d.lshold_held_max_s, _float(kv, "held_s"))
            how = kv.get("how", "")
            if how:
                d.lshold_hows[how] += 1
        elif event == "body.armor_local":
            d.armor_local_n += 1
            d.armor_local_last = kv.get("eq", "")
        elif event == "body.armor_redress":
            if kv.get("ok") == "1":
                d.armor_redress_ok += 1
            elif kv.get("ok") == "0":
                d.armor_redress_fail += 1
            gen = kv.get("gen", "")
            if gen:
                d.armor_redress_gen = gen
        elif event == "vault.restore":
            if kv.get("ok") == "1":
                d.vault_restore_ok += 1
            elif kv.get("ok") == "0":
                d.vault_restore_fail += 1
                d.vault_restore_fails[kv.get("why") or kv.get("act") or "unknown"] += 1
        elif event == "vault.restore_tx":
            if kv.get("ok") == "1":
                d.vault_restore_tx += 1
        elif event == "vault.upload":
            if kv.get("ok") == "1":
                d.vault_upload_ok += 1
            elif kv.get("ok") == "0":
                d.vault_upload_fail += 1
            elif kv.get("act") == "start":
                d.vault_upload_start += 1
        elif event == "session.mod":
            if kv.get("ok") == "1":
                d.session_mod_ok += 1
                if kv.get("manifest"):
                    d.session_mod_manifest = kv["manifest"]
            elif kv.get("ok") == "0":
                d.session_mod_fail += 1
                d.session_mod_whys[kv.get("why", "unknown")] += 1
        elif event == "perf.threads60":
            d.threads_windows += 1
            d.threads_net_splice_n = max(
                d.threads_net_splice_n, _int(kv, "net_splice_n")
            )
            d.threads_net_splice_max_ms = max(
                d.threads_net_splice_max_ms, _float(kv, "net_splice_max_ms")
            )
            d.threads_net_idle_skip = max(
                d.threads_net_idle_skip, _int(kv, "net_idle_skip")
            )
            d.threads_mi_hold_max_us = max(
                d.threads_mi_hold_max_us, _int(kv, "mi_hold_max_us")
            )
            d.threads_flag_dyn = max(d.threads_flag_dyn, _int(kv, "flag_dyn"))
            d.threads_flag_epoch_rebind = max(
                d.threads_flag_epoch_rebind, _int(kv, "flag_epoch_rebind")
            )
            d.threads_vault_hwm_max = max(
                d.threads_vault_hwm_max, _int(kv, "vault_hwm")
            )
            d.threads_vault_writes = max(
                d.threads_vault_writes, _int(kv, "vault_writes")
            )
            d.threads_vault_mem_hits = max(
                d.threads_vault_mem_hits, _int(kv, "vault_mem_hits")
            )
            d.threads_vault_max_ms = max(
                d.threads_vault_max_ms, _float(kv, "vault_max_ms")
            )
            d.threads_log_hwm_max = max(d.threads_log_hwm_max, _int(kv, "log_hwm"))
            d.threads_log_sent = max(d.threads_log_sent, _int(kv, "log_sent"))
            d.threads_log_drop_max = max(d.threads_log_drop_max, _int(kv, "log_drop"))
            d.threads_log_max_ms = max(d.threads_log_max_ms, _float(kv, "log_max_ms"))
            mf = kv.get("manifest", "")
            if mf:
                d.threads_manifest_last = mf
        elif event == "net.splice_slow":
            d.net_splice_slow_n += 1
        elif event == "vault.io_slow":
            d.vault_io_slow_n += 1
        elif event == "log.async_drop":
            d.log_async_drop_events += 1
            d.log_async_drop_total += _int(kv, "dropped")
            d.threads_log_hwm_max = max(d.threads_log_hwm_max, _int(kv, "hwm"))
        elif event == "boot.log_file":
            d.log_file_path = kv.get("path", d.log_file_path)
            d.log_session_id = kv.get("id", d.log_session_id)
            d.log_hardlink = _int(kv, "hardlink")
            d.log_fallback = _int(kv, "fallback")
        elif event == "boot.hot_log":
            d.hot_log_count += 1
            if not d.log_file_path:
                d.log_file_path = kv.get("path", "")
            if not d.log_session_id:
                d.log_session_id = kv.get("id", "")
        elif event == "session.peer_session":
            sid = kv.get("self_id", "")
            pid = kv.get("peer_id", "")
            if sid and sid not in d.self_ids:
                d.self_ids.append(sid)
            if pid and pid not in d.peer_ids:
                d.peer_ids.append(pid)
        elif event == "flags.unpinned_hot":
            fk = kv.get("key", "")
            if fk:
                d.flags_unpinned_hot[fk] = max(
                    d.flags_unpinned_hot[fk], _int(kv, "calls", default=1)
                )
    return d


def parse_log(path: str) -> PeerDigest:
    with open(path, encoding="utf-8", errors="replace") as f:
        return parse_lines(f, path=path)


def print_digest(d: PeerDigest, top_n: int) -> None:
    print("=" * 76)
    print(f"FILE: {os.path.basename(d.path)} ({d.path})")
    clk_parts: list[str] = []
    if d.clock_rtt_ms is not None:
        clk_parts.append(f"rtt={d.clock_rtt_ms:.1f}ms")
    if d.clock_offset_ms is not None:
        clk_parts.append(f"offset={d.clock_offset_ms:.1f}ms")
    if d.clock_jitter_ms is not None:
        clk_parts.append(f"jit={d.clock_jitter_ms:.1f}ms")
    if d.wall_skew_ms is not None:
        clk_parts.append(f"skew={d.wall_skew_ms:.0f}ms")
    clk = (" | clock " + " ".join(clk_parts)) if clk_parts else ""
    print(f"ROLE: {d.role} | lines={d.lines:,} (nola={d.nola_lines:,}){clk}")
    if (
        d.log_file_path
        or d.log_session_id
        or d.hot_log_count
        or d.self_ids
        or d.peer_ids
    ):
        lp_parts: list[str] = []
        if d.log_session_id:
            lp_parts.append(f"id={d.log_session_id}")
        if d.log_file_path:
            lp_parts.append(f"path={d.log_file_path}")
        if d.hot_log_count:
            lp_parts.append(f"hot_reattach={d.hot_log_count}")
        if d.self_ids:
            lp_parts.append(f"self_id={','.join(d.self_ids)}")
        if d.peer_ids:
            lp_parts.append(f"peer_id={','.join(d.peer_ids)}")
        print("SESSION LOG: " + " | ".join(lp_parts))

    if d.role_switches:
        sw = ", ".join(f"{f}->{t}({w})" for _, f, t, w, _ in d.role_switches)
        print(f"ROLE SWITCHES ({len(d.role_switches)}): {sw}")

    if d.fg_windows:
        avg_fps = d.fg_frames_total / (d.fg_windows * 10.0)
        b_tot = sum(d.fg_buckets)
        nola_str = ""
        if d.fg_nola_avg_n:
            nola_str = f" nola_avg={d.fg_nola_avg_sum / d.fg_nola_avg_n:.2f}ms nola_max={d.fg_nola_max_ms:.1f}ms"
        print(
            f"FRAMES ({d.fg_windows * 10}s): avg={avg_fps:.1f} fps max_gap={d.fg_max_ms:.1f}ms{nola_str}"
        )
        if b_tot:
            pcts = [100.0 * b / b_tot for b in d.fg_buckets]
            print(
                f"  buckets: <16ms={pcts[0]:.1f}% 16-33={pcts[1]:.1f}% 33-50={pcts[2]:.1f}% "
                f"50-100={pcts[3]:.1f}% 100+={pcts[4]:.1f}%"
            )

    if d.stalls:
        stalls = sorted(d.stalls, key=lambda x: x[0], reverse=True)
        print(f"STALLS: {len(stalls)} total (top {min(top_n, len(stalls))}):")
        for ms, ts, desc in stalls[:top_n]:
            print(f"  {ms:6.1f}ms [{ts}] {desc}")

    if d.perf_row_ms:
        top_rows = sorted(d.perf_row_ms.items(), key=lambda kv: kv[1], reverse=True)[
            :top_n
        ]
        print(
            "PERF TOP x0 ROWS (sum ms): "
            + ", ".join(f"{k}={v:.1f}ms" for k, v in top_rows)
        )
    if d.perf_nat_ms:
        top_nat = sorted(d.perf_nat_ms.items(), key=lambda kv: kv[1], reverse=True)[:5]
        print(
            "PERF TOP nat STEPS (sum ms): "
            + ", ".join(f"{k}={v:.1f}ms" for k, v in top_nat)
        )
    if (
        d.findall_calls
        or d.max_drops != (0, 0)
        or d.max_pe_fail != (0, 0)
        or d.max_tcb_exc
        or d.max_no_fn
    ):
        hit_pct = 100.0 * d.findall_hits / max(1, d.findall_calls + d.findall_hits)
        tops = ", ".join(f"{k}({v})" for k, v in d.findall_tops.most_common(3)) or "-"
        print(
            f"REF/FAULTS: FindAllOf={d.findall_calls} ({d.findall_ms:.1f}ms max={d.findall_max_ms:.1f}ms "
            f"hit={hit_pct:.1f}% top={tops}) drops=post:{d.max_drops[0]}/hook:{d.max_drops[1]} "
            f"pe_fail=x0:{d.max_pe_fail[0]}/nat:{d.max_pe_fail[1]} no_fn={d.max_no_fn} tcb_exc={d.max_tcb_exc}"
        )

    if d.sys_first and d.sys_last:
        sf, sl = d.sys_first, d.sys_last
        extra = ""
        if d.sys_cpu_max is not None:
            extra += f" cpu_max={d.sys_cpu_max:.1f}%"
        if sl["thd"] or sf["thd"]:
            extra += f" thd={sf['thd']:.0f}->{sl['thd']:.0f}"
        if sl["uobj"] or sf["uobj"]:
            extra += f" uobj={sf['uobj']:.0f}->{sl['uobj']:.0f}"
        print(
            f"SYS GROWTH: ws={sf['ws_mb']:.0f}->{sl['ws_mb']:.0f}MB peak_max={d.sys_peak_mb_max:.0f}MB "
            f"priv={sf['priv_mb']:.0f}->{sl['priv_mb']:.0f}MB hnd={sf['hnd']:.0f}->{sl['hnd']:.0f}"
            f"{extra} hangs={d.sys_max_hangs}"
        )

    if d.relay_windows:
        rtt_s = (
            f" rtt_max={d.relay_rtt_ms_max:.1f}ms"
            if d.relay_rtt_ms_max is not None
            else ""
        )
        print(
            f"NET ({d.relay_windows * 10}s): tx_max={d.relay_tx_kbps_max:.1f}KB/s rx_max={d.relay_rx_kbps_max:.1f}KB/s "
            f"max_b={d.relay_max_b} rx_max_b={d.relay_rx_max_b} over_mtu={d.relay_over_mtu} "
            f"loss_max={d.relay_loss_pct_max:.1f}%{rtt_s} tag_drop={d.relay_tag_drop} "
            f"frag={d.relay_frag_tx}/{d.relay_frag_rx}/drop:{d.relay_frag_drop} "
            f"hdr_lost={d.relay_hdr_lost} coal={d.relay_coal} iat_max={d.relay_iat_max:.0f}ms jit_max={d.relay_jit_max:.1f}ms"
        )
    if d.rel_windows:
        err_s = f" last_err={d.rel_last_err}" if d.rel_last_err else ""
        print(
            f"NETREL ({d.rel_windows * 10}s): max_pend={d.rel_max_pend} resend={d.rel_resend} "
            f"rx_recover={d.rel_rx_recover} dup={d.rel_dup} drop={d.rel_drop} unapplied={d.rel_unapplied}{err_s}"
        )
    if d.sdr_pings or d.sdr_states:
        ping_s = (
            f"ping avg={sum(d.sdr_pings) / len(d.sdr_pings):.0f}ms max={max(d.sdr_pings)}ms"
            if d.sdr_pings
            else "ping=-"
        )
        ql_s = f"{d.sdr_min_q_local:.2f}" if d.sdr_min_q_local is not None else "-"
        qr_s = f"{d.sdr_min_q_remote:.2f}" if d.sdr_min_q_remote is not None else "-"
        st_s = ",".join(f"{k}:{v}" for k, v in d.sdr_states.most_common())
        print(f"STEAM SDR: {ping_s} min_qual={ql_s}/{qr_s} states={st_s}")

    join_parts: list[str] = []
    if d.sx_complete:
        tot_b = sum(x[0] for x in d.sx_complete)
        tot_s = sum(x[1] for x in d.sx_complete)
        max_rate = max(x[2] for x in d.sx_complete)
        tot_dup = sum(x[3] for x in d.sx_complete)
        tot_crc = sum(x[4] for x in d.sx_complete)
        join_parts.append(
            f"sx_complete={len(d.sx_complete)} ({tot_b / (1024 * 1024):.2f}MB dur={tot_s:.2f}s max_rate={max_rate:.1f}KB/s dup={tot_dup} crc_retry={tot_crc})"
        )
    if d.sx_pkg_ready:
        join_parts.append(
            f"sx_pkg_ready={d.sx_pkg_ready} (max={d.sx_pkg_ready_max_b / (1024 * 1024):.2f}MB)"
        )
    if d.sx_stalled or d.sx_crc_bad:
        join_parts.append(f"sx_stalled={d.sx_stalled} sx_crc_bad={d.sx_crc_bad}")
    if not d.sx_complete and (d.sx10_dup_max or d.sx10_crc_retry_max):
        join_parts.append(
            f"sx10_dup={d.sx10_dup_max} sx10_crc_retry={d.sx10_crc_retry_max}"
        )
    if d.lshold_pkg_recv or d.lshold_releases:
        modes = ",".join(f"{k}:{v}" for k, v in d.lshold_modes.most_common()) or "-"
        hows = ",".join(f"{k}:{v}" for k, v in d.lshold_hows.most_common()) or "-"
        join_parts.append(
            f"lshold pkg_recv={d.lshold_pkg_recv} (modes={modes} max={d.lshold_pkg_max_b / (1024 * 1024):.2f}MB) "
            f"release={d.lshold_releases} (how={hows} max_held={d.lshold_held_max_s:.1f}s)"
        )
    if join_parts:
        print("JOIN / TRANSFER: " + " | ".join(join_parts))

    gv_parts: list[str] = []
    if d.armor_local_n or d.armor_redress_ok or d.armor_redress_fail:
        gen_s = f" gen={d.armor_redress_gen}" if d.armor_redress_gen else ""
        gv_parts.append(
            f"armor local={d.armor_local_n} redress={d.armor_redress_ok}ok/{d.armor_redress_fail}fail{gen_s}"
        )
    if (
        d.vault_restore_ok
        or d.vault_restore_fail
        or d.vault_restore_tx
        or d.vault_upload_ok
        or d.vault_upload_fail
        or d.vault_upload_start
    ):
        v_fail = (
            " ["
            + ",".join(f"{k}:{v}" for k, v in d.vault_restore_fails.most_common(3))
            + "]"
            if d.vault_restore_fails
            else ""
        )
        gv_parts.append(
            f"vault restore={d.vault_restore_ok}ok/{d.vault_restore_fail}fail{v_fail} tx={d.vault_restore_tx} "
            f"upload={d.vault_upload_ok}ok/{d.vault_upload_fail}fail"
        )
    if d.session_mod_ok or d.session_mod_fail:
        if d.session_mod_fail:
            whys = ",".join(f"{k}:{v}" for k, v in d.session_mod_whys.most_common())
            gv_parts.append(
                f"session.mod match={d.session_mod_ok} mismatch={d.session_mod_fail} ({whys})"
            )
        else:
            mf = f" manifest={d.session_mod_manifest}" if d.session_mod_manifest else ""
            gv_parts.append(f"session.mod match={d.session_mod_ok} mismatch=0{mf}")
    if gv_parts:
        print("GAMEPLAY / VISUAL: " + " | ".join(gv_parts))

    if (
        d.threads_windows
        or d.net_splice_slow_n
        or d.vault_io_slow_n
        or d.log_async_drop_events
        or d.flags_unpinned_hot
    ):
        log_drop_tot = max(d.threads_log_drop_max, d.log_async_drop_total)
        unp = ""
        if d.flags_unpinned_hot:
            top_unp = ", ".join(
                f"{k}({v})" for k, v in d.flags_unpinned_hot.most_common(5)
            )
            unp = f" unpinned=[{top_unp}]"
        mf_s = d.threads_manifest_last or "-"
        print(
            f"THREADING & ASYNC I/O: mi_hold_max_us={d.threads_mi_hold_max_us} "
            f"net_splice={d.threads_net_splice_n}(max={d.threads_net_splice_max_ms:.2f}ms,slow={d.net_splice_slow_n},idle_skip={d.threads_net_idle_skip}) "
            f"vault=hwm:{d.threads_vault_hwm_max}/writes:{d.threads_vault_writes}/mem_hits:{d.threads_vault_mem_hits}/max:{d.threads_vault_max_ms:.1f}ms/slow:{d.vault_io_slow_n} "
            f"log=hwm:{d.threads_log_hwm_max}/sent:{d.threads_log_sent}/drop:{log_drop_tot}/max:{d.threads_log_max_ms:.1f}ms "
            f"flag_dyn={d.threads_flag_dyn} rebind={d.threads_flag_epoch_rebind}{unp} manifest={mf_s}"
        )

    if d.event_counts:
        top5 = ", ".join(f"{k}={v}" for k, v in d.event_counts.most_common(5))
        print(f"TOP EVENTS (volume): {top5}")

    if d.lvl_counts:
        parts = [
            f"{k}={d.lvl_counts[k]}"
            for k in ("ERR", "WARN", "INF", "DBG")
            if d.lvl_counts[k]
        ]
        if parts:
            print("LOG LEVELS: " + ", ".join(parts))
    if d.err_events:
        print(
            "ERRORS BY EVENT: "
            + ", ".join(f"{k}={v}" for k, v in d.err_events.most_common(10))
        )
    if d.warn_events:
        print(
            "WARNINGS BY EVENT: "
            + ", ".join(f"{k}={v}" for k, v in d.warn_events.most_common(10))
        )
    if d.lint_non_logfmt or d.lint_dup_keys:
        dup_s = ""
        if d.lint_dup_events:
            dup_s = (
                " ["
                + ", ".join(f"{k}x{v}" for k, v in d.lint_dup_events.most_common(5))
                + "]"
            )
        print(
            f"LOGFMT LINT: non_logfmt={d.lint_non_logfmt} duplicate_key={d.lint_dup_keys}{dup_s}"
        )
        for lv in d.lint_samples[:top_n]:
            print(f"  L{lv.lineno} [{lv.kind}:{lv.detail}] {lv.line[:140]}")


def self_test() -> int:
    sample = [
        '[2026-12-08 20:00:00.100] [NOLA:none] boot.log_file path="C:/game/ue4ss/logs/nola-1765224000-0123456789abcdef.log" id=0123456789abcdef hardlink=1 fallback=0 keep=20',
        '[2026-12-08 20:00:00.200] [NOLA:none] boot.hot_log path="C:/game/ue4ss/logs/nola-1765224000-0123456789abcdef.log" id=0123456789abcdef',
        '[2026-12-08 20:00:01.100] [NOLA:host] role.switch from=client to=host why="coop host start" boot=host',
        "[2026-12-08 20:00:01.500] [NOLA:host] session.peer_session pid=1 view=0 self_id=0123456789abcdef peer_id=fedcba9876543210",
        "[2026-12-08 20:00:02.000] [NOLA:host] clock.sync offset_ms=-4.5 rtt_ms=28.2 jitter_ms=1.7 wall_skew_ms=-12",
        "[2026-12-08 20:00:10.000] [NOLA:host] perf.framegap10 frames=600 max_ms=42.5 b0=550 b1=40 b2=8 b3=2 b4=0 nola_avg_ms=0.85 nola_max_ms=3.4",
        "[2026-12-08 20:00:12.500] [NOLA:host] [WARN] perf.stall ms=145.2 mod_ms=4.1 top=npc_tick top_ms=3.2 nat_ms=1.5 nat_top=npc_step nat_top_ms=1.1",
        '[2026-12-08 20:01:00.000] [NOLA:host] perf.stat60 top="npc:18.5,world:6.2" nat="pe:4.4" tcb_exc=1 nat_pe=2 post_drop=3 hook_drop=4 pe_fail=5 no_fn=6 findall=12 findall_hit=88 findall_ms=9.5 findall_max_ms=2.3 findall_top=BP_AI_Human_C:7',
        "[2026-12-08 20:01:00.100] [NOLA:host] sys.stat60 ws_mb=4100 peak_mb=4500 priv_mb=5200 cpu_pct=38.5 hnd=1200 thd=92 uobj=150000 epoch=2 hangs=0",
        "[2026-12-08 20:02:00.100] [NOLA:host] sys.stat60 ws_mb=4250 peak_mb=4620 priv_mb=5400 cpu_pct=44.0 hnd=1250 thd=96 uobj=152000 epoch=3 hangs=1",
        "[2026-12-08 20:01:10.000] [NOLA:host] net.relay10 tx=500 tx_b=120000 tx_kbps=11.7 max_b=980 over_mtu=2 rx=480 rx_b=95000 rx_kbps=9.3 rx_max_b=870 rtt_ms=26.4 loss_pct=1.2 tag_drop=3 frag_tx=4 frag_tx_dg=8 frag_rx=5 frag_drop=1 hdr_lost=6 coal=7 iat_max_ms=55 jit_ms=3.5",
        '[2026-12-08 20:01:10.100] [NOLA:host] net.rel10 pend=4 resend=2 rx_recover=1 dup=3 drop=1 ack_rx=50 ack_tx=48 unapplied=2 last_err="ack \\"timeout\\""',
        "[2026-12-08 20:01:30.000] [NOLA:host] net.sdr30 ping_ms=34 quality_local=0.98 quality_remote=0.95 state=connected peer=76561198000000002",
        "[2026-12-08 20:01:30.200] [NOLA:host] net.sx act=pkg_ready req=91796770242518 size_b=4992740 asking=1",
        "[2026-12-08 20:01:30.500] [NOLA:host] net.sx act=complete req=91796770242518 size_b=4992740 dur_s=4.20 rate_kbps=1160.8 dup=2 crc_retry=1",
        "[2026-12-08 20:01:30.600] [NOLA:host] lshold.pkg_recv id=91796770242518 mode=join hs=1 kh=0 cid=ABCD pkg_b=4992740 cli_cid=EFGH cli_n=0 keep_pos=0 override_pos=0",
        "[2026-12-08 20:01:30.700] [NOLA:host] lshold.release seq=1 how=load_done held_s=6.5 raw_b=4096",
        '[2026-12-08 20:01:30.800] [NOLA:host] body.armor_local eq="5=Light_Neutral_Helmet,6=Nasos_Neutral_Armor"',
        '[2026-12-08 20:01:30.900] [NOLA:host] body.armor_redress ok=1 eq="5=Light_Neutral_Helmet" gen=STA_01_a_MeshGenerator meshes_before=9 meshes_after=9 pid=1',
        "[2026-12-08 20:01:30.950] [NOLA:host] vault.restore ok=1 src=host save=abc12345 worn=2/2 created=5 fail=0 wiped=3 wipe_fail=0 unreq=0 kept_q=1 money_from=0 money_to=5000",
        "[2026-12-08 20:01:30.960] [NOLA:host] vault.upload ok=1 seq=7 save=abc12345 chunks=3",
        "[2026-12-08 20:01:30.970] [NOLA:host] session.mod ok=1 pid=1 view=0 manifest=1,xxh64,203,F3E3F7CBD320A162",
        "[2026-12-08 20:01:31.000] [NOLA:host] [DBG] net.diag act=x1_tags view=0 len_b=128 tags=4",
        "[2026-12-08 20:01:31.100] [NOLA:host] perf.threads60 net_splice_n=42 net_splice_max_ms=1.25 net_idle_skip=900 mi_hold_max_us=18 flag_dyn=12 flag_epoch_rebind=0 vault_q=1 vault_hwm=4 vault_writes=17 vault_mem_hits=3 vault_max_ms=8.5 log_q=0 log_hwm=64 log_sent=512 log_drop=5 log_max_ms=1.2 manifest=done",
        "[2026-12-08 20:01:31.200] [NOLA:host] [WARN] net.splice_slow view=0 npcs=28 in_bytes=4096 out_bytes=12800 splice_ms=2.45 mi_hold_us=22",
        "[2026-12-08 20:01:31.300] [NOLA:host] [WARN] vault.io_slow files=3 local_ok=3 mirror_ok=2 fail=0 pruned=1 q_wait_ms=1.2 io_ms=34.5",
        "[2026-12-08 20:01:31.400] [NOLA:host] [WARN] log.async_drop dropped=5 hwm=8200 cap=8192 kept_warn_err=1",
        "[2026-12-08 20:01:31.500] [NOLA:host] [DBG] flags.unpinned_hot key=natdebug on_gt=0 tid=4242 calls=310 hint=use_x0_Flag",
        "[2026-12-08 20:01:32.000] [NOLA:host] [ERR] net.err act=wsa_init err=wsastartup_failed",
        "[2026-12-08 20:01:33.000] [NOLA:host] [WARN] steam.fail ok=0 why=user_not_ready wait_s=60",
        "unrelated engine line without NOLA envelope",
    ]
    d = parse_lines(sample, path="self_test.log")
    assert d.role == "host", d.role
    assert d.lines == len(sample) and d.nola_lines == len(sample) - 1
    assert d.lvl_counts["INF"] == 22, d.lvl_counts
    assert d.lvl_counts["DBG"] == 2, d.lvl_counts
    assert d.lvl_counts["WARN"] == 5, d.lvl_counts
    assert d.lvl_counts["ERR"] == 1, d.lvl_counts
    assert d.err_events["net.err"] == 1
    assert d.warn_events["perf.stall"] == 1 and d.warn_events["steam.fail"] == 1
    assert len(d.role_switches) == 1 and d.role_switches[0][3] == "coop host start"
    assert (
        d.clock_offset_ms == -4.5
        and d.clock_rtt_ms == 28.2
        and d.clock_jitter_ms == 1.7
        and d.wall_skew_ms == -12.0
    )
    assert (
        d.fg_windows == 1
        and d.fg_frames_total == 600
        and d.fg_max_ms == 42.5
        and d.fg_buckets == [550, 40, 8, 2, 0]
    )
    assert (
        len(d.stalls) == 1
        and d.stalls[0][0] == 145.2
        and "top=npc_tick(3.2ms)" in d.stalls[0][2]
    )
    assert (
        d.perf_row_ms["npc"] == 18.5
        and d.perf_nat_ms["pe"] == 4.4
        and d.max_drops == (3, 4)
        and d.max_pe_fail == (5, 2)
    )
    assert (
        d.findall_calls == 12
        and d.findall_hits == 88
        and d.findall_tops["BP_AI_Human_C"] == 1
    )
    assert d.sys_first is not None and d.sys_last is not None
    assert (
        d.sys_first["ws_mb"] == 4100
        and d.sys_last["ws_mb"] == 4250
        and d.sys_peak_mb_max == 4620
        and d.sys_cpu_max == 44.0
        and d.sys_max_hangs == 1
    )
    assert (
        d.relay_windows == 1
        and d.relay_tx_total == 500
        and d.relay_rx_total == 480
        and d.relay_over_mtu == 2
    )
    assert (
        d.relay_rtt_ms_max == 26.4
        and d.relay_loss_pct_max == 1.2
        and d.relay_tag_drop == 3
        and d.relay_frag_drop == 1
    )
    assert (
        d.rel_windows == 1
        and d.rel_max_pend == 4
        and d.rel_resend == 2
        and d.rel_unapplied == 2
        and d.rel_last_err == 'ack "timeout"'
    )
    assert (
        d.sdr_pings == [34]
        and d.sdr_min_q_local == 0.98
        and d.sdr_min_q_remote == 0.95
        and d.sdr_states["connected"] == 1
    )
    # Join / transfer digest assertions
    assert d.sx_pkg_ready == 1 and d.sx_pkg_ready_max_b == 4992740
    assert len(d.sx_complete) == 1 and d.sx_complete[0] == (4992740, 4.2, 1160.8, 2, 1)
    assert (
        d.lshold_pkg_recv == 1
        and d.lshold_modes["join"] == 1
        and d.lshold_releases == 1
        and d.lshold_held_max_s == 6.5
    )
    # Gameplay / visual digest assertions
    assert (
        d.armor_local_n == 1
        and d.armor_redress_ok == 1
        and d.armor_redress_gen == "STA_01_a_MeshGenerator"
    )
    assert d.vault_restore_ok == 1 and d.vault_upload_ok == 1
    assert (
        d.session_mod_ok == 1
        and d.session_mod_fail == 0
        and d.session_mod_manifest == "1,xxh64,203,F3E3F7CBD320A162"
    )
    assert (
        d.threads_windows == 1
        and d.threads_mi_hold_max_us == 18
        and d.threads_vault_hwm_max == 4
        and d.threads_vault_mem_hits == 3
        and d.threads_log_hwm_max == 8200
        and d.threads_log_drop_max == 5
        and d.log_async_drop_total == 5
        and d.net_splice_slow_n == 1
        and d.vault_io_slow_n == 1
        and d.flags_unpinned_hot["natdebug"] == 310
        and d.threads_manifest_last == "done"
    )
    # Volume & clean lint assertions
    assert d.event_counts["sys.stat60"] == 2 and d.event_counts["net.sx"] == 2
    assert d.lint_non_logfmt == 0 and d.lint_dup_keys == 0
    assert d.log_session_id == "0123456789abcdef" and d.hot_log_count == 1
    assert d.self_ids == ["0123456789abcdef"] and d.peer_ids == ["fedcba9876543210"]

    peer_sample = [
        "[2026-12-08 20:00:00.100] [NOLA:client] session.peer_session pid=0 view=0 self_id=fedcba9876543210 peer_id=0123456789abcdef",
    ]
    d_peer = parse_lines(peer_sample, path="peer.log")
    matches = find_peer_matches([d, d_peer])
    assert len(matches) == 1 and matches[0]["bidirectional"] is True, matches

    # Lint PASS case (UE4SS + .expect format)
    checked_ok, viol_ok = lint_lines(sample, path="clean.log")
    assert checked_ok == len(sample) - 1 and not viol_ok, (checked_ok, viol_ok)
    exp_ok_lines = [
        "MARK t=start",
        "h LOG items.taken_sync count=2 total=5",
        "c1 LOG quest.qn_trig ok=1 rc=ok sid=S1 seq=1 guid=G1 pid=1 uid=0 obj_pid=0",
    ]
    exp_checked, exp_viol = lint_lines(
        exp_ok_lines, path="clean.expect", expect_mode=True
    )
    assert exp_checked == 2 and not exp_viol, (exp_checked, exp_viol)

    # Lint FAIL cases: non-logfmt, duplicate key, bare token, unclosed quote
    bad_lines = [
        "[2026-12-08 20:01:35.000] [NOLA:host] [DBG] NOLA net oversize: view=0 type=1 size=1337 mtu_safe=1150",
        "[2026-12-08 20:01:36.000] [NOLA:host] quest.qn_trig ok=0 rc=not_loaded sid=S1 seq=1 guid=G1 pid=1 uid=0 pid=0 trig=0x0",
        "[2026-12-08 20:01:37.000] [NOLA:host] net.diag act=ok bare_word k=1",
        '[2026-12-08 20:01:38.000] [NOLA:host] net.diag act="unclosed',
    ]
    bad_checked, bad_viol = lint_lines(bad_lines, path="bad.log")
    assert bad_checked == 4 and len(bad_viol) == 4, bad_viol
    assert bad_viol[0].kind == "non_logfmt", bad_viol[0]
    assert bad_viol[1].kind == "duplicate_key" and "pid" in bad_viol[1].detail, (
        bad_viol[1]
    )
    assert bad_viol[2].kind == "non_logfmt" and "bare_token" in bad_viol[2].detail, (
        bad_viol[2]
    )
    assert (
        bad_viol[3].kind == "non_logfmt" and "unclosed_quote" in bad_viol[3].detail
    ), bad_viol[3]

    d_bad = parse_lines(bad_lines, path="bad.log")
    assert d_bad.lint_non_logfmt == 3 and d_bad.lint_dup_keys == 1, (
        d_bad.lint_non_logfmt,
        d_bad.lint_dup_keys,
    )

    # Quoted values round-trip the encoding of nola::lf_q for every ASCII byte.
    def lf_q_ref(s: str) -> str:
        out = ['"']
        for ch in s:
            c = ord(ch)
            if ch in '"\\':
                out.append("\\" + ch)
            elif ch in "\n\r\t":
                out.append({"\n": "\\n", "\r": "\\r", "\t": "\\t"}[ch])
            elif c < 0x20 or c == 0x7F:
                out.append(f"\\x{c:02x}")
            else:
                out.append(ch)
        out.append('"')
        return "".join(out)

    for c in range(0x80):
        val = "a" + chr(c) + "b\\" + chr(c) + "\u00e9"
        enc = lf_q_ref(val)
        kv, dups, err = parse_logfmt_strict(f"k={enc} z=1")
        assert err is None and not dups and kv == {"k": val, "z": "1"}, (
            c,
            enc,
            kv,
            err,
        )
        assert tokenize_logfmt(f"k={enc} z=1") == {"k": val, "z": "1"}, (c, enc)
        v = lint_body(f"x.y k={enc}", "rt.log", 1, enc)
        assert v is None, (c, v)
    assert tokenize_logfmt(r'k="\x01\x7f\x00a"') == {"k": "\x01\x7f\x00a"}
    for bad in (r'"\x1"', r'"\xzz"', r'"\x1g"', r'"\x0A"', r'"\X01"', r'"\q"', r'"\x"'):
        _, _, err = parse_logfmt_strict(f"k={bad}")
        assert err == "bad_escape=k", (bad, err)
        bv = lint_body(f"x.y k={bad}", "bad.log", 1, bad)
        assert bv is not None and bv.kind == "non_logfmt", (bad, bv)
    assert tokenize_logfmt(r'k="\xzz"') == {"k": "xzz"}

    print_digest(d, top_n=5)
    print("SELF-TEST PASS")
    return 0


def find_peer_matches(digests: list[PeerDigest]) -> list[dict]:
    """Correlate logs via `session.peer_session` `self_id` / `peer_id` fields."""
    by_self: dict[str, list[PeerDigest]] = defaultdict(list)
    for d in digests:
        for sid in d.self_ids:
            by_self[sid].append(d)
    pairs: list[dict] = []
    seen_pairs: set[tuple[str, str]] = set()
    for d in digests:
        for sid in d.self_ids or [d.log_session_id or "?"]:
            for pid in d.peer_ids:
                for peer_d in by_self.get(pid, []):
                    if peer_d is d:
                        continue
                    key = tuple(sorted((d.path, peer_d.path)))
                    if key in seen_pairs:
                        continue
                    seen_pairs.add(key)
                    bidir = sid != "?" and sid in peer_d.peer_ids
                    pairs.append(
                        {
                            "a": d.path,
                            "a_role": d.role,
                            "a_id": sid,
                            "b": peer_d.path,
                            "b_role": peer_d.role,
                            "b_id": pid,
                            "bidirectional": bidir,
                        }
                    )
    return pairs


def print_peer_matches(digests: list[PeerDigest]) -> int:
    print("=" * 76)
    print("PEER SESSION CORRELATION:")
    for d in digests:
        sids = ",".join(d.self_ids) or d.log_session_id or "-"
        pids = ",".join(d.peer_ids) or "-"
        print(f"  {os.path.basename(d.path)} ({d.role}): self_id={sids} peer_id={pids}")
    matches = find_peer_matches(digests)
    if not matches:
        print("  no matching self_id <-> peer_id pairs found")
        return 0
    for m in matches:
        status = "bidirectional" if m["bidirectional"] else "one-way"
        print(
            f"  MATCH [{status}]: {os.path.basename(m['a'])} ({m['a_role']}:{m['a_id']}) "
            f"<-> {os.path.basename(m['b'])} ({m['b_role']}:{m['b_id']})"
        )
    return 0


def run_lint(paths: list[str], max_show: int = 50) -> int:
    total_files = 0
    total_lines = 0
    all_viols: list[LintViolation] = []
    for p in paths:
        if not os.path.isfile(p):
            print(f"ERROR: file not found: {p}", file=sys.stderr)
            return 2
        total_files += 1
        checked, viols = lint_file(p)
        total_lines += checked
        all_viols.extend(viols)
    if all_viols:
        for v in all_viols[:max_show]:
            print(
                f"FAIL {v.path}:{v.lineno} [{v.kind}:{v.detail}] {v.line[:160]}",
                file=sys.stderr,
            )
        if len(all_viols) > max_show:
            print(
                f"... and {len(all_viols) - max_show} more violation(s)",
                file=sys.stderr,
            )
        print(
            f"FAIL log_audit --lint: {len(all_viols)} violation(s) across {total_files} file(s) ({total_lines} NOLA lines checked)",
            file=sys.stderr,
        )
        return 1
    print(
        f"PASS log_audit --lint: {total_files} file(s), {total_lines} NOLA lines checked, 0 violations"
    )
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Analyze NOLA-Stalker2-Coop logfmt UE4SS.log files"
    )
    ap.add_argument("logs", nargs="*", help="One or more UE4SS.log or .expect files")
    ap.add_argument(
        "--top",
        type=int,
        default=5,
        help="Top-N stalls/hotspots to display (default: 5)",
    )
    ap.add_argument(
        "--lint",
        action="store_true",
        help="Validate strict logfmt syntax and unique keys (exit 1 on violations)",
    )
    ap.add_argument(
        "--match-peers",
        action="store_true",
        help="Correlate multiple session logs using session.peer_session self_id/peer_id",
    )
    ap.add_argument(
        "--self-test",
        action="store_true",
        help="Run built-in logfmt parser & linter self-test",
    )
    args = ap.parse_args()

    if args.self_test:
        return self_test()
    if not args.logs:
        ap.error("provide one or more log files or pass --self-test")
    if args.lint:
        return run_lint(args.logs)
    digests: list[PeerDigest] = []
    for p in args.logs:
        if not os.path.isfile(p):
            print(f"ERROR: file not found: {p}", file=sys.stderr)
            return 2
        d = parse_log(p)
        digests.append(d)
        if not args.match_peers:
            print_digest(d, args.top)
    if args.match_peers:
        return print_peer_matches(digests)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
