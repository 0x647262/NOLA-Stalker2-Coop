import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
import contextlib

import s2cfg

PORT = os.path.normpath(os.path.join(ROOT, ".."))
CFG = s2cfg.default_gamedata()
OUT = os.path.join(PORT, "data", "nat_classes.tsv")
ABIL_NAME = "nat_abilities.tsv"
MONT = os.path.join(PORT, "tests", "nat", "mab_montages.tsv")
ANY_MONT = re.compile(r"AnimMontage'(/[A-Za-z0-9_-]+/[^']*)'")
ANY_BP = re.compile(r"Blueprint'(/[A-Za-z0-9_-]+/[^']*)'")
TOP = re.compile(r"^(\S+)\s*:\s*struct\.begin(?:\s*\{([^}]*)\})?")
OPEN = re.compile(r"^\s*(\S+)\s*:\s*struct\.begin")
END = re.compile(r"^\s*struct\.end")
KV = re.compile(r"^\s*([A-Za-z0-9_]+)\s*=\s*(.*?)\s*(?://.*)?$")
KINDS = ("human", "human_phantom", "mutant", "mutant_phantom")
SPEEDS = (("WalkSpeed", "walk"), ("RunSpeed", "run"), ("SprintSpeed", "sprint"))
INVIS = (("ToInvisibleSeconds", "invis"), ("ToVisibleSeconds", "tovis"))


def cfg_files(base):
    return s2cfg.cfg_sources(base, "ObjPrototypes")


def kind_of(bp):
    p = bp.lower()
    if "/characters/player/" in p:
        return "player"
    if "/monster/" in p and "/phantoms/" in p:
        return "mutant_phantom"
    if "/monster/" in p:
        return "mutant"
    if "/npc/" in p:
        # A psy illusion shaped like a stalker (BP_AI_PsyPhantomHuman): human
        # looks, but a short-lived puppet of its summoner like a mutant phantom.
        return "human_phantom" if "phantom" in p.rsplit("/", 1)[-1] else "human"
    return "other"


def infer_kind(bp, s=None, cache=None):
    k = kind_of(bp)
    if k != "other":
        return k
    if s is not None and cache is not None:
        cur = parent(s, cache)
        seen = set()
        while cur is not None and id(cur) not in seen:
            seen.add(id(cur))
            abp = cur.get("bp")
            if abp:
                ak = kind_of(abp)
                if ak in KINDS:
                    return ak
                if ak == "player":
                    return "player"
            cur = parent(cur, cache)
    stem = bp.rsplit(".", 1)[-1].lower()
    if stem.startswith("bp_ai_") and "/player/" not in bp.lower():
        if "phantom" in stem:
            return "human_phantom" if "human" in stem else "mutant_phantom"
        if "human" in stem:
            return "human"
        return "mutant"
    return "other"


def refs(attr):
    d = {}
    for part in (attr or "").split(";"):
        if "=" in part:
            k, v = part.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def parse(path, cache):
    path = os.path.normcase(os.path.normpath(path))
    if path in cache:
        return cache[path]
    structs = {}
    order = []
    cache[path] = (structs, order)
    if not os.path.isfile(path):
        return cache[path]
    with open(path, encoding="utf-8-sig", errors="replace") as f:
        lines = f.read().splitlines()
    cur = None
    stack = []
    for ln in lines:
        if cur is None:
            m = TOP.match(ln)
            if m:
                r = refs(m.group(2))
                cur = {
                    "name": m.group(1),
                    "sid": None,
                    "bp": None,
                    "hp": None,
                    "walk": None,
                    "run": None,
                    "sprint": None,
                    "invis": None,
                    "tovis": None,
                    "refurl": r.get("refurl"),
                    "refkey": r.get("refkey"),
                    "file": path,
                    "bpall": [],
                }
                stack = []
            continue
        if END.match(ln):
            if not stack:
                structs.setdefault(cur["name"], cur)
                order.append(cur)
                cur = None
            else:
                stack.pop()
            continue
        m = OPEN.match(ln)
        if m:
            if (
                not stack
                and m.group(1) == "InvisibilityFeatureData"
                and cur["invis"] is None
            ):
                cur["invis"] = 1.0
            stack.append(m.group(1))
            continue
        for b in ANY_BP.finditer(ln):
            cur["bpall"].append(b.group(1))
        m = KV.match(ln)
        if not m:
            continue
        k, v = m.group(1), m.group(2)
        if not stack and k == "SID":
            cur["sid"] = v
        elif not stack and k == "Blueprint":
            b = ANY_BP.search(v)
            if b:
                cur["bp"] = b.group(1)
        elif stack == ["VitalParams"] and k == "MaxHP":
            with contextlib.suppress(ValueError):
                cur["hp"] = float(v.rstrip("fF"))
        elif stack == ["MovementParams"] and k in dict(SPEEDS):
            with contextlib.suppress(ValueError):
                cur[dict(SPEEDS)[k]] = float(v.rstrip("fF"))
        elif stack == ["InvisibilityFeatureData"] and k in dict(INVIS):
            with contextlib.suppress(ValueError):
                cur[dict(INVIS)[k]] = max(0.001, float(v.rstrip("fF")))
    return cache[path]


