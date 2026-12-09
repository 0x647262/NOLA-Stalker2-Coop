import argparse
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl\ModWork\offline\b87qitem\qitems_report.tsv"
OUT = os.path.join(ROOT, "data", "s2u_qshare.tsv")
NEED = {"OnPlayerGetItemEvent", "Condition", "If", "ItemRemove"}


def resolve_src(pos_src, opt_src, gamedata):
    cand = opt_src or pos_src
    if cand:
        return cand
    env_rep = os.environ.get("NOLA_QITEMS_REPORT")
    if env_rep:
        return env_rep
    gd = gamedata or os.environ.get("NOLA_GAMEDATA_DIR")
    if gd:
        if os.path.isfile(gd):
            return gd
        rep = os.path.join(gd, "qitems_report.tsv")
        if os.path.isfile(rep):
            return rep
        return rep
    return SRC


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Generate data/s2u_qshare.tsv from qitems_report.tsv"
    )
    ap.add_argument(
        "pos_src", nargs="?", default=None, help="Path to qitems_report.tsv"
    )
    ap.add_argument(
        "--src",
        default=None,
        help="Path to qitems_report.tsv (or set NOLA_QITEMS_REPORT)",
    )
    ap.add_argument(
        "--gamedata",
        default=None,
        help="Directory containing qitems_report.tsv (or set NOLA_GAMEDATA_DIR)",
    )
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args(argv)

    src = resolve_src(a.pos_src, a.src, a.gamedata)
    if not os.path.isfile(src):
        sys.exit(
            "qitems_report.tsv not found at %s "
            "(pass path as positional arg / --src / --gamedata, or set NOLA_QITEMS_REPORT / NOLA_GAMEDATA_DIR)"
            % src
        )
    rows = []
    with open(src, encoding="utf-8") as f:
        head = f.readline().rstrip("\n").split("\t")
        col = {n: i for i, n in enumerate(head)}
        for ln in f:
            p = ln.rstrip("\n").split("\t")
            if (
                len(p) < len(head)
                or p[col["isquest"]] != "1"
                or p[col["guarded"]] != "0"
            ):
                continue
            nb = set(x for x in p[col["needed_by"]].split(",") if x)
            if not nb & NEED:
                continue
            rows.append((p[col["sid"]], ",".join(sorted(nb))))
    rows.sort()
    out_dir = os.path.dirname(os.path.abspath(a.out))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("sid\tneeded_by\n")
        f.writelines("\t".join(r) + "\n" for r in rows)
    print("%s: %d rows" % (a.out, len(rows)))


if __name__ == "__main__":
    main()
