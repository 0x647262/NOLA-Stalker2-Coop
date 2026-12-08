#!/usr/bin/env python3
"""Offline multi-peer UE4SS.log performance & diagnostics analyzer for NOLA-Stalker2-Coop.

Usage:
    python tools/log_audit.py path/to/host/UE4SS.log [path/to/client/UE4SS.log ...]
    python tools/log_audit.py --top 10 UE4SS.log

Parses default field UE4SS.log files (no flightrec=1 required):
  - Aligns multi-peer sessions via `NOLA clock state:` wall_skew_ms
  - Summarizes FPS / framegap buckets / NOLA ms share
  - Ranks worst stalls with mod_prev/top + nat_prev/nat_top attribution
  - Aggregates `NOLA perf 60 s` hotspots, FindAllOf scans, drops & faults
  - Summarizes `NOLA sys 60 s` RAM / handle / UObject growth trends
  - Summarizes `relay stats 10s`, `NOLA netrel 10 s`, `steam sdr 30s`
  - Extracts errors, disconnects, INV triggers, and bilingual natnpc/natpe anomalies
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field


RE_TS = re.compile(r"^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}(?:\.\d+)?)\]")
RE_ROLE = re.compile(r"\[NOLA:(host|client)\]")
RE_LVL_TAG = re.compile(r"\[NOLA:(?:host|client)\]\s+\[(DBG|WARN|ERR)\]")
RE_FRAMEGAP = re.compile(
    r"NOLA framegap 10 s: frames=(\d+) frame_gap_max=([\d.]+) ms"
    r"(?: bkt=<16:(\d+),33:(\d+),50:(\d+),100:(\d+),100\+:(\d+) nola_avg=([\d.]+) ms nola_max=([\d.]+) ms)?"
)
RE_STALL = re.compile(
    r"NOLA stall: gap=([\d.]+) ms mod_prev=([\d.]+) ms top=(\S+) ([\d.]+) ms"
    r"(?: nat_prev=([\d.]+) ms nat_top=(\S+) ([\d.]+) ms)?"
)
RE_PERF60 = re.compile(
    r"NOLA perf 60 s: top=\[(.*?)\](?: nat=\[(.*?)\] tcb_exc=(\d+) nat_pe=(\d+))?"
    r" drops=post:(\d+)/hook:(\d+) pe_fail=(\d+) no_fn=(\d+) findall=(\d+)\(hit=(\d+) ([\d.]+)ms max=([\d.]+)ms top=([^)]+)\)"
)
RE_SYS60 = re.compile(
    r"NOLA sys 60 s: ws=([\d.]+)MB priv=([\d.]+)MB handles=(\d+) uobj=(\d+) epoch=(\d+) hangs=(\d+)"
)
RE_RELAY = re.compile(
    r"relay stats 10s: sent=(\d+) \((\d+) B(?: ([\d.]+)KB/s)?, max (\d+) B, over \d+ B: (\d+), tag_drop=(\d+)\)"
    r" frag_tx=(\d+)/(\d+) frag_rx_ok=(\d+) frag_rx_drop=(\d+).*?recv=(\d+)"
    r"(?: \((\d+) B ([\d.]+)KB/s\) hdr_lost=(\d+) coal=(\d+) iat_max=([\d.]+)ms jit=([\d.]+)ms)?"
)
RE_NETREL = re.compile(
    r"NOLA netrel 10 s: pendentes=(\d+) reenviados=(\d+) recebidos_de_novo=(\d+) duplicados_ignorados=(\d+) desistidos=(\d+)"
)
RE_SDR = re.compile(r"steam sdr 30s: peer=(\d+) state=(\d+) ping=(-?\d+)ms qual=([-\d.]+)/([-\d.]+)")
RE_CLOCK = re.compile(r"NOLA clock state:.*?rtt_ms=([\d.]+).*?wall_skew_ms=(-?\d+)")
RE_ERROR = re.compile(
    r"(NOLA x0 error|switched OFF|NOLA INV |NOLA PEER SILENT|NOLA PEER LEFT|NOLA natpe|"
    r"queue overflow|first ProcessEvent SEH|NAO aplicado|ultimo_erro=\S+)"
)


@dataclass
class PeerDigest:
    path: str
    role: str = "unknown"
    lines: int = 0
    wall_skew_ms: int | None = None
    clock_rtt_ms: float | None = None

    fg_windows: int = 0
    fg_frames_total: int = 0
    fg_max_ms: float = 0.0
    fg_buckets: list[int] = field(default_factory=lambda: [0, 0, 0, 0, 0])
    fg_nola_avg_sum: float = 0.0
    fg_nola_max_ms: float = 0.0

    stalls: list[tuple[float, str, str]] = field(default_factory=list)
    perf_row_ms: dict[str, float] = field(default_factory=lambda: defaultdict(float))
    perf_nat_ms: dict[str, float] = field(default_factory=lambda: defaultdict(float))
    findall_calls: int = 0
    findall_hits: int = 0
    findall_ms: float = 0.0
    findall_max_ms: float = 0.0
    findall_tops: Counter = field(default_factory=Counter)
    max_drops: tuple[int, int] = (0, 0)
    max_pe_fail: tuple[int, int] = (0, 0)
    max_tcb_exc: int = 0

    sys_first: dict[str, float] | None = None
    sys_last: dict[str, float] | None = None
    sys_max_hangs: int = 0

    relay_windows: int = 0
    relay_tx_kbps_max: float = 0.0
    relay_rx_kbps_max: float = 0.0
    relay_hdr_lost: int = 0
    relay_coal: int = 0
    relay_frag_drop: int = 0
    relay_iat_max: float = 0.0
    relay_jit_max: float = 0.0

    netrel_events: int = 0
    netrel_max_pending: int = 0
    netrel_retrans: int = 0
    netrel_gone: int = 0

    sdr_pings: list[int] = field(default_factory=list)
    sdr_min_qual: float = 1.0

    errors: Counter = field(default_factory=Counter)
    lvl_counts: Counter = field(default_factory=Counter)


def _parse_top_list(blob: str, dest: dict[str, float]) -> None:
    if not blob.strip():
        return
    for item in blob.split(", "):
        m = re.match(r"(\S+)\s+([\d.]+)/([\d.]+)ms", item.strip())
        if m:
            dest[m.group(1)] += float(m.group(2))


def parse_log(path: str) -> PeerDigest:
    d = PeerDigest(path=path)
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for raw in f:
            d.lines += 1
            line = raw.rstrip("\r\n")
            ts_m = RE_TS.match(line)
            ts = ts_m.group(1) if ts_m else ""

            if d.role == "unknown":
                rm = RE_ROLE.search(line)
                if rm:
                    d.role = rm.group(1)

            lm = RE_LVL_TAG.search(line)
            if lm:
                d.lvl_counts[lm.group(1)] += 1

            cm = RE_CLOCK.search(line)
            if cm:
                d.clock_rtt_ms = float(cm.group(1))
                d.wall_skew_ms = int(cm.group(2))

            fm = RE_FRAMEGAP.search(line)
            if fm:
                d.fg_windows += 1
                d.fg_frames_total += int(fm.group(1))
                d.fg_max_ms = max(d.fg_max_ms, float(fm.group(2)))
                if fm.group(3) is not None:
                    for i in range(5):
                        d.fg_buckets[i] += int(fm.group(3 + i))
                    d.fg_nola_avg_sum += float(fm.group(8))
                    d.fg_nola_max_ms = max(d.fg_nola_max_ms, float(fm.group(9)))
                continue

            sm = RE_STALL.search(line)
            if sm:
                gap = float(sm.group(1))
                desc = f"mod={sm.group(2)}ms top={sm.group(3)}({sm.group(4)}ms)"
                if sm.group(5) is not None:
                    desc += f" nat={sm.group(5)}ms nat_top={sm.group(6)}({sm.group(7)}ms)"
                d.stalls.append((gap, ts, desc))
                continue

            pm = RE_PERF60.search(line)
            if pm:
                _parse_top_list(pm.group(1), d.perf_row_ms)
                if pm.group(2):
                    _parse_top_list(pm.group(2), d.perf_nat_ms)
                if pm.group(3):
                    d.max_tcb_exc = max(d.max_tcb_exc, int(pm.group(3)))
                nat_pe = int(pm.group(4)) if pm.group(4) else 0
                d.max_drops = (max(d.max_drops[0], int(pm.group(5))), max(d.max_drops[1], int(pm.group(6))))
                d.max_pe_fail = (max(d.max_pe_fail[0], int(pm.group(7))), max(d.max_pe_fail[1], nat_pe))
                d.findall_calls += int(pm.group(9))
                d.findall_hits += int(pm.group(10))
                d.findall_ms += float(pm.group(11))
                d.findall_max_ms = max(d.findall_max_ms, float(pm.group(12)))
                top_f = pm.group(13)
                if top_f != "-":
                    d.findall_tops[top_f.split(":")[0]] += 1
                continue

            ym = RE_SYS60.search(line)
            if ym:
                rec = {
                    "ws": float(ym.group(1)),
                    "priv": float(ym.group(2)),
                    "handles": float(ym.group(3)),
                    "uobj": float(ym.group(4)),
                    "epoch": float(ym.group(5)),
                }
                if d.sys_first is None:
                    d.sys_first = rec
                d.sys_last = rec
                d.sys_max_hangs = max(d.sys_max_hangs, int(ym.group(6)))
                continue

            rm = RE_RELAY.search(line)
            if rm:
                d.relay_windows += 1
                if rm.group(3):
                    d.relay_tx_kbps_max = max(d.relay_tx_kbps_max, float(rm.group(3)))
                d.relay_frag_drop += int(rm.group(10))
                if rm.group(13):
                    d.relay_rx_kbps_max = max(d.relay_rx_kbps_max, float(rm.group(13)))
                    d.relay_hdr_lost += int(rm.group(14))
                    d.relay_coal += int(rm.group(15))
                    d.relay_iat_max = max(d.relay_iat_max, float(rm.group(16)))
                    d.relay_jit_max = max(d.relay_jit_max, float(rm.group(17)))
                continue

            nm = RE_NETREL.search(line)
            if nm:
                d.netrel_events += 1
                d.netrel_max_pending = max(d.netrel_max_pending, int(nm.group(1)))
                d.netrel_retrans += int(nm.group(2))
                d.netrel_gone += int(nm.group(5))
                continue

            sdm = RE_SDR.search(line)
            if sdm:
                ping = int(sdm.group(3))
                if ping >= 0:
                    d.sdr_pings.append(ping)
                q1, q2 = float(sdm.group(4)), float(sdm.group(5))
                if q1 >= 0:
                    d.sdr_min_qual = min(d.sdr_min_qual, q1)
                if q2 >= 0:
                    d.sdr_min_qual = min(d.sdr_min_qual, q2)
                continue

            em = RE_ERROR.search(line)
            if em:
                d.errors[em.group(1)] += 1

    return d


def print_digest(d: PeerDigest, top_n: int) -> None:
    print("=" * 76)
    print(f"FILE: {os.path.basename(d.path)} ({d.path})")
    clk = ""
    if d.wall_skew_ms is not None:
        clk = f" | clock rtt={d.clock_rtt_ms:.0f}ms skew={d.wall_skew_ms}ms"
    print(f"ROLE: {d.role} | lines={d.lines:,}{clk}")

    if d.fg_windows:
        avg_fps = d.fg_frames_total / (d.fg_windows * 10.0)
        b_tot = sum(d.fg_buckets)
        nola_avg = d.fg_nola_avg_sum / d.fg_windows
        print(
            f"FRAMES ({d.fg_windows * 10}s): avg={avg_fps:.1f} fps max_gap={d.fg_max_ms:.0f}ms "
            f"nola_avg={nola_avg:.2f}ms nola_max={d.fg_nola_max_ms:.1f}ms"
        )
        if b_tot:
            pcts = [100.0 * b / b_tot for b in d.fg_buckets]
            print(
                f"  buckets: <16ms={pcts[0]:.1f}% 16-33={pcts[1]:.1f}% 33-50={pcts[2]:.1f}% "
                f"50-100={pcts[3]:.1f}% 100+={pcts[4]:.1f}%"
            )

    if d.stalls:
        d.stalls.sort(key=lambda x: x[0], reverse=True)
        print(f"STALLS: {len(d.stalls)} total (top {min(top_n, len(d.stalls))}):")
        for gap, ts, desc in d.stalls[:top_n]:
            print(f"  {gap:6.0f}ms [{ts}] {desc}")

    if d.perf_row_ms:
        top_rows = sorted(d.perf_row_ms.items(), key=lambda kv: kv[1], reverse=True)[:top_n]
        print("PERF TOP x0 ROWS (sum ms): " + ", ".join(f"{k}={v:.1f}ms" for k, v in top_rows))
    if d.perf_nat_ms:
        top_nat = sorted(d.perf_nat_ms.items(), key=lambda kv: kv[1], reverse=True)[:5]
        print("PERF TOP nat STEPS (sum ms): " + ", ".join(f"{k}={v:.1f}ms" for k, v in top_nat))
    if d.findall_calls or d.max_drops != (0, 0) or d.max_pe_fail != (0, 0) or d.max_tcb_exc:
        hit_pct = 100.0 * d.findall_hits / max(1, d.findall_calls + d.findall_hits)
        tops = ", ".join(f"{k}({v})" for k, v in d.findall_tops.most_common(3)) or "-"
        print(
            f"REF/FAULTS: FindAllOf={d.findall_calls} ({d.findall_ms:.1f}ms max={d.findall_max_ms:.1f}ms "
            f"hit={hit_pct:.1f}% top={tops}) drops=post:{d.max_drops[0]}/hook:{d.max_drops[1]} "
            f"pe_fail=x0:{d.max_pe_fail[0]}/nat:{d.max_pe_fail[1]} tcb_exc={d.max_tcb_exc}"
        )

    if d.sys_first and d.sys_last:
        sf, sl = d.sys_first, d.sys_last
        print(
            f"SYS GROWTH: ws={sf['ws']:.0f}->{sl['ws']:.0f}MB priv={sf['priv']:.0f}->{sl['priv']:.0f}MB "
            f"handles={sf['handles']:.0f}->{sl['handles']:.0f} uobj={sf['uobj']:.0f}->{sl['uobj']:.0f} "
            f"hangs={d.sys_max_hangs}"
        )

    if d.relay_windows:
        print(
            f"NET ({d.relay_windows * 10}s): tx_max={d.relay_tx_kbps_max:.1f}KB/s rx_max={d.relay_rx_kbps_max:.1f}KB/s "
            f"hdr_lost={d.relay_hdr_lost} coal={d.relay_coal} frag_drop={d.relay_frag_drop} "
            f"iat_max={d.relay_iat_max:.0f}ms jit_max={d.relay_jit_max:.1f}ms"
        )
    if d.netrel_events:
        print(
            f"NETREL: windows={d.netrel_events} max_pending={d.netrel_max_pending} "
            f"retrans={d.netrel_retrans} dropped={d.netrel_gone}"
        )
    if d.sdr_pings:
        avg_p = sum(d.sdr_pings) / len(d.sdr_pings)
        print(f"STEAM SDR: ping avg={avg_p:.0f}ms max={max(d.sdr_pings)}ms min_qual={d.sdr_min_qual:.2f}")

    if d.lvl_counts:
        parts = [f"{k}={d.lvl_counts[k]}" for k in ("ERR", "WARN", "DBG") if d.lvl_counts[k]]
        if parts:
            print("LOG LEVELS: " + ", ".join(parts))
    if d.errors:
        print("ANOMALIES / ERRORS: " + ", ".join(f"{k}={v}" for k, v in d.errors.most_common(10)))


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze NOLA-Stalker2-Coop UE4SS.log files")
    ap.add_argument("logs", nargs="+", help="One or more UE4SS.log files (host + clients)")
    ap.add_argument("--top", type=int, default=5, help="Top-N stalls/hotspots to display (default: 5)")
    args = ap.parse_args()

    for p in args.logs:
        if not os.path.isfile(p):
            print(f"ERROR: file not found: {p}", file=sys.stderr)
            return 2
        print_digest(parse_log(p), args.top)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
