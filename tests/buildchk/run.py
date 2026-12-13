import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
import gen_buildchk as G

RETAIL = G.EXE_DEFAULT
DEV = r"C:\S2DevRoot2\Stalker2\Binaries\Win64\Stalker2-Win64-Shipping.exe"
SYNTH_DIR = os.path.join(HERE, "out", "synth")
SYNTH = os.path.join(SYNTH_DIR, "Stalker2-Win64-Shipping.exe")
EXE = os.path.join(HERE, "out", "test_buildchk.exe")

fails = 0


def check(ok, what):
    global fails
    print("{} {}".format("PASS" if ok else "FAIL", what))
    if not ok:
        fails += 1


def run_cpp(path, want, first="-", sub=""):
    r = subprocess.run(
        [EXE, "file", path, want, first, sub],
        capture_output=True,
        text=True,
        errors="replace",
        check=False,
    )
    out = r.stdout + r.stderr
    for line in out.splitlines():
        if line.startswith(("PASS ", "FAIL ")):
            print(f"{line[:4]} [cpp] {line[5:]}")
        elif line.startswith("  "):
            print(line)
    if r.returncode not in (0, 1):
        check(False, f"test_buildchk.exe exit {r.returncode} on {path}")
    return out


def py_mismatch(pe, rows):
    bad = []
    for r in rows:
        buf = pe.read(r["at"], len(r["pat"]))
        if not G.tokens_match(r["pat"], buf):
            bad.append(r["name"])
    return bad


def run_pe_re():
    r = subprocess.run(
        [sys.executable, "-I", os.path.join(HERE, "test_pe_re.py")],
        capture_output=True,
        text=True,
        errors="replace",
        check=False,
    )
    for line in (r.stdout + r.stderr).splitlines():
        if line.startswith(("PASS ", "FAIL ")):
            print(f"{line[:4]} [pe_re] {line[5:]}")
    check(r.returncode == 0, "test_pe_re.py offline pe_util/s2_re checks")


