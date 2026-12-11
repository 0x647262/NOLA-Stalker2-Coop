import argparse
import concurrent.futures
import datetime
import fnmatch
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
RUNDIR = os.path.join(HERE, ".run")
SUITES = os.path.join(HERE, "suites.tsv")
BASELINE = os.path.join(HERE, "baseline.tsv")
PY = [sys.executable, "-I"]
SKIP_RC = 77
SKIP_RE = re.compile(r"^\s*SKIP\b[:\s]*(.*)$")
BUILD_FAILURES = {}
sys.path.insert(0, HERE)  # python -I drops the script directory from sys.path
import test_build

FAIL_RE = re.compile(r"^\s*(?:EXPECT )?(?:FAIL|FAILED|not ok)\b[:\s]*(.*)$")
FAIL_TAIL_RE = re.compile(r"^(\S+) (?:idempotence )?FAIL\b")
MISMATCH_RE = re.compile(r"^\s*([A-Za-z0-9_ ]*?MISMATCH\b.*)$")
SUMMARY_FAIL_RE = re.compile(
    r"^(?:\d+(?:/\d+)?\s*(?:\(|failed|failure|fail|FAIL)|\(\d+ fail|RESULT)"
)
PASS_RE = re.compile(r"^\s*(?:ok|OK|PASS)\s+(?!\d+(?:/\d+)?\s*(?:$|\())\S")
SUMMARY_COUNT_RES = (
    re.compile(r"\b(\d+)\s+pass(?:ed)?\b(?=\s*(?:,|$|\())", re.IGNORECASE),
    re.compile(r"\b(\d+)\s+ok\b(?=\s*(?:,|$|\())", re.IGNORECASE),
    re.compile(r"\b(\d+)\s+checks?\b(?=\s*(?:,|$|\())", re.IGNORECASE),
    re.compile(r"\bpass=(\d+)\b", re.IGNORECASE),
    re.compile(r"\bok=(\d+)\s+fail=\d+\b", re.IGNORECASE),
    re.compile(r"\bRan\s+(\d+)\s+tests?\b", re.IGNORECASE),
    re.compile(r"\bOK\s*\(\s*(\d+)", re.IGNORECASE),
    re.compile(r"\bPASS:\s*(\d+)\b", re.IGNORECASE),
    re.compile(r"\bPASS\s+(\d+)\s*/\s*\d+\b", re.IGNORECASE),
    re.compile(r"\b(\d+)\s*/\s*(\d+)\b[^\n]*\bpass(?:ed)?\b", re.IGNORECASE),
)
SUMMARY_BOOL_RES = (
    re.compile(r"\bALL PASS\b", re.IGNORECASE),
    re.compile(r"\bTEST OK\b", re.IGNORECASE),
    re.compile(r":\s*(?:all\s+)?ok\s*$", re.IGNORECASE),
)


def read_tsv(path):
    rows = []
    if not os.path.exists(path):
        return rows
    with open(path, encoding="utf-8") as f:
        for i, line in enumerate(f):
            line = line.rstrip("\r\n")
            if i == 0 or not line or line.startswith("#"):
                continue
            rows.append(line.split("\t"))
    return rows


def load_suites():
    out = []
    for r in read_tsv(SUITES):
        r += [""] * (6 - len(r))
        steps = [s.strip() for s in r[4].split(";;") if s.strip()]
        dirs = []
        for st in steps:
            toks = st.split()
            if len(toks) > 1:
                d = toks[1].replace("\\", "/").split("/")[0]
                if d not in dirs:
                    dirs.append(d)
        out.append(
            {
                "name": r[0],
                "group": r[1] or "par",
                "weight": int(r[2] or 0),
                "needs": [n for n in r[3].split(",") if n],
                "steps": steps,
                "globs": [g.strip() for g in r[5].split(";") if g.strip()],
                "dirs": dirs,
            }
        )
    return out


def git(*a):
    r = subprocess.run(
        ["git", "-C", REPO] + list(a),
        capture_output=True,
        text=True,
        stdin=subprocess.DEVNULL,
        check=False,
    )
    return r.stdout.strip() if r.returncode == 0 else ""


