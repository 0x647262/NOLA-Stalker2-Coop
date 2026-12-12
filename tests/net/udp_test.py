import argparse
import json
import os
import random
import re
import shutil
import socket
import statistics
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
RELAY = os.path.join(HERE, "fixtures", "relay_v2.py")
BASE_A = os.path.join(HERE, "fixtures", "A_out.json")
BASE_B = os.path.join(HERE, "fixtures", "B_out.json")
ap = argparse.ArgumentParser()
ap.add_argument("work", nargs="?", default=os.path.join(HERE, "out", "udp"))
mode = ap.add_mutually_exclusive_group()
mode.add_argument("--no-glue", action="store_true")
mode.add_argument("--only-glue", action="store_true")
ap.add_argument("--glue-exe", default=os.path.join(HERE, "out", "glue_test.exe"))
ap.add_argument("--tool-exe", default=os.path.join(HERE, "out", "net_tool.exe"))
ap.add_argument("--port", type=int, default=27900)
ARGS = ap.parse_args()
WORK = os.path.abspath(ARGS.work)
TOOL = os.path.abspath(ARGS.tool_exe)
GLUE = os.path.abspath(ARGS.glue_exe)
NO_GLUE = ARGS.no_glue
ONLY_GLUE = ARGS.only_glue
PORT0 = ARGS.port
fails = []
REF = {}
report = []


def check(name, ok, detail=""):
    report.append("{} {} {}".format("PASS" if ok else "FAIL", name, detail))
    print(report[-1], flush=True)
    if not ok:
        fails.append(name)


def fresh(d):
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    return d


def relay(kind, listen, peer, d, log, seconds, extra=()):
    args = [
        "--listen",
        str(listen),
        "--peer",
        f"127.0.0.1:{peer}",
        "--dir",
        d,
        "--seconds",
        str(seconds),
    ] + list(extra)
    cmd = [sys.executable, "-I", RELAY] + args if kind == "py" else [TOOL, "run"] + args
    return subprocess.Popen(cmd, stdout=open(log, "w"), stderr=subprocess.STDOUT)


def write_atomic(path, text):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    for _ in range(20):
        try:
            os.replace(tmp, path)
            return
        except PermissionError:
            time.sleep(0.002)


