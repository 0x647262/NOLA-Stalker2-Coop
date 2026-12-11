import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORT = HERE.parent.parent
DATA = PORT / "data"
EXE = HERE / "out" / "test_quest.exe"
WORK = HERE / "out" / "work"


def flag_defaults():
    nums, strs = {}, {}
    for row in (DATA / "flags.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        if not row.strip():
            continue
        parts = row.split("\t")
        k, t, v = parts[0], parts[1], parts[2]
        if t in ("i", "f"):
            nums[k] = v
        elif t == "s" and v and " " not in v:
            strs[k] = v
    return nums, strs


def write_loot_sids(path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    sids = [
        row.split("\t")[2]
        for row in (DATA / "loot_sids.tsv").read_text(encoding="utf-8").splitlines()[1:]
        if row.strip()
    ]
    path.write_text("\n".join(sids) + "\n", encoding="utf-8")


def fresh(root: Path):
    if root.exists():
        shutil.rmtree(root)
    (root / "B").mkdir(parents=True)


bless = "--bless" in sys.argv
only = [a for a in sys.argv[1:] if not a.startswith("--")]
nums, strs = flag_defaults()
pre = [f"flag {k} {v}" for k, v in sorted(nums.items())] + [
    f"flags {k} {v}" for k, v in sorted(strs.items())
]
loot_path = HERE / "out" / "loot_sids.txt"
write_loot_sids(loot_path)
fails = total = 0
for sp in sorted((HERE / "scen_mc").glob("*.txt")):
    if only and sp.stem not in only:
        continue
    total += 1
    scen = [x.rstrip("\r") for x in sp.read_text(encoding="utf-8").splitlines()]
    WORK.mkdir(parents=True, exist_ok=True)
    fp = WORK / (sp.stem + ".mc.txt")
    fp.write_text("\n".join(pre + scen) + "\n", encoding="utf-8")
    root = WORK / ("mc_" + sp.stem)
    fresh(root)
    r = subprocess.run(
        [str(EXE), str(fp), str(root), str(DATA), str(loot_path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if r.returncode != 0:
        print("FAIL", sp.stem, "cpp error", r.stderr)
        fails += 1
        continue
    out = "\n".join(
        x
        for x in (root / "run.log")
        .read_text(encoding="utf-8")
        .replace("\r\n", "\n")
        .split("\n")
        if not x.startswith("CMD flag")
    )
    ep = sp.with_suffix(".expect")
    if bless:
        ep.write_text(out, encoding="utf-8")
        print("BLESS", sp.stem)
        continue
    exp = ep.read_text(encoding="utf-8").replace("\r\n", "\n") if ep.exists() else None
    if exp != out:
        fails += 1
        print("FAIL", sp.stem)
        if exp is not None:
            a, b = exp.split("\n"), out.split("\n")
            for i in range(max(len(a), len(b))):
                x = a[i] if i < len(a) else "<end>"
                y = b[i] if i < len(b) else "<end>"
                if x != y:
                    print("  line", i, "\n  exp:", x[:300], "\n  got:", y[:300])
                    break
    else:
        print(
            "PASS",
            sp.stem,
            "({} log lines)".format(
                sum(1 for x in out.split("\n") if x.startswith("LOG "))
            ),
        )
print(f"{total - fails}/{total} mc scenarios pass")
sys.exit(1 if fails else 0)
