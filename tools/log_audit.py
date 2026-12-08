#!/usr/bin/env python3
"""Offline multi-peer UE4SS.log logfmt performance & diagnostics analyzer for NOLA-Stalker2-Coop.

Usage:
    python tools/log_audit.py path/to/host/UE4SS.log [path/to/client/UE4SS.log ...]
    python tools/log_audit.py --top 10 UE4SS.log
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
  - clock.sync       RTT, offset, jitter, wall skew
  - role.switch      runtime host/client role transitions
  - WARN / ERR       aggregated by <mod>.<event>
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from typing import Iterable


RE_TS = re.compile(r"^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}(?:\.\d+)?)\]\s*")
RE_ENVELOPE = re.compile(
    r"\[NOLA:([A-Za-z0-9_]+)\]\s+(?:\[(DBG|WARN|ERR)\]\s+)?([a-z][a-z0-9_]*\.[a-z0-9_]+)(?:\s+(.*))?$"
)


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
                    nxt = rest[i + 1]
                    if nxt == "n":
                        buf.append("\n")
                    elif nxt == "r":
                        buf.append("\r")
                    elif nxt == "t":
                        buf.append("\t")
                    else:
                        buf.append(nxt)
                    i += 2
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
            try:
                dest[m.group(1)] += float(m.group(2))
            except ValueError:
                pass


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

    lvl_counts: Counter = field(default_factory=Counter)
    warn_events: Counter = field(default_factory=Counter)
    err_events: Counter = field(default_factory=Counter)


def parse_lines(lines: Iterable[str], path: str = "<memory>") -> PeerDigest:
    d = PeerDigest(path=path)
    for raw in lines:
        d.lines += 1
        parsed = parse_line(raw.rstrip("\r\n"))
        if parsed is None:
            continue
        ts, role, lvl, event, kv = parsed
        d.nola_lines += 1
        if d.role == "unknown":
            d.role = role
        d.lvl_counts[lvl] += 1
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
                parts.append(f"top={kv['top']}({top_ms:.1f}ms)" if top_ms is not None else f"top={kv['top']}")
            nat_ms = _opt_float(kv, "nat_ms", "nat_prev_ms")
            if nat_ms is not None:
                parts.append(f"nat={nat_ms:.1f}ms")
            if "nat_top" in kv:
                nt_ms = _opt_float(kv, "nat_top_ms")
                parts.append(f"nat_top={kv['nat_top']}({nt_ms:.1f}ms)" if nt_ms is not None else f"nat_top={kv['nat_top']}")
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
                d.sys_cpu_max = cpu if d.sys_cpu_max is None else max(d.sys_cpu_max, cpu)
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
                d.relay_rtt_ms_max = rtt if d.relay_rtt_ms_max is None else max(d.relay_rtt_ms_max, rtt)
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
                d.sdr_min_q_local = ql if d.sdr_min_q_local is None else min(d.sdr_min_q_local, ql)
            if qr is not None and qr >= 0.0:
                d.sdr_min_q_remote = qr if d.sdr_min_q_remote is None else min(d.sdr_min_q_remote, qr)
            st = kv.get("state")
            if st:
                d.sdr_states[st] += 1
    return d


def parse_log(path: str) -> PeerDigest:
    with open(path, "r", encoding="utf-8", errors="replace") as f:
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

    if d.role_switches:
        sw = ", ".join(f"{f}->{t}({w})" for _, f, t, w, _ in d.role_switches)
        print(f"ROLE SWITCHES ({len(d.role_switches)}): {sw}")

    if d.fg_windows:
        avg_fps = d.fg_frames_total / (d.fg_windows * 10.0)
        b_tot = sum(d.fg_buckets)
        nola_str = ""
        if d.fg_nola_avg_n:
            nola_str = f" nola_avg={d.fg_nola_avg_sum / d.fg_nola_avg_n:.2f}ms nola_max={d.fg_nola_max_ms:.1f}ms"
        print(f"FRAMES ({d.fg_windows * 10}s): avg={avg_fps:.1f} fps max_gap={d.fg_max_ms:.1f}ms{nola_str}")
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
        top_rows = sorted(d.perf_row_ms.items(), key=lambda kv: kv[1], reverse=True)[:top_n]
        print("PERF TOP x0 ROWS (sum ms): " + ", ".join(f"{k}={v:.1f}ms" for k, v in top_rows))
    if d.perf_nat_ms:
        top_nat = sorted(d.perf_nat_ms.items(), key=lambda kv: kv[1], reverse=True)[:5]
        print("PERF TOP nat STEPS (sum ms): " + ", ".join(f"{k}={v:.1f}ms" for k, v in top_nat))
    if d.findall_calls or d.max_drops != (0, 0) or d.max_pe_fail != (0, 0) or d.max_tcb_exc or d.max_no_fn:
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
        rtt_s = f" rtt_max={d.relay_rtt_ms_max:.1f}ms" if d.relay_rtt_ms_max is not None else ""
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
        ping_s = f"ping avg={sum(d.sdr_pings) / len(d.sdr_pings):.0f}ms max={max(d.sdr_pings)}ms" if d.sdr_pings else "ping=-"
        ql_s = f"{d.sdr_min_q_local:.2f}" if d.sdr_min_q_local is not None else "-"
        qr_s = f"{d.sdr_min_q_remote:.2f}" if d.sdr_min_q_remote is not None else "-"
        st_s = ",".join(f"{k}:{v}" for k, v in d.sdr_states.most_common())
        print(f"STEAM SDR: {ping_s} min_qual={ql_s}/{qr_s} states={st_s}")

    if d.lvl_counts:
        parts = [f"{k}={d.lvl_counts[k]}" for k in ("ERR", "WARN", "INF", "DBG") if d.lvl_counts[k]]
        if parts:
            print("LOG LEVELS: " + ", ".join(parts))
    if d.err_events:
        print("ERRORS BY EVENT: " + ", ".join(f"{k}={v}" for k, v in d.err_events.most_common(10)))
    if d.warn_events:
        print("WARNINGS BY EVENT: " + ", ".join(f"{k}={v}" for k, v in d.warn_events.most_common(10)))


def self_test() -> int:
    sample = [
        '[2026-12-08 20:00:01.100] [NOLA:host] role.switch from=client to=host why="coop host start" boot=host',
        '[2026-12-08 20:00:02.000] [NOLA:host] clock.sync offset_ms=-4.5 rtt_ms=28.2 jitter_ms=1.7 wall_skew_ms=-12',
        '[2026-12-08 20:00:10.000] [NOLA:host] perf.framegap10 frames=600 max_ms=42.5 b0=550 b1=40 b2=8 b3=2 b4=0 nola_avg_ms=0.85 nola_max_ms=3.4',
        '[2026-12-08 20:00:12.500] [NOLA:host] [WARN] perf.stall ms=145.2 mod_ms=4.1 top=npc_tick top_ms=3.2 nat_ms=1.5 nat_top=npc_step nat_top_ms=1.1',
        '[2026-12-08 20:01:00.000] [NOLA:host] perf.stat60 top="npc:18.5,world:6.2" nat="pe:4.4" tcb_exc=1 nat_pe=2 post_drop=3 hook_drop=4 pe_fail=5 no_fn=6 findall=12 findall_hit=88 findall_ms=9.5 findall_max_ms=2.3 findall_top=BP_AI_Human_C:7',
        '[2026-12-08 20:01:00.100] [NOLA:host] sys.stat60 ws_mb=4100 peak_mb=4500 priv_mb=5200 cpu_pct=38.5 hnd=1200 thd=92 uobj=150000 epoch=2 hangs=0',
        '[2026-12-08 20:02:00.100] [NOLA:host] sys.stat60 ws_mb=4250 peak_mb=4620 priv_mb=5400 cpu_pct=44.0 hnd=1250 thd=96 uobj=152000 epoch=3 hangs=1',
        '[2026-12-08 20:01:10.000] [NOLA:host] net.relay10 tx=500 tx_b=120000 tx_kbps=11.7 max_b=980 over_mtu=2 rx=480 rx_b=95000 rx_kbps=9.3 rx_max_b=870 rtt_ms=26.4 loss_pct=1.2 tag_drop=3 frag_tx=4 frag_tx_dg=8 frag_rx=5 frag_drop=1 hdr_lost=6 coal=7 iat_max_ms=55 jit_ms=3.5',
        '[2026-12-08 20:01:10.100] [NOLA:host] net.rel10 pend=4 resend=2 rx_recover=1 dup=3 drop=1 ack_rx=50 ack_tx=48 unapplied=2 last_err="ack \\"timeout\\""',
        '[2026-12-08 20:01:30.000] [NOLA:host] net.sdr30 ping_ms=34 quality_local=0.98 quality_remote=0.95 state=connected peer=76561198000000002',
        '[2026-12-08 20:01:31.000] [NOLA:host] [DBG] net.diag act=x1_tags view=0 len_b=128 tags=4',
        '[2026-12-08 20:01:32.000] [NOLA:host] [ERR] net.err act=wsa_init err=wsastartup_failed',
        '[2026-12-08 20:01:33.000] [NOLA:host] [WARN] steam.fail ok=0 why=user_not_ready wait_s=60',
        'unrelated engine line without NOLA envelope',
    ]
    d = parse_lines(sample, path="self_test.log")
    assert d.role == "host", d.role
    assert d.lines == len(sample) and d.nola_lines == len(sample) - 1
    assert d.lvl_counts["INF"] == 9, d.lvl_counts
    assert d.lvl_counts["DBG"] == 1, d.lvl_counts
    assert d.lvl_counts["WARN"] == 2, d.lvl_counts
    assert d.lvl_counts["ERR"] == 1, d.lvl_counts
    assert d.err_events["net.err"] == 1
    assert d.warn_events["perf.stall"] == 1 and d.warn_events["steam.fail"] == 1
    assert len(d.role_switches) == 1 and d.role_switches[0][3] == "coop host start"
    assert d.clock_offset_ms == -4.5 and d.clock_rtt_ms == 28.2 and d.clock_jitter_ms == 1.7 and d.wall_skew_ms == -12.0
    assert d.fg_windows == 1 and d.fg_frames_total == 600 and d.fg_max_ms == 42.5 and d.fg_buckets == [550, 40, 8, 2, 0]
    assert len(d.stalls) == 1 and d.stalls[0][0] == 145.2 and "top=npc_tick(3.2ms)" in d.stalls[0][2]
    assert d.perf_row_ms["npc"] == 18.5 and d.perf_nat_ms["pe"] == 4.4 and d.max_drops == (3, 4) and d.max_pe_fail == (5, 2)
    assert d.findall_calls == 12 and d.findall_hits == 88 and d.findall_tops["BP_AI_Human_C"] == 1
    assert d.sys_first is not None and d.sys_last is not None
    assert d.sys_first["ws_mb"] == 4100 and d.sys_last["ws_mb"] == 4250 and d.sys_peak_mb_max == 4620 and d.sys_cpu_max == 44.0 and d.sys_max_hangs == 1
    assert d.relay_windows == 1 and d.relay_tx_total == 500 and d.relay_rx_total == 480 and d.relay_over_mtu == 2
    assert d.relay_rtt_ms_max == 26.4 and d.relay_loss_pct_max == 1.2 and d.relay_tag_drop == 3 and d.relay_frag_drop == 1
    assert d.rel_windows == 1 and d.rel_max_pend == 4 and d.rel_resend == 2 and d.rel_unapplied == 2 and d.rel_last_err == 'ack "timeout"'
    assert d.sdr_pings == [34] and d.sdr_min_q_local == 0.98 and d.sdr_min_q_remote == 0.95 and d.sdr_states["connected"] == 1
    print_digest(d, top_n=5)
    print("SELF-TEST PASS")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze NOLA-Stalker2-Coop logfmt UE4SS.log files")
    ap.add_argument("logs", nargs="*", help="One or more UE4SS.log files (host + clients)")
    ap.add_argument("--top", type=int, default=5, help="Top-N stalls/hotspots to display (default: 5)")
    ap.add_argument("--self-test", action="store_true", help="Run built-in logfmt parser self-test")
    args = ap.parse_args()

    if args.self_test:
        return self_test()
    if not args.logs:
        ap.error("provide one or more log files or pass --self-test")
    for p in args.logs:
        if not os.path.isfile(p):
            print(f"ERROR: file not found: {p}", file=sys.stderr)
            return 2
        print_digest(parse_log(p), args.top)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
