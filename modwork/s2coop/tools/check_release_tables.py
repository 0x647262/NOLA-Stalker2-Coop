import argparse
import fnmatch
import os
import re
import sys

LIST = "nola_runtime.tsv"
COLS = ("kind", "name", "class", "where", "rows", "marker", "note")
SHIPPED_BRIDGE = {"flags.txt"}
DOC = "docs/RELEASE.md"
NAME_RE = re.compile(
    r'L?"([A-Za-z0-9_.\\*-]*\.(?:tsv|txt|json|bin|lua|csv|dat|id|ini|cfg|sav|part))"'
)
SRC_EXT = (".cpp", ".h", ".inc", ".hpp")


def load_list(data_dir):
    path = os.path.join(data_dir, LIST)
    if not os.path.isfile(path):
        return None, ["%s not found (%s)" % (path, DOC)]
    lines = open(path, encoding="utf-8").read().split("\n")
    head = lines[0].split("\t")
    if tuple(head) != COLS:
        return None, ["%s columns %s, expected %s" % (path, head, COLS)]
    rows = [
        dict(zip(head, l.split("\t") + [""] * len(head)))
        for l in lines[1:]
        if l.strip()
    ]
    return rows, []


def rc_name(fn):
    return re.sub(r"[^A-Z0-9]", "_", fn.upper())


def src_names(src_dir):
    found = {}
    for root, _, fs in os.walk(src_dir):
        for f in fs:
            if not f.endswith(SRC_EXT):
                continue
            p = os.path.join(root, f)
            for i, ln in enumerate(
                open(p, encoding="utf-8", errors="replace").read().split("\n"), 1
            ):
                for m in NAME_RE.finditer(ln):
                    n = m.group(1).replace("\\\\", "\\")
                    base = n.rsplit("\\", 1)[-1]
                    if not base or base.startswith(".") or base.startswith("*"):
                        continue
                    found.setdefault(base, "%s:%d" % (os.path.relpath(p, src_dir), i))
    return found


def check(dll, data_dir, src_dir=None):
    rows, fails = load_list(data_dir)
    info = []
    if rows is None:
        return fails, info
    listed = [r for r in rows if r["kind"] == "file"]
    if src_dir and os.path.isdir(src_dir):
        for name, at in sorted(src_names(src_dir).items()):
            if not any(fnmatch.fnmatchcase(name, r["name"]) for r in listed):
                fails.append(
                    "src reads %s (%s) but data/%s does not list it (%s)"
                    % (name, at, LIST, DOC)
                )
        rc = os.path.join(src_dir, "s2x_data.rc")
        rct = (
            open(rc, encoding="ascii", errors="replace").read()
            if os.path.isfile(rc)
            else ""
        )
    else:
        rct = None
    emb = 0
    for r in listed:
        if r["class"] != "a":
            continue
        n = r["name"]
        p = os.path.join(data_dir, n)
        if not os.path.isfile(p):
            fails.append(
                "runtime table %s (read by %s) missing from data/ (%s)"
                % (n, r["where"], DOC)
            )
            continue
        if rct is not None and ("%s RCDATA" % rc_name(n)) not in rct:
            fails.append(
                "runtime table %s listed in data/%s but missing from src/s2x_data.rc"
                % (n, LIST)
            )
        if dll and open(p, "rb").read() not in dll and n not in SHIPPED_BRIDGE:
            fails.append(
                "runtime table %s (read by %s) not embedded in DLL" % (n, r["where"])
            )
            continue
        emb += 1
    info.append("%d class a tables embedded byte-identical" % emb)
    return fails, info


def main():
    ap = argparse.ArgumentParser(
        description="Verify every class a runtime table is embedded in NolaNative.dll."
    )
    ap.add_argument("--dll", required=True)
    ap.add_argument(
        "--repo",
        default=os.path.dirname(
            os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        ),
    )
    a = ap.parse_args()
    dll = open(a.dll, "rb").read()
    fails, info = check(dll, os.path.join(a.repo, "data"), os.path.join(a.repo, "src"))
    for i in info:
        print("info   " + i)
    for f in fails:
        print("FAIL   " + f)
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