def parent(s, cache):
    key = s.get("refkey")
    if not key:
        return None
    url = s.get("refurl")
    f = os.path.join(os.path.dirname(s["file"]), url) if url else s["file"]
    structs, order = parse(f, cache)
    m = re.fullmatch(r"\[(\d+)\]", key)
    p = (
        order[int(m.group(1))]
        if m and int(m.group(1)) < len(order)
        else structs.get(key)
    )
    return p if p is not s else None


def resolved(s, field, cache):
    seen = set()
    while s is not None and id(s) not in seen:
        seen.add(id(s))
        if s.get(field) is not None:
            return s[field]
        s = parent(s, cache)
    return None


# --- nat_abilities.tsv: ability cast -> player effects, and summon templates ---
#
# Header "k1 k2 k3 t v". Two row families:
#   s<montage> s<ability> stype s <AbilityType without "EAbility::">
#   s<montage> s<ability> sfx   s <effect sids, comma separated, "empty" dropped>
#   s<montage> s<ability> sft   s <EEffectType of each effect, same order>
#   s<montage> s<ability> sfc   s <Chance of each effect, same order; only when one is < 1>
#   s<montage> s<ability> sdmax f <cm>      (DistanceRange.Y, else EffectsRadius; a roar that
#                                            cannot see through occluders is also capped by its
#                                            EnemyVisibilityParams.DistanceRange.Y)
#   s<montage> s<ability> scd   f <s>       (TriggeredCooldowns.Duration of the ability's own tag)
#   s<montage> s<ability> slos  i 1         (a line of sight to the player is part of the cast:
#                                            every PSYStrike, and a roar with
#                                            EnemyVisibilityParams.CanSeeThroughOcluders = false)
# An effect with Chance <= 0 never applies in the game and is dropped; a Chance above 1 is 1.
#   ssummon    s<template> sab  s <summon ability sids, comma separated>
# A montage can belong to several abilities (Faust's psy strike montage is shared
# by three abilities with different effects), so the montage rows are one per
# (montage, ability) pair and the reader decides what a shared montage implies.
#
# Summon template rule. A template is a PrototypeSID listed in some ability's
# SummonParams.SummonObjects. It is kept only when no ordinary spawn source
# (SpawnActorPrototypes, ALifePrototypes, LairPrototypes, QuestNodePrototypes)
# mentions the sid: FaustSummon, PseudoDogCombatSummon, PseudoDogRetreatSummon and
# Bayun_Collar_Clone are spawned by their ability alone, while the deer summon
# lists Blinddog, Boar and Tushkan, which are real species placed by the A-Life
# and lairs, so they are dropped. The decision comes from the data, not a list.
SPAWN_SOURCES = (
    "SpawnActorPrototypes",
    "ALifePrototypes",
    "LairPrototypes",
    "QuestNodePrototypes",
)
# "empty" (and a blank) is the cfg's no-effect sentinel: there is no such
# prototype, so it is dropped before the EffectPrototypes check and never emitted.
NO_EFFECT = ("", "empty")
# Effect sids the vanilla data itself lists but never defines (Controller_ClawAttack
# names MediumWeaponStagger, which EffectPrototypes lacks). They are dropped quietly
# while they really are undefined. Any other effect sid missing from EffectPrototypes
# fails a strict run (the vanilla tree: --check or --strict) and is warned about and
# dropped otherwise (a merged mod tree, where a dangling reference must not stop a sync).
DANGLING_EFFECTS = frozenset(("MediumWeaponStagger",))
ABIL_PFX = "EAbility::"
FIRST_RE = re.compile(r"^\[(\d+)\]$")