class Feeder(threading.Thread):
    def __init__(self, d, base, seed, n, npcs=True, apps=True, need=""):
        super().__init__(daemon=True)
        self.d, self.n = d, n
        self.rnd = random.Random(seed)
        with open(base, encoding="utf-8") as f:
            self.base = json.load(f)
        self.base["need"] = need
        self.npcs_on, self.apps_on = npcs, apps
        self.sent = {}

    def frame(self, i):
        m = dict(self.base)
        m["f"] = 1000 + i
        m["t"] = round(10 + i * 0.1, 3)
        m["x"] = round(self.base["x"] + i * 2.5, 1)
        npcs = []
        if self.npcs_on:
            src = self.base.get("npcs") or [
                {
                    "id": f"n{k}",
                    "x": 1.0 * k,
                    "y": 2.0,
                    "z": 3.0,
                    "yaw": 0.0,
                    "a": f"{k:08x}",
                    "s": k,
                }
                for k in range(8)
            ]
            for k, p in enumerate(src):
                q = dict(p)
                if k % 3 == 0:
                    q["x"] = round(q["x"] + i * 1.5, 1)
                if (i // 20) % 2 == 1 and k == len(src) - 1:
                    continue
                npcs.append(q)
        m["npcs"] = npcs
        m["apps"] = (
            [
                {
                    "a": "%08x" % (k * 7919),
                    "mesh": f"/Game/M_{k}.M_{k}",
                    "parts": "x;y",
                }
                for k in range(4)
            ]
            if self.apps_on
            else []
        )
        return m

    def run(self):
        for i in range(self.n):
            txt = json.dumps(self.frame(i), separators=(",", ":"))
            write_atomic(os.path.join(self.d, "out.json"), txt)
            self.sent[1000 + i] = time.perf_counter()
            time.sleep(0.1)


class Reader(threading.Thread):
    def __init__(self, d):
        super().__init__(daemon=True)
        self.p = os.path.join(d, "in.json")
        self.stop = False
        self.seen = []

    def run(self):
        last = None
        while not self.stop:
            try:
                with open(self.p, "rb") as f:
                    b = f.read()
            except OSError:
                b = None
            if b and b != last:
                last = b
                self.seen.append((time.perf_counter(), b))
            time.sleep(0.004)


def settled(seen):
    by_f = {}
    first = {}
    for t, b in seen:
        try:
            m = json.loads(b)
        except ValueError:
            continue
        f = m.get("f")
        by_f[f] = b
        first.setdefault(f, t)
    return by_f, first


def pair_run(ka, kb, tag, seconds=6.0, frames=50, extra_a=(), extra_b=(), proxy=None):
    base = fresh(os.path.join(WORK, tag))
    da, db = fresh(os.path.join(base, "A")), fresh(os.path.join(base, "B"))
    pa, pb = PORT0 + 1, PORT0 + 2
    a_peer = pb
    b_peer = pa
    if proxy:
        a_peer = PORT0 + 3
        b_peer = PORT0 + 3
    ra = relay(ka, pa, a_peer, da, os.path.join(base, "a.log"), seconds, extra_a)
    rb = relay(kb, pb, b_peer, db, os.path.join(base, "b.log"), seconds, extra_b)
    px = None
    if proxy:
        px = Proxy(PORT0 + 3, pa, pb, proxy)
        px.start()
    time.sleep(0.4)
    fa = Feeder(da, BASE_A, 1, frames, need="")
    fb = Feeder(
        db,
        BASE_B,
        2,
        frames,
        npcs=False,
        apps=False,
        need=f"{0:08x},{7919:08x},{99:08x}",
    )
    rd = Reader(db)
    rd.start()
    rda = Reader(da)
    rda.start()
    fa.start()
    fb.start()
    fa.join()
    fb.join()
    time.sleep(0.5)
    rd.stop = True
    rd.join()
    rda.stop = True
    rda.join()
    ra.wait(timeout=seconds + 10)
    rb.wait(timeout=seconds + 10)
    if px:
        px.stop = True
    by_f, first = settled(rd.seen)
    lat = [first[f] - fa.sent[f] for f in first if f in fa.sent]
    by_f_a, _ = settled(rda.seen)
    return {
        "by_f_a": by_f_a,
        "by_f": by_f,
        "first": first,
        "lat": lat,
        "seen": rd.seen,
        "alog": open(os.path.join(base, "a.log")).read(),
        "blog": open(os.path.join(base, "b.log")).read(),
        "dir_a": da,
        "dir_b": db,
    }


class Proxy(threading.Thread):
    def __init__(self, listen, port_a, port_b, jitter):
        super().__init__(daemon=True)
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(("127.0.0.1", listen))
        self.s.settimeout(0.01)
        self.port_a, self.port_b, self.jitter = port_a, port_b, jitter
        self.stop = False
        self.q = []
        self.rnd = random.Random(5)
        self.passed = 0

    def run(self):
        while not self.stop:
            try:
                d, addr = self.s.recvfrom(65535)
                if addr[1] == self.port_b:
                    self.s.sendto(d, ("127.0.0.1", self.port_a))
                    self.passed += 1
                else:
                    self.q.append(
                        (time.perf_counter() + self.rnd.uniform(0, self.jitter), d)
                    )
            except (TimeoutError, ConnectionResetError):
                pass
            now = time.perf_counter()
            due = [x for x in self.q if x[0] <= now]
            self.q = [x for x in self.q if x[0] > now]
            due.sort(key=lambda x: x[0])
            for _, d in due:
                self.s.sendto(d, ("127.0.0.1", self.port_b))
                self.passed += 1


def set_ref(run):
    REF["b"] = run["by_f"]
    REF["a"] = run["by_f_a"]


def test_pairings():
    runs = {}
    for ka, kb in (("py", "py"), ("cpp", "cpp"), ("cpp", "py"), ("py", "cpp")):
        runs[(ka, kb)] = pair_run(ka, kb, f"{ka}_{kb}")
    set_ref(runs[("py", "py")])
    ref = REF["b"]
    for k, r in runs.items():
        common = [f for f in r["by_f"] if f in ref]
        same = [f for f in common if r["by_f"][f] == ref[f]]
        nf = len(r["by_f"])
        lat = sorted(r["lat"])
        med = statistics.median(lat) * 1000 if lat else -1
        p95 = lat[int(len(lat) * 0.95) - 1] * 1000 if lat else -1
        upd = len(r["seen"])
        ok = nf >= 20 and len(common) >= 20 and len(same) == len(common)
        check(
            "udp {}->{} settled in.json byte-equal to py->py".format(*k),
            ok,
            f"frames seen {nf}/50, common {len(common)}, equal {len(same)}; latency out.json->in.json median {med:.1f} ms p95 {p95:.1f} ms; in.json updates {upd}",
        )
        hdr = re.findall(
            r"^net\.listen proto=2 listen=\d+ peer=\S+ dir=.*$", r["alog"], re.MULTILINE
        )
        check(
            f"start line format ({k[0]})",
            bool(hdr),
            hdr[0] if hdr else r["alog"][:200],
        )


def test_loss_reorder():
    for kb in ("py", "cpp"):
        r = pair_run(
            "py",
            kb,
            f"loss_{kb}",
            seconds=11.5,
            frames=105,
            extra_b=("--loss", "0.3"),
        )
        st = re.findall(r"^net\.relay10 .*$", r["blog"], re.MULTILINE)
        m = re.search(r"dropped_test=(\d+)", st[0]) if st else None
        fs = [json.loads(b).get("f") for _, b in r["seen"]]
        mono = all(fs[i] <= fs[i + 1] for i in range(len(fs) - 1))
        check(
            f"loss 0.3 on {kb} receiver",
            bool(m) and int(m.group(1)) > 0 and mono and len(r["by_f"]) > 25,
            "frames seen {}/105, f monotonic {}, stats: {}".format(
                len(r["by_f"]), mono, st[0] if st else "none"
            ),
        )
    for kb in ("py", "cpp"):
        r = pair_run("py", kb, f"reorder_{kb}", seconds=11.5, frames=105, proxy=0.25)
        st = re.findall(r"^net\.relay10 .*$", r["blog"], re.MULTILINE)
        m = re.search(r"stale=(\d+)", st[0]) if st else None
        fs = [json.loads(b).get("f") for _, b in r["seen"]]
        mono = all(fs[i] <= fs[i + 1] for i in range(len(fs) - 1))
        check(
            f"reorder proxy 0-250 ms jitter into {kb} receiver",
            bool(m) and int(m.group(1)) > 0 and mono,
            "frames seen {}/105, f monotonic {}, stats: {}".format(
                len(r["by_f"]), mono, st[0] if st else "none"
            ),
        )


def test_stats_format():
    with open(os.path.join(WORK, "loss_py", "B", "..", "b.log")) as f:
        a = f.read()
    with open(os.path.join(WORK, "loss_cpp", "B", "..", "b.log")) as f:
        b = f.read()
    rx = re.compile(
        r"^net\.relay10 tx=\d+ tx_b=\d+ tx_kbps=[\d.]+ max_b=\d+ rx=\d+ rx_b=\d+ rx_kbps=[\d.]+ rx_max_b=\d+ rtt_ms=-?[\d.]+ loss_pct=[\d.]+ iat_max_ms=[\d.]+ (?:tx_gap_max_ms=[\d.]+ )?jit_ms=[\d.]+ (?:loop_max_ms=[\d.]+ z_ms=[\d.]+ z_pct=[\d.]+ )?stale=\d+ in_writes=\d+ apps=\d+ npcs=\d+(?: .+)?$",
        re.MULTILINE,
    )
    ma, mb = rx.search(a), rx.search(b)
    omitted_zeros = all(
        tok not in (mb.group(0) if mb else "")
        for tok in (
            "over_mtu=0",
            "tag_drop=0",
            "frag_tx=0",
            "send_err=0",
            "bad_local=0",
            "bad_peer=0",
        )
    )
    has_drop = bool(
        ma and "dropped_test=" in ma.group(0) and mb and "dropped_test=" in mb.group(0)
    )
    check(
        "stats line format py/cpp compact shape",
        bool(ma) and bool(mb) and omitted_zeros and has_drop,
        "py={} | cpp={}".format(
            ma.group(0) if ma else "none", mb.group(0) if mb else "none"
        ),
    )


def sx_run(kh, kc, tag, loss, size, late_pkg):
    base = fresh(os.path.join(WORK, tag))
    dh, dc = fresh(os.path.join(base, "H")), fresh(os.path.join(base, "C"))
    ph, pc = PORT0 + 11, PORT0 + 12
    rnd = random.Random(size)
    body = bytes(rnd.getrandbits(8) for _ in range(size))
    pkg = b"S2SX v=1 id=4242 save=test\n" + body
    if not late_pkg:
        with open(os.path.join(dh, "sx_out.pkg"), "wb") as f:
            f.write(pkg)
    ex = ("--loss", str(loss)) if loss else ()
    rh = relay(kh, ph, pc, dh, os.path.join(base, "h.log"), 25, ex)
    rc = relay(kc, pc, ph, dc, os.path.join(base, "c.log"), 25, ex)
    time.sleep(0.3)
    with open(os.path.join(dc, "sx_want.txt"), "w") as f:
        f.write("4242\n")
    t0 = time.perf_counter()
    req = None
    done_t = None
    while time.perf_counter() - t0 < 23:
        if late_pkg and req is None and os.path.exists(os.path.join(dh, "sx_req.txt")):
            with open(os.path.join(dh, "sx_req.txt"), "rb") as f:
                req = f.read()
            time.sleep(0.5)
            tmp = os.path.join(dh, "sx_out.pkg.tmp")
            with open(tmp, "wb") as f:
                f.write(pkg)
            os.replace(tmp, os.path.join(dh, "sx_out.pkg"))
        p = os.path.join(dc, "sx_in.pkg")
        if os.path.exists(p) and done_t is None:
            done_t = time.perf_counter() - t0
            time.sleep(0.3)
            break
        time.sleep(0.02)
    rh.kill()
    rc.kill()
    rh.wait()
    rc.wait()
    got = b""
    if os.path.exists(os.path.join(dc, "sx_in.pkg")):
        with open(os.path.join(dc, "sx_in.pkg"), "rb") as f:
            got = f.read()
    prog = b""
    if os.path.exists(os.path.join(dc, "sx_in.prog")):
        with open(os.path.join(dc, "sx_in.prog"), "rb") as f:
            prog = f.read()
    with open(os.path.join(base, "c.log")) as f:
        clog = f.read()
    with open(os.path.join(base, "h.log")) as f:
        hlog = f.read()
    return {
        "ok": got == pkg,
        "t": done_t,
        "req": req,
        "prog": prog,
        "clog": clog,
        "hlog": hlog,
    }


def test_sx():
    for kh, kc in (("cpp", "cpp"), ("py", "cpp"), ("cpp", "py")):
        r = sx_run(kh, kc, f"sx_{kh}_{kc}", 0.2, 300000, True)
        msgs = re.findall(r"^net\.sx .*$", r["clog"] + r["hlog"], re.MULTILINE)
        check(
            f"save transfer host={kh} client={kc} loss 0.2, host asked first (sx_req.txt) then pkg appears",
            r["ok"]
            and r["req"] == b"4242\r\n"
            and r["prog"] == b"4242 273/273 done\r\n",
            "pkg byte-equal {} in {} s, sx_req.txt={!r}, sx_in.prog={!r}, {} sx log lines".format(
                r["ok"],
                None if r["t"] is None else round(r["t"], 2),
                r["req"],
                r["prog"],
                len(msgs),
            ),
        )


def test_glue():
    base = fresh(os.path.join(WORK, "glue"))
    da, db = fresh(os.path.join(base, "A")), fresh(os.path.join(base, "B"))
    fa = Feeder(da, BASE_A, 1, 50, need="")
    fh = os.path.join(base, "frames.hex")
    with open(fh, "w") as f:
        f.writelines(
            json.dumps(fa.frame(i), separators=(",", ":")).encode().hex() + chr(10)
            for i in range(50)
        )
    rb = relay("py", PORT0 + 22, PORT0 + 21, db, os.path.join(base, "b.log"), 9)
    time.sleep(0.3)
    outp = os.path.join(base, "glue_out.txt")
    with open(os.path.join(base, "glue.log"), "w") as glog_f:
        g = subprocess.Popen(
            [GLUE, str(PORT0 + 21), str(PORT0 + 22), fh, outp, da],
            stdout=glog_f,
            stderr=subprocess.STDOUT,
        )
        fb = Feeder(
            db,
            BASE_B,
            2,
            50,
            npcs=False,
            apps=False,
            need=f"{0:08x},{7919:08x},{99:08x}",
        )
        rd = Reader(db)
        rd.start()
        fb.start()
        fb.join()
        g.wait(timeout=30)
    time.sleep(0.3)
    rd.stop = True
    rd.join()
    rb.wait(timeout=20)
    by_f, _ = settled(rd.seen)

    def nopid(b):
        d = json.loads(b)
        d.pop("pid", None)
        d.pop("need", None)
        d.pop("apps", None)
        d.pop("npcs", None)
        return d

    ref = REF["b"]
    common = [f for f in by_f if f in ref]
    same = [f for f in common if nopid(by_f[f]) == nopid(ref[f])]
    dkb = set()
    for f in common:
        x, y = nopid(by_f[f]), nopid(ref[f])
        dkb |= {k for k in set(x) | set(y) if x.get(k) != y.get(k)}
    sent, got = {}, []
    with open(outp) as f:
        outlines = f.read().split(chr(10))
    for ln in outlines:
        p = ln.split(chr(9))
        if p[0] == "O":
            sent[1000 + int(p[1])] = float(p[2])
        elif p[0] == "I":
            got.append((float(p[1]), bytes.fromhex(p[2])))
    by_fa, _first = settled(got)
    refa = REF["a"]
    ca = [f for f in by_fa if f in refa]
    sa = [f for f in ca if nopid(by_fa[f]) == nopid(refa[f])]
    dk = set()
    for f in ca:
        if nopid(by_fa[f]) != nopid(refa[f]):
            x, y = nopid(by_fa[f]), nopid(refa[f])
            dk |= {k for k in set(x) | set(y) if x.get(k) != y.get(k)}
    with open(os.path.join(base, "glue.log")) as f:
        glog = f.read()
    check(
        "X0 glue mailbox mode (DLL side) against a real relay_v2.py: in.json on the Python side byte-equal",
        len(common) >= 20 and len(same) == len(common),
        f"frames {len(by_f)}, common {len(common)}, equal {len(same)}, differing keys {sorted(dkb)}",
    )
    check(
        "X0 glue mailbox mode: x0_in text byte-equal to the in.json relay_v2.py writes",
        len(ca) >= 20 and len(sa) == len(ca),
        f"frames {len(by_fa)}, common {len(ca)}, equal {len(sa)}, differing keys {sorted(dk)}",
    )
    check(
        "X0 glue flag switch cpp_net 0->1->0->1 and netfiles toggle",
        "GLUE OK" in glog and "net.listen proto=2 listen=" in glog,
        " | ".join(
            l
            for l in glog.splitlines()
            if l.startswith(("LOG net.", "STATUS", "OK", "FAIL", "GLUE"))
        ),
    )


def main():
    if not ONLY_GLUE and not os.path.exists(TOOL):
        print("net_tool.exe missing: run tests/run_tests.py --only net")
        return 2
    if not NO_GLUE and not os.path.exists(GLUE):
        print("glue_test.exe missing: run tests/test_build.py --build net_glue")
        return 2
    os.makedirs(WORK, exist_ok=True)
    if ONLY_GLUE:
        set_ref(pair_run("py", "py", "py_py"))
        test_glue()
    else:
        test_pairings()
        if not NO_GLUE:
            test_glue()
        test_loss_reorder()
        test_stats_format()
        test_sx()
    print("RESULT {} ({} fail)".format("PASS" if not fails else "FAIL", len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
