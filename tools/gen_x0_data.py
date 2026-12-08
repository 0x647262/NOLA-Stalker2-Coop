import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "data")
SRC = os.path.join(ROOT, "src")
RUNTIME = "nola_runtime.tsv"
RUNTIME_COLS = ("kind", "name", "class", "where", "rows", "marker", "note")


def rc_name(fn):
    return re.sub(r"[^A-Z0-9]", "_", fn.upper())


def runtime_rows():
    lines = open(os.path.join(DATA, RUNTIME), encoding="utf-8", newline="").read().split("\n")
    head = lines[0].rstrip("\r").split("\t")
    rows = [dict(zip(head, l.rstrip("\r").split("\t") + [""] * len(head))) for l in lines[1:] if l.strip()]
    return head, rows


def write_rc():
    head, rows = runtime_rows()
    if tuple(head) != RUNTIME_COLS:
        raise SystemExit("%s columns %s, expected %s" % (RUNTIME, head, RUNTIME_COLS))
    seen = set()
    bad = []
    for r in rows:
        r["rows"] = ""
        if r["kind"] not in ("file", "flag") or r["class"] not in ("a", "b", "c"):
            bad.append("%s %s: kind/class" % (r["kind"], r["name"]))
        if (r["kind"], r["name"]) in seen:
            bad.append("duplicate row %s %s" % (r["kind"], r["name"]))
        seen.add((r["kind"], r["name"]))
        if r["kind"] == "file" and r["class"] == "a":
            src = os.path.join(DATA, r["name"])
            if not os.path.isfile(src):
                bad.append("class a table %s is not in data/" % r["name"])
    if bad:
        raise SystemExit("; ".join(bad))
    with open(os.path.join(DATA, RUNTIME), "w", encoding="utf-8", newline="\n") as f:
        f.write("\t".join(head) + "\n")
        for r in rows:
            f.write("\t".join(r[c] for c in head) + "\n")
    emb = sorted(r["name"] for r in rows if r["kind"] == "file" and r["class"] == "a")
    with open(os.path.join(SRC, "s2x_data.rc"), "w", encoding="ascii", newline="\n") as f:
        for t in emb:
            f.write('%s RCDATA "..\\\\data\\\\%s"\n' % (rc_name(t), t))
    for t in emb:
        print(t, rc_name(t))


def main():
    if sys.argv[1:] not in ([], ["--rc"]):
        raise SystemExit("usage: gen_x0_data.py [--rc]")
    write_rc()


if __name__ == "__main__":
    main()