def ability_nodes(gd):
    """Ability prototypes by top key; positional refkeys ([N]) resolve to the Nth struct of the target file."""
    parsed = {}
    for p in s2cfg.cfg_sources(gd, "AbilityPrototypes"):
        order, nodes = [], {}
        for key, attrs, lines in s2cfg.iter_top_blocks([p], warn=False):
            d = s2cfg.parse_block(lines, attrs)
            d["__key__"] = key
            nodes[key] = d
            order.append(key)
        parsed[os.path.normcase(os.path.normpath(p))] = (p, order, nodes)
    merged = {}
    for p, _order, nodes in parsed.values():
        for key, d in nodes.items():
            at = d.get("__attrs__") or {}
            rk = at.get("refkey")
            m = FIRST_RE.match(rk) if rk else None
            if m:
                # refurl is relative to a notional AbilityPrototypes/ folder, so a
                # reference to the file's own name means the file itself.
                url = at.get("refurl")
                own = (
                    not url
                    or os.path.basename(url).lower() == os.path.basename(p).lower()
                )
                tgt = os.path.normcase(
                    os.path.normpath(
                        p if own else os.path.join(os.path.dirname(p), url)
                    )
                )
                if tgt in parsed and int(m.group(1)) < len(parsed[tgt][1]):
                    at["refkey"] = parsed[tgt][1][int(m.group(1))]
            merged[key] = d
    return merged


def effect_types(gd):
    """{effect sid: EEffectType name} from EffectPrototypes (refkey chain resolved)."""
    nodes = s2cfg.load_cfg(s2cfg.cfg_sources(gd, "EffectPrototypes"), key_by_sid=True)
    out = {}
    for key in nodes:
        t = s2cfg.resolve_merged(nodes, key).get("Type")
        out[key] = t.split("::", 1)[-1] if isinstance(t, str) and t else "None"
    return out


def num(v):
    try:
        return float(str(v).rstrip("fF"))
    except (TypeError, ValueError):
        return None


def spawn_source_hits(gd, names):
    """Subset of names that any ordinary spawn source mentions as a whole word."""
    if not names:
        return set()
    rx = re.compile(
        r"(?<![A-Za-z0-9_])("
        + "|".join(map(re.escape, sorted(names)))
        + r")(?![A-Za-z0-9_])"
    )
    hit = set()
    for grp in SPAWN_SOURCES:
        for p in s2cfg.cfg_sources(gd, grp):
            with open(p, encoding="utf-8-sig", errors="replace") as f:
                for ln in f:
                    hit.update(rx.findall(ln))
    return hit


