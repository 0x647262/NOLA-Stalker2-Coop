import argparse
import os
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.normpath(os.path.join(ROOT, ".."))
SRC = os.path.join(PORT, "modwork", "s2coop", "tools", "s2fake", "mc_tags.tsv")
OUT = os.path.join(PORT, "data", "mc_tags.tsv")
COLS = (
    ("module", "s"),
    ("from", "s"),
    ("scope", "s"),
    ("relay", "i"),
    ("rule", "s"),
    ("lane", "i"),
)
SCOPES = ("peer", "host", "personal")


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="mc_tags.tsv (s2fake tag table) -> data/mc_tags.tsv in D1 form (k1 tag, k2 column)"
    )
    ap.add_argument("--src", default=SRC)
    ap.add_argument("--out", default=OUT)
    ap.add_argument(
        "--check",
        action="store_true",
        help="Verify --out matches generated content without writing",
    )
    a = ap.parse_args(argv)
    with open(a.src, encoding="utf-8") as f:
        lines = f.read().splitlines()
    head = lines[0].split("\t")
    if head[:7] != ["tag", "module", "from", "scope", "relay", "rule", "lane"]:
        raise SystemExit("unexpected header: %r" % head)
    out = ["k1\tk2\tt\tv"]
    seen = set()
    for n, ln in enumerate(lines[1:], 2):
        if not ln.strip():
            continue
        f = ln.split("\t")
        while len(f) < 7:
            f.append("")
        tag = f[0]
        if not tag or tag in seen:
            raise SystemExit("line %d: empty or repeated tag %r" % (n, tag))
        if f[3] not in SCOPES:
            raise SystemExit("line %d: scope %r not in %s" % (n, f[3], SCOPES))
        if f[4] not in ("0", "1"):
            raise SystemExit("line %d: relay %r is not 0/1" % (n, f[4]))
        if f[6] not in ("0", "1", "2"):
            raise SystemExit("line %d: lane %r is not 0/1/2" % (n, f[6]))
        seen.add(tag)
        for (col, t), v in zip(COLS, f[1:7]):
            if "\t" in v:
                raise SystemExit("line %d: tab in %s" % (n, col))
            out.append("s%s\ts%s\t%s\t%s" % (tag, col, t, v))
    rendered = ("\n".join(out) + "\n").encode("utf-8")
    if a.check:
        try:
            with open(a.out, "rb") as f:
                cur = f.read()
        except OSError as exc:
            print("FAIL: cannot read %s: %s" % (a.out, exc), file=sys.stderr)
            return 1
        if cur != rendered:
            print(
                "FAIL: %s differs from %s (%d vs %d bytes)"
                % (a.out, a.src, len(cur), len(rendered)),
                file=sys.stderr,
            )
            return 1
        print(
            "OK: %s matches %s (%d tags, %d bytes)"
            % (a.out, a.src, len(seen), len(rendered))
        )
        return 0
    with open(a.out, "wb") as f:
        f.write(rendered)
    relay = sorted(t for t in seen if any(l == "s%s\tsrelay\ti\t1" % t for l in out))
    print("%s: %d tags, relay=1: %s" % (a.out, len(seen), ",".join(relay)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