def parent_base():
    br = git("rev-parse", "--abbrev-ref", "HEAD")
    if br and br != "HEAD":
        made = [
            l
            for l in git(
                "reflog", "show", "--format=%gs", "refs/heads/" + br
            ).splitlines()
            if l.startswith("branch: Created from ")
        ]
        if made:
            src = made[-1][len("branch: Created from ") :].strip()
            if src != "HEAD" and git("rev-parse", "--verify", "-q", src + "^{commit}"):
                mb = git("merge-base", "HEAD", src)
                if mb:
                    return mb, src
    best = None
    for b in git(
        "for-each-ref", "--format=%(refname:short)", "refs/heads"
    ).splitlines():
        if b == br:
            continue
        if (
            subprocess.run(
                ["git", "-C", REPO, "merge-base", "--is-ancestor", "HEAD", b],
                capture_output=True,
                check=False,
            ).returncode
            == 0
        ):
            continue
        mb = git("merge-base", "HEAD", b)
        if not mb:
            continue
        n = int(git("rev-list", "--count", mb + "..HEAD") or 0)
        if best is None or n < best[0]:
            best = (n, mb, b)
    if best:
        return best[1], best[2]
    return git("rev-parse", "HEAD"), "HEAD"


def changed_files(base):
    names = set(git("diff", "--name-only", base).splitlines())
    names |= set(git("ls-files", "--others", "--exclude-standard").splitlines())
    return sorted(
        n.replace("\\", "/") for n in names if n and not n.startswith("tests/.run/")
    )


CODE_EXT = (".cpp", ".h", ".hpp", ".inc", ".rc", ".c")
TEST_EXT = (
    ".cpp",
    ".h",
    ".hpp",
    ".inc",
    ".rc",
    ".c",
    ".bat",
    ".py",
    ".ps1",
    ".tsv",
    ".txt",
    ".json",
)


def read_dir(root, exts):
    out = {}
    for dp, dn, fn in os.walk(root):
        dn[:] = [d for d in dn if d not in ("out", ".run", "__pycache__")]
        for f in fn:
            if f.lower().endswith(exts):
                p = os.path.join(dp, f)
                try:
                    with open(p, encoding="utf-8", errors="replace") as fh:
                        out[p] = fh.read()
                except OSError:
                    pass
    return out


TOKEN_RE = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.\-]*")


def tokens(text):
    return {t.rstrip(".") for t in TOKEN_RE.findall(text)}


def closure(names, src_toks):
    seen = set(names)
    todo = list(names)
    while todo:
        n = todo.pop()
        for p, t in src_toks.items():
            b = os.path.basename(p)
            if b not in seen and n in t:
                seen.add(b)
                todo.append(b)
    return seen


def select_changed(suites, files):
    pick = {}
    src_texts = None
    test_texts = {}
    build_deps = {s["name"]: build_inputs(s) for s in suites}

    def add(name, why):
        pick.setdefault(name, [])
        if why not in pick[name] and len(pick[name]) < 4:
            pick[name].append(why)

    for f in files:
        hit = False
        for s in suites:
            if f in build_deps[s["name"]]:
                add(s["name"], f)
                hit = True
        for s in suites:
            for g in s["globs"] + [f"tests/{d}/*" for d in s["dirs"]]:
                if fnmatch.fnmatchcase(f, g) or (
                    g.endswith("/*") and f.startswith(g[:-1])
                ):
                    add(s["name"], f)
                    hit = True
                    break
        top = f.split("/")[0]
        if top in ("src", "data", "tools", "assets"):
            if src_texts is None:
                src_texts = {
                    p: tokens(t)
                    for p, t in read_dir(os.path.join(REPO, "src"), CODE_EXT).items()
                }
            names = closure({os.path.basename(f)}, src_texts)
            for s in suites:
                for d in s["dirs"]:
                    if d not in test_texts:
                        acc = set()
                        for t in read_dir(os.path.join(HERE, d), TEST_EXT).values():
                            acc |= tokens(t)
                        test_texts[d] = acc
                if any(n in test_texts[d] for d in s["dirs"] for n in names):
                    add(s["name"], f + " (used by the tests)")
                    hit = True
        if not hit and not f.lower().endswith((".md", ".txt")):
            add("x0", f + " (no mapping)")
    return pick