def ability_table(gd, strict=False):
    """(rendered nat_abilities.tsv, montage_pairs, templates) for a GameData tree."""
    nodes = ability_nodes(gd)
    pairs = {}
    templates = {}
    for key in nodes:
        m = s2cfg.resolve_merged(nodes, key)
        sid = m.get("SID") if isinstance(m.get("SID"), str) and m.get("SID") else key
        typ = m.get("AbilityType")
        typ = (
            typ[len(ABIL_PFX) :]
            if isinstance(typ, str) and typ.startswith(ABIL_PFX)
            else typ
        )
        sp = m.get("SummonParams")
        if isinstance(sp, dict):
            for o in s2cfg.list_values(sp.get("SummonObjects")):
                t = o.get("PrototypeSID") if isinstance(o, dict) else None
                if isinstance(t, str) and t.lower() not in NO_EFFECT:
                    templates.setdefault(t, set()).add(sid)
        monts = []
        for v in s2cfg.list_values(m.get("Montages")):
            mm = ANY_MONT.search(v) if isinstance(v, str) else None
            if mm and mm.group(1) not in monts:
                monts.append(mm.group(1))
        if not monts or not isinstance(typ, str) or not typ:
            continue
        fx = []
        for e in s2cfg.list_values(m.get("Effects")):
            ch = num(e.get("Chance")) if isinstance(e, dict) else None
            e = e.get("EffectPrototypeSID") if isinstance(e, dict) else e
            if not isinstance(e, str) or e.lower() in NO_EFFECT:
                continue
            ch = 1.0 if ch is None else min(ch, 1.0)
            if ch <= 0 or any(e == x for x, _ in fx):
                continue
            fx.append((e, ch))
        dmax = None
        dr = m.get("DistanceRange")
        for raw in (
            dr.get("Y") if isinstance(dr, dict) else None,
            m.get("EffectsRadius"),
        ):
            dmax = num(raw)
            if dmax is not None:
                break
        vis = m.get("EnemyVisibilityParams")
        occluded = (
            isinstance(vis, dict)
            and str(vis.get("CanSeeThroughOcluders")).lower() == "false"
        )
        los = typ == "PSYStrike" or occluded
        if occluded and isinstance(vis.get("DistanceRange"), dict):
            vy = num(vis["DistanceRange"].get("Y"))
            if vy is not None and vy > 0:
                dmax = vy if dmax is None else min(dmax, vy)
        cd = None
        tag = m.get("CooldownTag")
        for c in s2cfg.list_values(m.get("TriggeredCooldowns")):
            if isinstance(c, dict) and c.get("CooldownTag") == tag:
                cd = num(c.get("Duration"))
                break
        for mp in monts:
            pairs[(mp, sid)] = (typ, fx, dmax, cd, los)
    want = {e for _, fx, *_ in pairs.values() for e, _ in fx}
    etypes = {}
    if want:
        if s2cfg.cfg_sources(gd, "EffectPrototypes"):
            etypes = effect_types(gd)
        missing = sorted(want - set(etypes))
        real = [e for e in missing if e not in DANGLING_EFFECTS]
        if real and strict:
            raise SystemExit(
                "ability effects missing from EffectPrototypes: " + ", ".join(real)
            )
        if real:
            print(
                "WARN gen_nat_classes: dropping ability effects missing from "
                "EffectPrototypes: " + ", ".join(real),
                file=sys.stderr,
            )
        for k, v in list(pairs.items()):
            pairs[k] = (v[0], [x for x in v[1] if x[0] in etypes], *v[2:])
    ordinary = spawn_source_hits(gd, set(templates))
    summons = {t: sorted(a) for t, a in templates.items() if t not in ordinary}
    lines = ["k1\tk2\tk3\tt\tv"]
    for (mp, sid), (typ, fx, dmax, cd, los) in sorted(pairs.items()):
        lines.append(f"s{mp}\ts{sid}\tstype\ts\t{typ}")
        if fx:
            lines.append(f"s{mp}\ts{sid}\tsfx\ts\t{','.join(e for e, _ in fx)}")
            lines.append(f"s{mp}\ts{sid}\tsft\ts\t{','.join(etypes[e] for e, _ in fx)}")
            if any(c < 1 for _, c in fx):
                lines.append(
                    f"s{mp}\ts{sid}\tsfc\ts\t{','.join(f'{c:g}' for _, c in fx)}"
                )
        if dmax is not None:
            lines.append(f"s{mp}\ts{sid}\tsdmax\tf\t{dmax:g}")
        if cd is not None and cd > 0:
            lines.append(f"s{mp}\ts{sid}\tscd\tf\t{cd:g}")
        if los:
            lines.append(f"s{mp}\ts{sid}\tslos\ti\t1")
    for t, abs_ in sorted(summons.items()):
        lines.append(f"ssummon\ts{t}\tsab\ts\t{','.join(abs_)}")
    return "\n".join(lines) + "\n", pairs, summons


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--cfg", "--gamedata", dest="cfg", default=CFG)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--mont", default=MONT)
    ap.add_argument(
        "--abil-out",
        default=None,
        help="nat_abilities.tsv path (default: next to --out)",
    )
    ap.add_argument(
        "--check",
        action="store_true",
        help="Verify --out matches generated content without writing (implies --strict)",
    )
    ap.add_argument(
        "--strict",
        action="store_true",
        help="Fail on an ability effect missing from EffectPrototypes (vanilla tree); "
        "without it such effects are warned about and dropped (merged mod trees)",
    )
    ap.add_argument(
        "--no-mont",
        action="store_true",
        help="Skip generating ability montage dump (used by modpack refreshes)",
    )
    a = ap.parse_args(argv)
    gd = s2cfg.normalize_gamedata(a.cfg)
    cache = {}
    cls = {}
    obj_files = cfg_files(gd)
    for p in obj_files:
        _, order = parse(p, cache)
        for s in order:
            for bp in s["bpall"]:
                k = infer_kind(bp, s if bp == s.get("bp") else None, cache)
                if k in KINDS:
                    cls.setdefault(bp, {"own": [], "inh": [], "kind": k})
    par = set()
    for p in obj_files:
        _, order = parse(p, cache)
        for s in order:
            q = parent(s, cache)
            if q is not None:
                par.add(id(q))
    for p in obj_files:
        _, order = parse(p, cache)
        for s in order:
            sid = s.get("sid") or s["name"]
            if sid.startswith("["):
                continue
            bp = resolved(s, "bp", cache)
            if bp not in cls:
                continue
            hp = resolved(s, "hp", cache)
            sp = tuple(resolved(s, f, cache) for _, f in SPEEDS)
            iv = tuple(resolved(s, f, cache) for _, f in INVIS)
            cls[bp]["own" if s.get("bp") else "inh"].append(
                (sid, hp, id(s) not in par, sp, iv)
            )
    rows = []
    for bp, v in cls.items():
        name = bp.rsplit(".", 1)[-1] + "_C"
        all_ = v["own"] + v["inh"]
        stem = name[len("BP_AI_") : -2].lower() if name.startswith("BP_AI_") else ""
        pick = [e for e in all_ if e[0].lower() == stem] or v["own"] or all_
        sid = pick[0][0] if pick else ""
        hps = [e[1] for e in all_ if e[1] is not None]
        sp = pick[0][3] if pick else (None, None, None)
        iv = pick[0][4] if pick else (None, None)
        rows.append((name, v["kind"], sid, max(hps) if hps else 0.0, len(all_), sp, iv))
    order = {k: i for i, k in enumerate(KINDS)}
    rows.sort(key=lambda r: (order[r[1]], r[0]))
    lines = ["k1\tk2\tt\tv"]
    for name, kind, sid, hp, _n, sp, iv in rows:
        lines.append(f"s{name}\tskind\ts\t{kind}")
        if sid:
            lines.append(f"s{name}\tssid\ts\t{sid}")
        lines.append(f"s{name}\tshpmax\tf\t{hp:g}")
        for (_, fld), v in zip(SPEEDS, sp, strict=False):
            if v is not None:
                lines.append(f"s{name}\ts{fld}\tf\t{v:g}")
        if iv[0] is not None:
            for (_, fld), v in zip(INVIS, iv, strict=False):
                if v is not None:
                    lines.append(f"s{name}\ts{fld}\tf\t{v:g}")
    rendered = "\n".join(lines) + "\n"
    abil_out = a.abil_out or os.path.join(
        os.path.dirname(os.path.abspath(a.out)), ABIL_NAME
    )
    abil_txt, abil_pairs, abil_sum = ability_table(gd, a.strict or a.check)
    bad = s2cfg.write_or_check(a.out, rendered, a.check)
    bad += s2cfg.write_or_check(abil_out, abil_txt, a.check)
    if bad:
        return 1
    if not a.check:
        print(
            f"abilities montage_pairs={len(abil_pairs)} summon_templates={len(abil_sum)} out={abil_out}"
        )
        for name, kind, sid, hp, n, sp, iv in rows:
            inv = f" invis={iv[0]:g}/{iv[1] or 0:g}" if iv[0] is not None else ""
            print(
                "{:<34} {:<15} {:<40} hpmax={:<7g} sids={} {}{}".format(
                    name,
                    kind,
                    sid or "-",
                    hp,
                    n,
                    "/".join("-" if v is None else f"{v:g}" for v in sp),
                    inv,
                )
            )
        print(f"classes={len(rows)} out={a.out}")
    if not a.no_mont and not a.check:
        mont = set()
        for p in s2cfg.cfg_sources(gd, "AbilityPrototypes"):
            src_name = os.path.basename(p)[:-4]
            with open(p, encoding="utf-8-sig", errors="replace") as g:
                for ln in g:
                    for m in ANY_MONT.finditer(ln):
                        mont.add((src_name, m.group(1)))
        if os.path.dirname(os.path.abspath(a.mont)):
            os.makedirs(os.path.dirname(os.path.abspath(a.mont)), exist_ok=True)
        with open(a.mont, "w", encoding="utf-8", newline="\n") as f:
            f.write("file\tmontage\n")
            for fn, p in sorted(mont):
                f.write(f"{fn}\t{p}\n")
        print(
            f"ability_montages={len(mont)} files={len({m[0] for m in mont})} out={a.mont}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
