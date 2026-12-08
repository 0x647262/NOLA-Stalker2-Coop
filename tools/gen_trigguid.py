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
SUFFIX = "_CondTrigger"

top = re.compile(r"^(\S+)\s*:\s*struct\.begin")
end = re.compile(r"^struct\.end\b")
key = re.compile(r"^\s*TriggerQuestGuid\s*=\s*([0-9A-Fa-f]{32})\s*$")
qsid = re.compile(r"^\s*QuestSID\s*=\s*(\S+)\s*$")
ctype = re.compile(r"^\s*ConditionType\s*=\s*EQuestConditionType::Trigger\s*$")
ctrig = re.compile(r"^\s*Trigger\s*=\s*([0-9A-Fa-f]{32})\s*$")
hexname = re.compile(r"^[0-9A-Fa-f]{32}\.cfg$")
prop = re.compile(r"^\s*(\w+)\s*=\s*(\S+)\s*$")


def resolve_sources(spec, gd, rel):
    if spec:
        if os.path.isfile(spec):
            return [spec]
        paths = s2cfg.cfg_sources(spec, rel)
        if paths:
            return paths
        if os.path.isdir(spec):
            out = []
            for dp, _, fs in os.walk(spec):
                for f in sorted(fs):
                    if f.lower().endswith(".cfg"):
                        out.append(os.path.join(dp, f))
            return out
    return s2cfg.cfg_sources(gd, rel)


def scan(qn_paths):
    out, cond = {}, {}
    for p in qn_paths:
        fn = os.path.basename(p)
        cur, quest, armed = None, "", False
        with open(p, encoding="utf-8-sig", errors="replace") as h:
            for ln in h:
                m = top.match(ln)
                if m:
                    cur, quest, armed = m.group(1), "", False
                    continue
                m = qsid.match(ln)
                if m and cur and not quest:
                    quest = m.group(1)
                    continue
                m = key.match(ln)
                if m and cur and cur not in out:
                    g = m.group(1).upper()
                    if g.strip("0"):
                        out[cur] = g
                    continue
                if ctype.match(ln):
                    armed = True
                    continue
                m = ctrig.match(ln)
                if m and armed:
                    armed = False
                    g = m.group(1).upper()
                    if cur and g.strip("0") and g not in cond:
                        cond[g] = (cur, quest or os.path.splitext(fn)[0])
    return out, cond


def geometry_from_props(p):
    if p.get("SpawnType") != "ESpawnType::Trigger":
        return None
    try:
        v = [float(p[k]) for k in ("PositionX", "PositionY", "PositionZ", "RotatorAngleYaw", "ScaleX", "ScaleY", "ScaleZ")]
    except (KeyError, ValueError):
        return None
    shape = p.get("TriggerShape", "ETriggerShape::Box").split("::")[-1]
    return v, shape


def load_geometries(sp_paths, wanted):
    geoms = {}
    for path in sp_paths:
        fn = os.path.basename(path)
        if hexname.match(fn):
            g = fn[:32].upper()
            if g not in wanted or g in geoms:
                continue
            p = {}
            with open(path, encoding="utf-8-sig", errors="replace") as h:
                for ln in h:
                    m = prop.match(ln)
                    if m and m.group(1) not in p:
                        p[m.group(1)] = m.group(2)
            gm = geometry_from_props(p)
            if gm:
                geoms[g] = gm
        else:
            cur = None
            p = None
            with open(path, encoding="utf-8-sig", errors="replace") as h:
                for ln in h:
                    if cur is None:
                        m = top.match(ln)
                        if m:
                            k = m.group(1).upper()
                            if k in wanted and k not in geoms:
                                cur = k
                                p = {}
                        continue
                    if end.match(ln):
                        gm = geometry_from_props(p)
                        if gm:
                            geoms[cur] = gm
                        cur = None
                        p = None
                        continue
                    m = prop.match(ln)
                    if m and m.group(1) not in p:
                        p[m.group(1)] = m.group(2)
            if cur is not None and p:
                gm = geometry_from_props(p)
                if gm:
                    geoms[cur] = gm
    return geoms


def num(x):
    return f"{x:.1f}"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Annotate TriggerQuestGuid and append _CondTrigger rows to s2u_triggers.tsv")
    ap.add_argument("pos_qn", nargs="?", default=None)
    ap.add_argument("pos_sp", nargs="?", default=None)
    ap.add_argument("--gamedata", "--cfg", dest="gamedata", default=GD)
    ap.add_argument("--in", dest="inp", default=TSV)
    ap.add_argument("--out", default=None)
    a = ap.parse_args(argv)
    gd = s2cfg.normalize_gamedata(a.gamedata)
    qn_paths = resolve_sources(a.pos_qn, gd, "QuestNodePrototypes")
    sp_paths = resolve_sources(a.pos_sp, gd, "SpawnActorPrototypes")
    if not qn_paths:
        sys.exit("no QuestNodePrototypes found under " + (a.pos_qn or gd))
    if not sp_paths:
        sys.exit("no SpawnActorPrototypes found under " + (a.pos_sp or gd))
    out_path = a.out or a.inp
    g, cond = scan(qn_paths)
    with open(a.inp, encoding="utf-8", newline="") as h:
        rows = h.read().splitlines()
    res, hit = [], 0
    for ln in rows:
        c = ln.split("\t")
        if len(c) < 5:
            res.append(ln)
            continue
        if SUFFIX in c[0]:
            continue
        c = c[:10]
        while len(c) < 10:
            c.append({5: "0.0", 6: "100", 7: "100", 8: "100", 9: "Box"}.get(len(c), ""))
        v = g.get(c[0], "-")
        hit += v != "-"
        res.append("\t".join(c + [v]))
    base = len(res)
    geoms = load_geometries(sp_paths, set(cond))
    miss = 0
    used = {}
    for guid in sorted(cond, key=lambda k: (cond[k][1], cond[k][0], k)):
        node, quest = cond[guid]
        gm = geoms.get(guid)
        if not gm:
            miss += 1
            continue
        v, shape = gm
        used[node] = used.get(node, 0) + 1
        name = node + SUFFIX + ("" if used[node] == 1 else f"_{used[node]}")
        res.append("\t".join([name, quest, num(v[0]), num(v[1]), num(v[2]), num(v[3]), num(v[4]), num(v[5]), num(v[6]), shape, guid]))
    if os.path.dirname(os.path.abspath(out_path)):
        os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as h:
        h.write("\n".join(res) + "\n")
    print(f"gen_trigguid: {len(res)} rows, {hit} with TriggerQuestGuid, {len(g)} guid nodes; {len(res) - base} {SUFFIX} rows added, {miss} cond guids without trigger geometry -> {out_path}")


if __name__ == "__main__":
    main()
