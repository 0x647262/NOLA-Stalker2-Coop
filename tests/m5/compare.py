import difflib
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
DATA = os.path.join(ROOT, "data")
FLAGS_TSV = os.path.join(DATA, "flags.tsv")
EXE = os.path.join(HERE, "build", "test_world.exe")
FLAGS = os.path.join(HERE, "build", "flags.txt")

# Baseline defaults from the original s2core.lua / s2m_world.cpp fallback table.
# Production data/flags.tsv turns these features on by default, whereas the m5
# scenarios enable only the subsystem under test via explicit `flag` directives.
S2CORE_OVERRIDES = {
    "anomsync": "0",
    "dobj": "0",
    "dobjfx": "0",
    "dobjgen": "0",
    "dobjmiss": "3",
    "doorre": "0",
    "doorrot": "0",
    "ien": "0",
    "ienanim": "0",
    "ienlamp": "0",
    "ienprompt": "0",
    "ientab": "0",
}


def write_flags():
    os.makedirs(os.path.dirname(FLAGS), exist_ok=True)
    rows = []
    with open(FLAGS_TSV, encoding="utf-8") as f:
        for ln in f.read().splitlines()[1:]:
            if not ln.strip():
                continue
            parts = ln.split("\t")
            k, t, v = parts[0], parts[1], parts[2]
            if t in ("i", "f"):
                rows.append(f"{k} {S2CORE_OVERRIDES.get(k, v)}")
    with open(FLAGS, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(sorted(rows)) + "\n")


def run_cpp(scn):
    r = subprocess.run(
        [EXE, "run", scn, FLAGS, DATA],
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=False,
    )
    return r.stdout.replace("\r\n", "\n"), r.returncode


def cpp_only(scn, show):
    cpp_out, rc = run_cpp(scn)
    for ln in cpp_out.split("\n"):
        if ln.startswith(("EXPECT FAIL", "BAD SCENARIO")):
            print("    " + ln)
    print(
        "{} {} (C++ inline)".format(
            "OK  " if rc == 0 else "FAIL", os.path.basename(scn)
        )
    )
    if show:
        print(cpp_out)
    return rc == 0


def compare(scn, show, bless):
    base = os.path.basename(scn)
    ep = os.path.splitext(scn)[0] + ".expect"
    if base.startswith(("fast_", "mc_", "lock_")) and not os.path.exists(ep):
        return cpp_only(scn, show)

    cpp_out, rc = run_cpp(scn)
    if rc != 0:
        print("  C++ expectations failed:")
        for ln in cpp_out.split("\n"):
            if ln.startswith(("EXPECT FAIL", "BAD SCENARIO")):
                print("    " + ln)

    if bless:
        if rc != 0:
            print(f"FAIL {base} (rc={rc}, not blessed)")
            return False
        with open(ep, "w", encoding="utf-8", newline="\n") as f:
            f.write(cpp_out)
        print(f"BLESS {base} ({len(cpp_out.splitlines())} lines)")
        return True

    if not os.path.exists(ep):
        print(f"FAIL {base} (missing {os.path.basename(ep)}; run with --bless)")
        return False

    with open(ep, encoding="utf-8") as f:
        exp = f.read().replace("\r\n", "\n")

    a = exp.splitlines()
    b = cpp_out.splitlines()
    bad = a != b
    if bad:
        for d in difflib.unified_diff(a, b, "expect", "cpp", lineterm="", n=1):
            print("    " + d)

    ticks = sum(1 for ln in b if ln.startswith("TICK"))
    print(
        "{} {} lines={} ticks={}".format(
            "OK  " if not bad and rc == 0 else "FAIL", base, len(b), ticks
        )
    )
    if show:
        print(cpp_out)
    return not bad and rc == 0


def main():
    args = sys.argv[1:]
    show = "--show" in args
    bless = "--bless" in args
    args = [a for a in args if a not in ("--show", "--bless")]
    scns = args or sorted(glob.glob(os.path.join(HERE, "scenarios", "*.scn")))
    write_flags()
    ok = 0
    for s in scns:
        if compare(s, show, bless):
            ok += 1
    print(f"{ok}/{len(scns)} scenarios pass")
    sys.exit(0 if ok == len(scns) else 1)


if __name__ == "__main__":
    main()