def main():
    run_pe_re()
    if not os.path.isfile(EXE):
        check(False, "test_buildchk.exe not built")
        return
    with open(RETAIL, "rb") as f:
        data = f.read()
    g = G.generate(data)
    with open(
        os.path.join(REPO, "data", "buildchk.tsv"), encoding="utf-8", newline=""
    ) as f:
        tsv = f.read()
    with open(
        os.path.join(REPO, "src", "s2x_buildchk_tab.inc"), encoding="ascii", newline=""
    ) as f:
        inc = f.read()
    check(
        g["tsv"] == tsv,
        "data/buildchk.tsv is up to date with the retail exe, data/hooks.tsv and src (rerun tools/gen_buildchk.py)",
    )
    check(
        g["inc"] == inc,
        "src/s2x_buildchk_tab.inc is up to date (rerun tools/gen_buildchk.py)",
    )
    _, mrows = G.read_manifest(G.MANIFEST)
    check(
        g["manifest"] == len(mrows) and g["manifest"] >= 200,
        "table has the {} hook manifest rows and {} source rows".format(
            len(mrows), g["extra"]
        ),
    )
    check(
        g["via_ok"] == sum(1 for r in mrows if r["via"])
        and sum(1 for r in mrows if r["kind"] == "read") >= 30,
        "every read/offset row resolves through its via on the retail exe ({} rows)".format(
            g["via_ok"]
        ),
    )
    with tempfile.TemporaryDirectory() as td:
        t1, t2 = os.path.join(td, "buildchk.tsv"), os.path.join(td, "tab.inc")
        r = subprocess.run(
            [
                sys.executable,
                "-I",
                os.path.join(REPO, "tools", "gen_buildchk.py"),
                "--quiet",
                "--out-tsv",
                t1,
                "--out-inc",
                t2,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        with open(t1, "rb") as f1, open(t2, "rb") as f2:
            same = (
                r.returncode == 0
                and f1.read() == tsv.encode("utf-8")
                and f2.read() == inc.encode("ascii")
            )
        check(
            same,
            "generator CLI rerun to a temp dir gives the committed files byte for byte",
        )
    rows = g["rows"]
    pe = G.Pe(data)
    check(
        py_mismatch(pe, rows) == [],
        f"python matcher: all {len(rows)} rows match the retail exe",
    )
    run_cpp(RETAIL, "ok")
    if os.path.isfile(DEV):
        run_cpp(DEV, "ok")
    else:
        print(f"  note: dev exe {DEV} missing, case not run")
    os.makedirs(SYNTH_DIR, exist_ok=True)
    buf = bytearray(data)
    e = struct.unpack_from("<I", buf, 0x3C)[0]
    try:
        man = rows[: g["manifest"]]
        tgt = man[len(man) // 2]
        spans = [(r["at"], r["at"] + len(r["pat"]), r["name"]) for r in rows]
        k = next(
            i
            for i, t in enumerate(tgt["pat"])
            if t != "??" and sum(1 for a, b, n in spans if a <= tgt["at"] + i < b) == 1
        )
        off = pe.section(tgt["at"])
        fo = off[3] + tgt["at"] - off[1] + k
        buf[fo] ^= 0x01
        with open(SYNTH, "wb") as f:
            f.write(buf)
        exp = py_mismatch(G.Pe(bytes(buf)), rows)
        check(
            exp == [tgt["name"]],
            "synth byte change: python sees only {} differ ({})".format(
                tgt["name"], exp[:3]
            ),
        )
        run_cpp(
            SYNTH,
            "fail",
            tgt["name"],
            "why=sig_mismatch bad=1 total={} first={}@{:x}".format(
                len(rows), tgt["name"], tgt["at"]
            ),
        )
        buf[fo] ^= 0x01

        ts = struct.unpack_from("<I", buf, e + 8)[0]
        struct.pack_into("<I", buf, e + 8, ts ^ 0x00010000)
        with open(SYNTH, "wb") as f:
            f.write(buf)
        run_cpp(
            SYNTH,
            "fail",
            "-",
            "why=ident_mismatch bad=0 total={} found_ver={} found_ts={:08x} expect_ver={} expect_ts={:08x} expect_build={}".format(
                len(rows), g["ver"], ts ^ 0x00010000, g["ver"], ts, g["build"]
            ),
        )
        struct.pack_into("<I", buf, e + 8, ts)

        extra = rows[g["manifest"] :]
        src = extra[len(extra) // 2] if extra else rows[len(rows) // 2]
        so = pe.section(src["at"])
        lo = so[3] + src["at"] - so[1] - 16
        n = 256
        saved = bytes(buf[lo : lo + n + 1])
        buf[lo + 1 : lo + n + 1] = saved[:n]
        buf[lo] = 0xCC
        with open(SYNTH, "wb") as f:
            f.write(buf)
        exp = py_mismatch(G.Pe(bytes(buf)), rows)
        check(
            src["name"] in exp,
            "synth shift: python sees {}@{:x} differ ({} rows: {})".format(
                src["name"], src["at"], len(exp), exp[:4]
            ),
        )
        if exp:
            run_cpp(
                SYNTH,
                "fail",
                exp[0],
                f"why=sig_mismatch bad={len(exp)} total={len(rows)} first={exp[0]}@",
            )
        buf[lo : lo + n + 1] = saved

        tv = next(s for s in pe.sections if s[0] == ".text")
        so2 = e + 24 + struct.unpack_from("<H", buf, e + 20)[0]
        for i in range(len(pe.sections)):
            if buf[so2 + 40 * i : so2 + 40 * i + 5] == b".text":
                struct.pack_into("<I", buf, so2 + 40 * i + 8, tv[2] + 0x10)
        with open(SYNTH, "wb") as f:
            f.write(buf)
        run_cpp(SYNTH, "fail", "-", "found_text=%x " % (tv[2] + 0x10))
    finally:
        if os.path.exists(SYNTH):
            os.remove(SYNTH)
    check(not os.path.exists(SYNTH), "synthetic copy deleted")


if __name__ == "__main__":
    main()
    print(f"buildchk run.py: {fails} fail")
    sys.exit(1 if fails else 0)