def load_baseline():
    out = []
    for r in read_tsv(BASELINE):
        r += [""] * (4 - len(r))
        out.append({"suite": r[0], "case": r[1], "reason": r[2], "since": r[3]})
    return out


ENV_VAR_RE = re.compile(r"%([A-Za-z_][A-Za-z0-9_.-]*)%")


def expand_env(p):
    """Replace %NAME% with the environment value, keeping unset names verbatim.

    A verbatim placeholder is not a real path, so a suite that needs it is
    skipped instead of silently resolving to a drive-root-relative path.
    """

    def sub(m):
        v = os.environ.get(m.group(1))
        return v if v else m.group(0)

    return ENV_VAR_RE.sub(sub, p)


def expand(p):
    return expand_env(p.replace("{repo}", REPO).replace("{tests}", HERE))


def step_cmd(step):
    parts = expand(step).split(None, 1)
    kind, rest = parts[0], parts[1] if len(parts) > 1 else ""
    toks = rest.split()
    if kind == "exe":
        return [os.path.join(HERE, toks[0].replace("/", "\\"))] + toks[
            1:
        ], os.path.dirname(os.path.join(HERE, toks[0]))
    if kind == "py":
        return PY + [os.path.join(HERE, toks[0].replace("/", "\\"))] + toks[
            1:
        ], os.path.dirname(os.path.join(HERE, toks[0]))
    raise SystemExit("bad step " + step)


def summary_pass(line):
    best = 0
    for rx in SUMMARY_COUNT_RES:
        for m in rx.finditer(line):
            try:
                n = int(m.group(1))
            except (IndexError, TypeError, ValueError):
                continue
            best = max(best, n)
    if best:
        return best, False
    return 0, any(rx.search(line) for rx in SUMMARY_BOOL_RES)


def parse(text):
    fails, passes = [], 0
    best, bools = 0, 0
    for raw in text.splitlines():
        line = raw.rstrip()
        m = FAIL_RE.match(line)
        if m:
            tail = m.group(1).strip()
            if (
                not tail
                or SUMMARY_FAIL_RE.match(tail)
                or re.fullmatch(r"\d+/\d+", tail)
                or re.fullmatch(r"\(\d+ fail.*", tail)
            ):
                continue
            fails.append(re.sub(r"\s+", " ", tail)[:120])
            continue
        m = FAIL_TAIL_RE.match(line)
        if m:
            fails.append(re.sub(r"\s+", " ", line)[:120])
            continue
        m = MISMATCH_RE.match(line)
        if m:
            fails.append(re.sub(r"\s+", " ", m.group(1))[:120])
            continue
        if PASS_RE.match(line):
            passes += 1
            continue
        n, b = summary_pass(line)
        if n > best:
            best = n
        elif b:
            bools += 1
    return fails, max(passes, best) + bools


def parse_build(step):
    """'build NAME[:MODE] [--no-run] [--if-missing] [ARG...]' -> (name, no_run, if_missing, extra)."""
    name, *flags = step.split()[1:]
    return (
        name,
        "--no-run" in flags,
        "--if-missing" in flags,
        [t for t in flags if not t.startswith("--")],
    )


def build_inputs(suite):
    """Repo-relative files a suite's build steps read; bodies/run_all.py reads every bodies target."""
    names = [parse_build(st)[0] for st in suite["steps"] if st.startswith("build ")]
    if any("bodies/run_all.py" in st for st in suite["steps"]):
        names += [n for n in test_build.TARGETS if n.startswith("bodies/build_")]
    return {p for n in names for p in test_build.inputs(n)}


def configure_build_env(suites, opt, jobs):
    """Set the knobs test_build reads from os.environ before any target is planned."""
    if opt:
        os.environ["NOLA_TEST_OPT"] = "/O2"
    os.environ.setdefault("NOLA_TEST_OPT", "/Od")
    par_count = len([s for s in suites if s["group"] != "excl"])
    active = max(1, min(jobs, par_count if par_count else len(suites)))
    os.environ.setdefault("NOLA_CL_MP", f"/MP{max(1, (os.cpu_count() or 4) // active)}")


