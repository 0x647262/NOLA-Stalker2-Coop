import argparse
import os
import re
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)
import s2cfg

ROOT = os.path.dirname(TOOLS_DIR)
TSV = os.path.join(ROOT, "data", "s2u_triggers.tsv")
GD = s2cfg.default_gamedata()
SUFFIX = "_CondDist"
PLAYER = s2cfg.PLAYER_GUID

top = re.compile(r"^(\S+)\s*:\s*struct\.begin")
kv = re.compile(r"^\s*(\w+)\s*=\s*(.*?)\s*$")


def scan(paths):
    out = {}
    for path in paths:
        cur, p, ntype, ncond, dist = None, {}, "", 0, 0

        def flush():
            if cur and ntype == "Condition" and ncond == 1 and dist == 1:
                try:
                    if (
                        p.get("TargetCharacter") == PLAYER
                        and p.get("ConditionComparance") in ("Less", "LessOrEqual")
                        and p.get("ConditionCheckType", "And") == "And"
                    ):
                        if (
                            float(p["X"]) == 0
                            and float(p["Y"]) == 0
                            and float(p["Z"]) == 0
                        ):
                            raise ValueError
                        out[cur] = (
                            p["QuestSID"],
                            float(p["X"]),
                            float(p["Y"]),
                            float(p["Z"]),
                            float(p["NumericValue"]),
                        )
                except (KeyError, ValueError):
                    pass

        with open(path, encoding="utf-8-sig", errors="replace") as h:
            for ln in h:
                m = top.match(ln)
                if m:
                    flush()
                    cur, p, ntype, ncond, dist = m.group(1), {}, "", 0, 0
                    continue
                m = kv.match(ln)
                if not m or not cur:
                    continue
                k, v = m.group(1), m.group(2)
                v = s2cfg.strip_comment(v) if "//" in v else v
                if not v:
                    continue
                if k == "NodeType":
                    ntype = v.split("::")[-1]
                elif k == "ConditionType":
                    ncond += 1
                    dist += v.endswith("::DistanceToPoint")
                elif k == "ConditionComparance" or k == "ConditionCheckType":
                    p[k] = v.split("::")[-1]
                elif k in (
                    "TargetCharacter",
                    "QuestSID",
                    "NumericValue",
                    "X",
                    "Y",
                    "Z",
                ):
                    p.setdefault(k, v)
        flush()
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Append _CondDist rows from QuestNodePrototypes to s2u_triggers.tsv"
    )
    ap.add_argument("pos_qn", nargs="?", default=None)
    ap.add_argument("--gamedata", "--cfg", dest="gamedata", default=GD)
    ap.add_argument("--in", dest="inp", default=TSV)
    ap.add_argument("--out", default=None)
    a = ap.parse_args(argv)
    gd = s2cfg.normalize_gamedata(a.gamedata)
    paths = s2cfg.quest_paths(gd, a.pos_qn)
    if not paths:
        sys.exit("no QuestNodePrototypes found under " + (a.pos_qn or gd))
    out_path = a.out or a.inp
    nodes = scan(paths)
    with open(a.inp, encoding="utf-8", newline="") as h:
        rows = [
            ln
            for ln in h.read().splitlines()
            if ln.split("\t")[0].endswith(SUFFIX) is False
        ]
    for sid in sorted(nodes):
        q, x, y, z, r = nodes[sid]
        rows.append(
            "\t".join(
                [
                    sid + SUFFIX,
                    q,
                    f"{x:.1f}",
                    f"{y:.1f}",
                    f"{z:.1f}",
                    "0.0",
                    f"{r:.1f}",
                    f"{r:.1f}",
                    f"{r:.1f}",
                    "Dist",
                ]
            )
        )
    s2cfg.write_or_check(out_path, "\n".join(rows) + "\n", False)
    print(f"gen_qdist: {len(nodes)} {SUFFIX} rows ({len(rows)} total) -> {out_path}")


if __name__ == "__main__":
    main()