def prebuild_all(suites, jobs):
    """One ninja run for every build step; runs on the main thread before any suite."""
    specs = []
    for s in suites:
        for st in s["steps"]:
            if st.startswith("build "):
                name, _, if_missing, extra = parse_build(st)
                specs.append((name, if_missing, tuple(extra)))
    return test_build.prebuild_batch(specs, jobs=jobs) if specs else {}


def run_build(step):
    """Run one build step in-process; its output is captured, never written to the console."""
    name, no_run, if_missing, extra = parse_build(step)
    sink = []
    try:
        failure = BUILD_FAILURES.get(test_build.plan_key(name, if_missing, extra))
        if failure is not None:
            raise failure
        rc = test_build.run_target(name, no_run, if_missing, extra, sink)
    except test_build.Skip as e:
        sink.append(f"SKIP: {e}\n")
        rc = SKIP_RC
    except test_build.Fatal as e:
        sink.append(f"ERROR: {e}\n")
        rc = e.code
    return rc, "".join(sink)


def run_suite(s, timeout):
    t0 = time.time()
    res = {
        "name": s["name"],
        "fails": [],
        "passes": 0,
        "skipped": "",
        "secs": 0.0,
        "crash": "",
        "skipsteps": [],
        "ran": 0,
    }
    missing = [expand(n) for n in s["needs"] if not os.path.exists(expand(n))]
    if missing:
        res["skipped"] = "missing " + ", ".join(missing)
        return res
    log = []
    for step in s["steps"]:
        log.append(">>> " + step)
        if step.startswith("build "):
            rc, text = run_build(step)
        else:
            cmd, cwd = step_cmd(step)
            try:
                r = subprocess.run(
                    cmd,
                    cwd=cwd,
                    capture_output=True,
                    stdin=subprocess.DEVNULL,
                    timeout=timeout,
                    check=False,
                )
                text = (r.stdout + b"\n" + r.stderr).decode("utf-8", "replace")
                rc = r.returncode
            except subprocess.TimeoutExpired:
                text, rc = "", -999
                res["crash"] = f"timeout {timeout}s in step: {step}"
        log.append(text)
        if rc == SKIP_RC:
            why = [
                m.group(1).strip() for m in map(SKIP_RE.match, text.splitlines()) if m
            ]
            res["skipsteps"].append(
                "{} ({})".format(
                    step, why[-1] if why else "external dependency missing"
                )
            )
            continue
        res["ran"] += 1
        f, p = parse(text)
        res["fails"] += f
        res["passes"] += p
        if rc != 0 and not f and not res["crash"]:
            res["crash"] = f"exit {rc} in step: {step}"
        if rc == -999:
            break
    os.makedirs(RUNDIR, exist_ok=True)
    with open(
        os.path.join(RUNDIR, s["name"] + ".log"), "w", encoding="utf-8", newline="\n"
    ) as fh:
        fh.write("\n".join(log))
    res["secs"] = time.time() - t0
    return res


def covered(suite, case, baseline):
    for b in baseline:
        if b["suite"] == suite and b["case"] and case.startswith(b["case"]):
            return b
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--skip", default="")
    ap.add_argument("--jobs", type=int, default=min(16, os.cpu_count() or 4))
    ap.add_argument("--opt", action="store_true")
    ap.add_argument("--timeout", type=int, default=1200)
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--group", default="")
    ap.add_argument("--full", action="store_true")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--changed", nargs="?", const="auto", default=None)
    ap.add_argument("--dry", action="store_true")
    args = ap.parse_args()
    suites = load_suites()
    baseline = load_baseline()
    if args.list:
        for s in suites:
            print(
                "{:<12} {:<5} w={:<4} steps={} needs={} globs={}".format(
                    s["name"],
                    s["group"],
                    s["weight"],
                    len(s["steps"]),
                    ",".join(s["needs"]) or "-",
                    ";".join(s["globs"]) or "-",
                )
            )
        return 0
    only = {x for x in args.only.split(",") if x}
    skip = {x for x in args.skip.split(",") if x}
    mode = "changed"
    if args.full:
        mode = "full"
    elif args.all:
        mode = "all"
    elif (only or args.group) and args.changed is None:
        mode = "pick"
    if mode == "changed":
        if args.changed in (None, "auto"):
            base, parent = parent_base()
        else:
            base, parent = git("rev-parse", args.changed), args.changed
            if not base:
                raise SystemExit("unknown base " + args.changed)
        files = changed_files(base)
        pick = select_changed([s for s in suites if s["group"] != "full"], files)
        print(
            f"changed mode: base {base[:10]} ({parent}), {len(files)} changed files, {len(pick)} suites (full run: --full)"
        )
        for n in sorted(pick):
            print("  {:<12} <- {}".format(n, "; ".join(pick[n])))
        suites = [s for s in suites if s["name"] in pick]
        if not suites:
            print("no suite maps to these changes")
            return 0
    if only:
        suites = [s for s in suites if s["name"] in only]
    suites = [s for s in suites if s["name"] not in skip]
    if args.group:
        suites = [s for s in suites if s["group"] == args.group]
    elif mode != "full" and not only:
        suites = [s for s in suites if s["group"] != "full"]
    if args.dry:
        print("would run: " + ",".join(s["name"] for s in suites))
        return 0
    par = sorted(
        [s for s in suites if s["group"] not in ("excl",)], key=lambda s: -s["weight"]
    )
    excl = [s for s in suites if s["group"] == "excl"]
    t0 = time.time()
    configure_build_env(suites, args.opt, args.jobs)
    BUILD_FAILURES.update(prebuild_all(suites, args.jobs))
    results = []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        futs = [ex.submit(run_suite, s, args.timeout) for s in par]
        for f in futs:
            results.append(f.result())
    for s in excl:
        results.append(run_suite(s, args.timeout))
    wall = time.time() - t0
    order = {s["name"]: i for i, s in enumerate(load_suites())}
    results.sort(key=lambda r: order.get(r["name"], 999))
    new_fail = 0
    known = 0
    seen_base = set()
    lines = []
    for r in results:
        nf = []
        kn = []
        for c in r["fails"]:
            b = covered(r["name"], c, baseline)
            if b:
                kn.append(c)
                seen_base.add((b["suite"], b["case"]))
            else:
                nf.append(c)
        if r["crash"]:
            b = covered(r["name"], "(suite) " + r["crash"], baseline)
            if b:
                kn.append("(suite) " + r["crash"])
                seen_base.add((b["suite"], b["case"]))
            else:
                nf.append("(suite) " + r["crash"])
        skipnote = "; ".join(
            ["skipped step " + x for x in r["skipsteps"]]
            + ([r["skipped"]] if r["skipped"] else [])
        )
        if r["skipped"]:
            status = "SKIP"
        elif nf:
            status = "FAIL"
        elif r["skipsteps"]:
            status = "PARTIAL" if r["ran"] else "SKIP"
        elif kn:
            status = "KNOWN"
        else:
            status = "PASS"
        if skipnote:
            r["skipped"] = skipnote
        new_fail += len(nf)
        known += len(kn)
        lines.append(
            (
                r["name"],
                status,
                r["passes"],
                len(nf),
                len(kn),
                r["secs"],
                r["skipped"],
                nf,
                kn,
            )
        )
    print()
    print(
        "{:<12} {:<8} {:>6} {:>6} {:>6} {:>8}".format(
            "suite", "status", "pass", "new", "known", "secs"
        )
    )
    print("-" * 54)
    for n, st, p, nf, kn, secs, sk, nfl, knl in lines:
        print(
            "{:<12} {:<8} {:>6} {:>6} {:>6} {:>8.1f}{}".format(
                n, st, p, nf, kn, secs, ("  " + sk) if sk else ""
            )
        )
        if st == "PASS" and p == 0:
            print("    note  no check or summary line detected")
        for c in nfl:
            print("    NEW   " + c)
        for c in knl:
            print("    known " + c)
    fixed = [
        b
        for b in baseline
        if (b["suite"], b["case"]) not in seen_base
        and any(l[0] == b["suite"] and not l[6] for l in lines)
    ]
    for b in fixed:
        print("FIXED (remove from baseline.tsv): {} | {}".format(b["suite"], b["case"]))
    print("-" * 52)
    print(
        f"mode {mode}, suites {len(lines)}, new failures {new_fail}, known failures {known}, stale baseline rows {len(fixed)}, wall {wall:.1f} s ({args.jobs} jobs)"
    )
    print(datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"))
    if new_fail:
        return 1
    if args.strict and fixed:
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
