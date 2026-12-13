import importlib.util
import math
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "data")
TOOLS = os.path.join(ROOT, "tools")
TESTS = os.path.join(ROOT, "tests")

LINT_EXPECT_SKIP = set()

FLAGS_COLS = (
    "key",
    "type",
    "default",
    "role_host",
    "role_client",
    "scope",
    "hc",
    "private",
)
FLAGS_SCOPES = ("dev", "internal", "user")
ARTSPAWN_COLS = ("sid", "proto", "x", "y", "z", "onstart")
DETECTOR_COLS = (
    "sid",
    "detector_type",
    "work_radius",
    "show_radius",
    "min_detect_radius",
)
MC_TAGS_COLS = ("k1", "k2", "t", "v")
HEX32_RE = re.compile(r"^[0-9A-F]{32}$")


def check_flags_tsv(path):
    if not os.path.isfile(path):
        return [f"missing {path}"]
    with open(path, encoding="utf-8", newline="") as f:
        raw = f.read()
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    if not lines:
        return [f"{path} is empty"]
    head = tuple(lines[0].split("\t"))
    if head != FLAGS_COLS:
        return [f"{path} header {head}, expected {FLAGS_COLS}"]
    if len(lines) < 2:
        return [f"{path} has no data rows"]
    errs = []
    seen = set()
    prev_key = None
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 8:
            errs.append(f"{path}:{lineno} expected 8 columns, got {len(cols)}")
            continue
        key, typ, default, role_host, role_client, scope, hc, private = cols
        if not key:
            errs.append(f"{path}:{lineno} empty key")
            continue
        if key in seen:
            errs.append(f"{path}:{lineno} duplicate key {key!r}")
        seen.add(key)
        if prev_key is not None and key < prev_key:
            errs.append(f"{path}:{lineno} keys not sorted ({key!r} after {prev_key!r})")
        prev_key = key
        if typ not in ("i", "f", "s"):
            errs.append(f"{path}:{lineno} invalid type {typ!r} for {key}")
            continue
        if scope not in FLAGS_SCOPES:
            errs.append(f"{path}:{lineno} invalid scope {scope!r} for {key}")
        if hc not in ("0", "1"):
            errs.append(f"{path}:{lineno} invalid hc {hc!r} for {key}")
        if private not in ("0", "1"):
            errs.append(f"{path}:{lineno} invalid private {private!r} for {key}")
        for colname, val in (
            ("default", default),
            ("role_host", role_host),
            ("role_client", role_client),
        ):
            if val == "":
                if colname == "default" and typ in ("i", "f"):
                    errs.append(
                        f"{path}:{lineno} empty numeric default for {key} ({typ})"
                    )
                continue
            if typ == "i":
                try:
                    int(val)
                except ValueError:
                    errs.append(
                        f"{path}:{lineno} invalid int in {colname}={val!r} for {key}"
                    )
            elif typ == "f":
                try:
                    fv = float(val)
                    if not math.isfinite(fv):
                        errs.append(
                            f"{path}:{lineno} non-finite float in {colname}={val!r} for {key}"
                        )
                except ValueError:
                    errs.append(
                        f"{path}:{lineno} invalid float in {colname}={val!r} for {key}"
                    )
    if not errs:
        print(f"PASS flags.tsv: {len(lines) - 1} rows valid, sorted, unique")
    return errs


def check_flags_doc(tsv_path, md_path):
    """Every user-scope flag has a row in FLAGS.md (keys in the first table cell)."""
    missing = [f"missing {p}" for p in (tsv_path, md_path) if not os.path.isfile(p)]
    if missing:
        return missing
    scope_ix = FLAGS_COLS.index("scope")
    with open(tsv_path, encoding="utf-8") as f:
        rows = [ln.rstrip("\r\n").split("\t") for ln in f.read().splitlines()[1:]]
    user = [r[0] for r in rows if len(r) > scope_ix and r[scope_ix] == "user"]
    documented = set()
    with open(md_path, encoding="utf-8") as f:
        for ln in f:
            if ln.startswith("|"):
                cell = ln.split("|", 2)[1]
                documented.update(re.findall(r"`([^`]+)`", cell))
    errs = [
        f"{md_path}: undocumented user setting {k!r} (scope=user in flags.tsv)"
        for k in user
        if k not in documented
    ]
    if not errs:
        print(f"PASS FLAGS.md: {len(user)} user settings documented")
    return errs


def check_artspawn_tsv(path):
    if not os.path.isfile(path):
        return [f"missing {path}"]
    with open(path, encoding="utf-8", newline="") as f:
        raw = f.read()
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    if not lines:
        return [f"{path} is empty"]
    head = tuple(lines[0].split("\t"))
    if head != ARTSPAWN_COLS:
        return [f"{path} header {head}, expected {ARTSPAWN_COLS}"]
    if len(lines) < 2:
        return [f"{path} has no data rows"]
    errs = []
    seen = set()
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 6:
            errs.append(f"{path}:{lineno} expected 6 columns, got {len(cols)}")
            continue
        sid, proto, x, y, z, onstart = cols
        if not HEX32_RE.match(sid):
            errs.append(f"{path}:{lineno} invalid sid {sid!r}")
        if sid in seen:
            errs.append(f"{path}:{lineno} duplicate sid {sid!r}")
        seen.add(sid)
        if not proto:
            errs.append(f"{path}:{lineno} empty proto for {sid}")
        for axis, val in (("x", x), ("y", y), ("z", z)):
            try:
                fv = float(val)
                if not math.isfinite(fv):
                    errs.append(f"{path}:{lineno} non-finite {axis}={val!r} for {sid}")
            except ValueError:
                errs.append(f"{path}:{lineno} invalid float {axis}={val!r} for {sid}")
        if onstart not in ("true", "false"):
            errs.append(f"{path}:{lineno} invalid onstart {onstart!r} for {sid}")
    cwd = os.path.dirname(os.path.abspath(path))
    name = os.path.basename(path)
    revs, rev_errs = _artspawn_base_revs(cwd)
    errs.extend(rev_errs)
    for rev in revs:
        old_raw = _git_out(["show", f"{rev}:./{name}"], cwd)
        if old_raw is not None:
            errs.extend(check_artspawn_prefix(old_raw, raw, f"{name} vs {rev[:12]}"))
    if not errs:
        print(f"PASS s2u_artspawn.tsv: {len(lines) - 1} unique valid rows")
    return errs


def _git_out(args, cwd):
    try:
        res = subprocess.run(
            ["git", *args], cwd=cwd, capture_output=True, encoding="utf-8", check=True
        )
    except (OSError, subprocess.CalledProcessError):
        return None
    return res.stdout


def _artspawn_base_revs(cwd):
    """Revisions the artspawn seed must stay an append-only prefix of, plus errors for unresolved bases."""
    revs = ["HEAD"]
    errs = []
    base = os.environ.get("GITHUB_BASE_REF", "").strip()
    if base:
        mb = _git_out(["merge-base", f"origin/{base}", "HEAD"], cwd)
        if mb and mb.strip():
            revs.append(mb.strip())
        else:
            errs.append(
                f"cannot resolve merge-base origin/{base} HEAD; checkout needs fetch-depth: 0"
            )
    elif _git_out(["rev-parse", "--verify", "--quiet", "HEAD~1"], cwd) is not None:
        revs.append("HEAD~1")
    return revs, errs


def _artspawn_sids(raw):
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    return [l.split("\t", 1)[0] for l in lines[1:]]


def check_artspawn_prefix(old_raw, new_raw, label):
    """s2u_artspawn.tsv is append-only: every old row keeps its 1-based index in new_raw."""
    old = _artspawn_sids(old_raw)
    new = _artspawn_sids(new_raw)
    errs = []
    for idx, sid in enumerate(old, 1):
        if idx > len(new):
            errs.append(
                f"{label}: row {idx} ({sid}) removed; artspawn rows are append-only"
            )
        elif new[idx - 1] != sid:
            errs.append(
                f"{label}: row {idx} is {new[idx - 1]}, expected {sid}; artspawn rows are append-only"
            )
    return errs


def check_detector_tsv(path):
    if not os.path.isfile(path):
        return [f"missing {path}"]
    with open(path, encoding="utf-8", newline="") as f:
        raw = f.read()
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    if not lines:
        return [f"{path} is empty"]
    head = tuple(lines[0].split("\t"))
    if head != DETECTOR_COLS:
        return [f"{path} header {head}, expected {DETECTOR_COLS}"]
    if len(lines) < 2:
        return [f"{path} has no data rows"]
    errs = []
    seen = set()
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 5:
            errs.append(f"{path}:{lineno} expected 5 columns, got {len(cols)}")
            continue
        sid, det_type, work_rad, show_rad, min_rad = cols
        if not sid:
            errs.append(f"{path}:{lineno} empty sid")
            continue
        if sid in seen:
            errs.append(f"{path}:{lineno} duplicate sid {sid!r}")
        seen.add(sid)
        if not det_type:
            errs.append(f"{path}:{lineno} empty detector_type for {sid}")
        for colname, val in (
            ("work_radius", work_rad),
            ("show_radius", show_rad),
            ("min_detect_radius", min_rad),
        ):
            if val.endswith(("f", "F")):
                errs.append(
                    f"{path}:{lineno} unstripped float suffix in {colname}={val!r} for {sid}"
                )
                continue
            try:
                fv = float(val)
                if not math.isfinite(fv) or fv < 0:
                    errs.append(f"{path}:{lineno} invalid {colname}={val!r} for {sid}")
            except ValueError:
                errs.append(
                    f"{path}:{lineno} invalid float {colname}={val!r} for {sid}"
                )
    if not errs:
        print(f"PASS s2u_detector.tsv: {len(lines) - 1} unique valid rows")
    return errs


def check_mc_tags_tsv(d1_path, src_dir=None):
    if not os.path.isfile(d1_path):
        return [f"missing {d1_path}"]
    errs = []

    with open(d1_path, encoding="utf-8", newline="") as f:
        d1_raw = f.read()
    d1_lines = [ln.rstrip("\r") for ln in d1_raw.split("\n") if ln.strip()]
    if not d1_lines:
        return [f"{d1_path} is empty"]
    if tuple(d1_lines[0].split("\t")) != MC_TAGS_COLS:
        return [
            "{} header {}, expected {}".format(
                d1_path, tuple(d1_lines[0].split("\t")), MC_TAGS_COLS
            )
        ]

    expected_types = {
        "smodule": "s",
        "sfrom": "s",
        "sscope": "s",
        "srelay": "i",
        "srule": "s",
        "slane": "i",
    }
    d1_tags = {}
    for lineno, line in enumerate(d1_lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 4:
            errs.append(f"{d1_path}:{lineno} expected 4 columns, got {len(cols)}")
            continue
        k1, k2, typ, val = cols
        if len(k1) < 2 or not k1.startswith("s"):
            errs.append(f"{d1_path}:{lineno} invalid k1 {k1!r}")
            continue
        tag = k1[1:]
        if k2 not in expected_types:
            errs.append(f"{d1_path}:{lineno} unexpected k2 {k2!r} for {tag}")
            continue
        if typ != expected_types[k2]:
            errs.append(
                f"{d1_path}:{lineno} type {typ!r} != {expected_types[k2]!r} for {tag}.{k2}"
            )
        ent = d1_tags.setdefault(tag, {})
        if k2 in ent:
            errs.append(f"{d1_path}:{lineno} duplicate {tag}.{k2}")
        ent[k2] = val

    for tag, ent in sorted(d1_tags.items()):
        missing_cols = sorted(set(expected_types.keys()) - set(ent.keys()))
        if missing_cols:
            errs.append(f"mc_tags.tsv {tag} missing columns: {missing_cols}")
            continue
        if ent["sfrom"] not in ("both", "host", "client"):
            errs.append("mc_tags.tsv {} invalid sfrom {!r}".format(tag, ent["sfrom"]))
        if ent["sscope"] not in ("peer", "host", "personal"):
            errs.append("mc_tags.tsv {} invalid sscope {!r}".format(tag, ent["sscope"]))
        if ent["srelay"] not in ("0", "1"):
            errs.append("mc_tags.tsv {} invalid srelay {!r}".format(tag, ent["srelay"]))
        if ent["slane"] not in ("0", "1", "2"):
            errs.append("mc_tags.tsv {} invalid slane {!r}".format(tag, ent["slane"]))
        if ent["srelay"] == "1" and ent["sfrom"] != "both":
            errs.append(
                "mc_tags.tsv {} has srelay=1 but sfrom={!r} (must be 'both')".format(
                    tag, ent["sfrom"]
                )
            )

    if "GT" in d1_tags:
        gt = d1_tags["GT"]
        if gt.get("srelay") != "0" or gt.get("sfrom") != "host":
            errs.append("mc_tags.tsv GT must be host-only (srelay=0, sfrom=host)")

    for tag in ("H", "CK", "CR", "ND", "TH", "RVA", "Dv", "DB"):
        if tag not in d1_tags or d1_tags[tag].get("slane") != "0":
            errs.append(f"mc_tags.tsv {tag} must have slane=0")
    if "VS" not in d1_tags or d1_tags["VS"].get("slane") != "2":
        errs.append("mc_tags.tsv VS must have slane=2")

    nr_tags = {"AS", "AK", "RS"}
    bridge_path = os.path.join(ROOT, "src", "s2x_bridge.cpp")
    if os.path.isfile(bridge_path):
        with open(bridge_path, encoding="utf-8", errors="replace") as f:
            bridge_src = f.read()
        m_nr = re.search(
            r"bool\s+nr_tag\s*\([^)]*\)\s*\{(.*?)\n\}", bridge_src, re.DOTALL
        )
        if m_nr:
            for tm in re.finditer(r'"([A-Z0-9_@]+)"', m_nr.group(1)):
                tname = tm.group(1)
                if tname != "DR":
                    nr_tags.add(tname)
    for tag in sorted(nr_tags):
        if tag not in d1_tags or d1_tags[tag].get("slane") != "1":
            errs.append(f"mc_tags.tsv nr_tag/netrel {tag} must have slane=1")

    src_dir = src_dir or os.path.join(ROOT, "src")
    src_tags = set()
    broadcast_tags = set()
    for fn in sorted(os.listdir(src_dir)):
        if not (fn.endswith((".cpp", ".inc"))):
            continue
        with open(os.path.join(src_dir, fn), encoding="utf-8", errors="replace") as f:
            src = f.read()
        for m in re.finditer(r'own_tag(?:_view|_hub)?\s*\([^,]+,\s*"([^"]+)"', src):
            src_tags.add(m.group(1))
        for m in re.finditer(r'\bown_tag\s*\([^,]+,\s*"([^"]+)"', src):
            broadcast_tags.add(m.group(1))
        for m in re.finditer(
            r"for\s*\(\s*(?:const\s+)?char\s*\*\s*\w+\s*:\s*\{([^}]+)\}\s*\)[^\n]*\n[^\n]*own_tag",
            src,
        ):
            for tm in re.finditer(r'"([^"]+)"', m.group(1)):
                src_tags.add(tm.group(1))
    missing_src = sorted(src_tags - set(d1_tags.keys()))
    if missing_src:
        errs.append(f"mc_tags.tsv missing own_tag* tags from src/: {missing_src}")

    for tag, ent in sorted(d1_tags.items()):
        if (
            ent.get("srule") in ("view0_target_only", "per_client_target_view")
            and tag in broadcast_tags
        ):
            errs.append(
                f"mc_tags.tsv {tag} srule={ent['srule']} must not be registered via broadcast own_tag"
            )

    if not errs:
        print(
            f"PASS mc_tags.tsv: {len(d1_tags)} tags valid, {len(src_tags)} src own_tag* covered"
        )
    return errs


def check_nat_abilities_tsv(path):
    """Shape of nat_abilities.tsv (k1 k2 k3 t v): montage/ability rows and summon template rows."""
    if not os.path.isfile(path):
        return [f"missing {path}"]
    with open(path, encoding="utf-8", newline="") as f:
        raw = f.read()
    if "\r" in raw:
        return [f"{path} must use LF line endings"]
    lines = raw.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    if not lines or lines[0] != "k1\tk2\tk3\tt\tv":
        return [f"{path} header {lines[:1]}, expected k1 k2 k3 t v"]
    fields = {
        "stype": "s",
        "sfx": "s",
        "sft": "s",
        "sfc": "s",
        "sdmax": "f",
        "scd": "f",
        "slos": "i",
    }
    errs = []
    seen = set()
    pairs = {}
    templates = 0
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 5:
            errs.append(f"{path}:{lineno} expected 5 columns, got {len(cols)}")
            continue
        k1, k2, k3, typ, val = cols
        if tuple(cols[:3]) in seen:
            errs.append(f"{path}:{lineno} duplicate key {cols[:3]}")
        seen.add(tuple(cols[:3]))
        if not (k1.startswith("s") and k2.startswith("s") and len(k2) > 1):
            errs.append(f"{path}:{lineno} key cells need an s type letter")
            continue
        if k1 == "ssummon":
            templates += 1
            if k3 != "sab" or typ != "s" or not val:
                errs.append(f"{path}:{lineno} summon row must be sab/s/<abilities>")
            continue
        if not k1.startswith("s/Game/"):
            errs.append(f"{path}:{lineno} montage path must start with /Game/: {k1!r}")
        if k3 not in fields or typ != fields[k3]:
            errs.append(f"{path}:{lineno} unexpected field {k3!r} type {typ!r}")
            continue
        pairs.setdefault((k1, k2), {})[k3] = val
        if k3 == "sfx":
            sids = val.split(",")
            bad = [x for x in sids if not x or x.lower() == "empty" or x != x.strip()]
            if bad:
                errs.append(f"{path}:{lineno} sentinel or blank effect sid in {val!r}")
        elif k3 == "sdmax":
            try:
                if not float(val) > 0:
                    raise ValueError
            except ValueError:
                errs.append(f"{path}:{lineno} bad sdmax {val!r}")
    for (k1, k2), f in sorted(pairs.items()):
        if "stype" not in f:
            errs.append(f"{path}: {k1[1:]!r} / {k2[1:]!r} has no stype row")
        n = len(f.get("sfx", "").split(",")) if "sfx" in f else 0
        for k in ("sft", "sfc"):
            if k in f and len(f[k].split(",")) != n:
                errs.append(f"{path}: {k2[1:]!r} {k} does not match sfx in length")
        if n and "sft" not in f:
            errs.append(f"{path}: {k2[1:]!r} has effects without types")
        for c in f.get("sfc", "").split(",") if "sfc" in f else ():
            try:
                if not 0 < float(c) <= 1:
                    raise ValueError
            except ValueError:
                errs.append(f"{path}: {k2[1:]!r} bad effect chance {c!r}")
    if not errs:
        print(
            f"PASS nat_abilities.tsv: {len(pairs)} montage/ability pairs, {templates} summon templates"
        )
    return errs


# Tables in s2x_data.rc that schema_for() leaves to the full-replace default on purpose:
# positional or wire-indexed rows, or rows of mixed shape, where a per-key merge would be wrong.
OVERLAY_FULL_REPLACE = frozenset(
    (
        "revive_items.tsv",
        "s2u_artspawn.tsv",
        "s2u_lockbehind.tsv",
        "s2u_qitems.tsv",
        "s2u_qobj.tsv",
        "s2u_qpick.tsv",
    )
)
RC_TABLE_RE = re.compile(r'^\w+\s+RCDATA\s+"(?:[^"]*\\\\)?([^"\\]+)"', re.MULTILINE)
SCHEMA_FN_RE = re.compile(r"inline Schema schema_for\(.*?\n\}\n", re.DOTALL)
SCHEMA_NAME_RE = re.compile(r'low == "([^"]+)"')


def check_overlay_schema(rc_path, header_path, exempt=OVERLAY_FULL_REPLACE):
    """Every table embedded by s2x_data.rc has a schema_for() entry or a listed full-replace reason."""
    missing = [f"missing {p}" for p in (rc_path, header_path) if not os.path.isfile(p)]
    if missing:
        return missing
    with open(rc_path, encoding="utf-8", errors="replace") as f:
        tables = {m.group(1).lower() for m in RC_TABLE_RE.finditer(f.read())}
    with open(header_path, encoding="utf-8", errors="replace") as f:
        m = SCHEMA_FN_RE.search(f.read())
    if not m or not tables:
        return [f"{header_path}: schema_for() or {rc_path}: RCDATA tables not found"]
    body = re.sub(r"//[^\n]*", "", m.group(0))
    known = set(SCHEMA_NAME_RE.findall(body))
    errs = [
        f"{rc_path}: table {t!r} has no schema_for() entry in {os.path.basename(header_path)}; "
        "add it or list it in OVERLAY_FULL_REPLACE"
        for t in sorted(tables)
        if t not in known and t not in exempt
    ]
    errs.extend(
        f"OVERLAY_FULL_REPLACE lists {t!r}, which is not an embedded table"
        for t in sorted(exempt - tables)
    )
    errs.extend(
        f"OVERLAY_FULL_REPLACE lists {t!r}, which schema_for() already handles"
        for t in sorted(exempt & known)
    )
    if not errs:
        print(
            f"PASS overlay schema: {len(tables)} embedded tables covered "
            f"({len(exempt)} full-replace by design)"
        )
    return errs


def check_flags_hc_marks(tsv_path, md_path):
    """FLAGS.md marks a setting with the link icon exactly when flags.tsv sends it from the host (hc=1)."""
    missing = [f"missing {p}" for p in (tsv_path, md_path) if not os.path.isfile(p)]
    if missing:
        return missing
    hc_ix = FLAGS_COLS.index("hc")
    with open(tsv_path, encoding="utf-8") as f:
        hc = {
            r[0]: r[hc_ix]
            for r in (ln.rstrip("\r\n").split("\t") for ln in f.read().splitlines()[1:])
            if len(r) > hc_ix
        }
    errs = []
    checked = 0
    with open(md_path, encoding="utf-8") as f:
        for lineno, ln in enumerate(f, 1):
            if not ln.startswith("|"):
                continue
            cell = ln.split("|", 2)[1]
            marked = "\U0001f517" in cell
            for key in re.findall(r"`([^`]+)`", cell):
                if key not in hc:
                    continue
                checked += 1
                if marked and hc[key] != "1":
                    errs.append(
                        f"{md_path}:{lineno} {key!r} is marked as host-controlled but flags.tsv has hc={hc[key]}"
                    )
                elif not marked and hc[key] == "1":
                    errs.append(
                        f"{md_path}:{lineno} {key!r} has hc=1 in flags.tsv but is not marked as host-controlled"
                    )
    if not errs:
        print(
            f"PASS FLAGS.md host-controlled marks: {checked} documented settings agree with hc"
        )
    return errs


def check_gen_x0_data():
    script = os.path.join(TOOLS, "gen_x0_data.py")
    r = subprocess.run(
        [sys.executable, "-I", script, "--check"],
        capture_output=True,
        text=True,
        check=False,
    )
    if r.stdout.strip():
        print(r.stdout.strip())
    if r.returncode != 0:
        msg = (r.stderr or r.stdout).strip() or (f"exit {r.returncode}")
        return [f"gen_x0_data.py --check failed: {msg}"]
    return []


def check_gen_texts():
    script = os.path.join(TOOLS, "gen_texts.py")
    r = subprocess.run(
        [sys.executable, "-I", script, "--check"],
        capture_output=True,
        text=True,
        check=False,
    )
    if r.stdout.strip():
        print(r.stdout.strip())
    if r.returncode != 0:
        msg = (r.stderr or r.stdout).strip() or (f"exit {r.returncode}")
        return [f"gen_texts.py --check failed: {msg}"]
    return []


def check_logfmt_lint():
    script = os.path.join(TOOLS, "log_audit.py")
    spec = importlib.util.spec_from_file_location("log_audit", script)
    if spec is None or spec.loader is None:
        return [f"unable to load {script}"]
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)

    files = []
    if os.path.isdir(TESTS):
        for root, dirs, names in os.walk(TESTS):
            dirs[:] = sorted(d for d in dirs if d not in ("out", "build", ".run"))
            for fn in sorted(names):
                if not fn.endswith(".expect"):
                    continue
                full = os.path.join(root, fn)
                rel = os.path.relpath(full, TESTS).replace("\\", "/")
                if rel in LINT_EXPECT_SKIP:
                    continue
                files.append((rel, full))

    errs = []
    checked_lines = 0
    for rel, full in files:
        n, viols = mod.lint_file(full)
        checked_lines += n
        for v in viols:
            errs.append(f"logfmt {rel}:{v.lineno} [{v.kind}:{v.detail}] {v.line[:120]}")
    if not errs:
        print(
            f"PASS logfmt_lint: {len(files)} .expect files, {checked_lines} LOG lines valid"
        )
    return errs


def check_mod_meta_tsv(path):
    if not os.path.isfile(path):
        return [f"missing {path}"]
    with open(path, encoding="utf-8", newline="") as f:
        raw = f.read()
    errs = []
    seen = set()
    rows = 0
    for lineno, raw_line in enumerate(raw.split("\n"), 1):
        line = raw_line.rstrip("\r")
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) not in (3, 4):
            errs.append(f"{path}:{lineno} expected 3-4 columns, got {len(cols)}")
            continue
        kind, target, mode = cols[0], cols[1], cols[2]
        if kind == "subsystem":
            if mode not in ("player", "world", "profile"):
                errs.append(f"{path}:{lineno} invalid subsystem mode {mode!r}")
        elif kind == "quest":
            if mode not in ("host_only", "mirror", "local"):
                errs.append(f"{path}:{lineno} invalid quest mode {mode!r}")
        else:
            errs.append(f"{path}:{lineno} invalid kind {kind!r}")
            continue
        if not target:
            errs.append(f"{path}:{lineno} empty target")
            continue
        key = (kind, target)
        if key in seen:
            errs.append(f"{path}:{lineno} duplicate {key!r}")
        seen.add(key)
        rows += 1
    if not errs:
        print(f"PASS mod_meta.tsv: {rows} rows valid")
    return errs


def check_alternatename_pragmas(src_dir=None):
    src_dir = src_dir or os.path.join(ROOT, "src")
    decl = {}
    errs = []
    for fn in sorted(os.listdir(src_dir)):
        if not fn.endswith((".cpp", ".inc", ".h")):
            continue
        with open(os.path.join(src_dir, fn), encoding="utf-8", errors="replace") as f:
            src = f.read()
        if fn.endswith((".h", ".inc")) and "/alternatename:" in src:
            errs.append(f"/alternatename pragma in header {fn}; move it to a .cpp")
        for m in re.finditer(
            r'#pragma\s+comment\(linker,\s*"/alternatename:([^=\s"]+)=', src
        ):
            decl.setdefault(m.group(1), []).append(fn)
    errs.extend(
        f"/alternatename {sym} declared {len(files)} times: {files}"
        for sym, files in sorted(decl.items())
        if len(files) > 1
    )
    return errs


EXTERN_C_RE = re.compile(r'\bextern\s+"C"\s*')
CALL_NAME_RE = re.compile(r"([A-Za-z_]\w*)\s*\(")


IDENT_RE = re.compile(r"[A-Za-z_]\w*")
RAW_OPEN_RE = re.compile(r'"([^()\\\s]{0,16})\(')
LITERAL_PREFIXES = frozenset(
    ("u8", "u", "U", "L", "R", "u8R", "uR", "UR", "LR"),
)


def _line_end(src, i):
    """Index of the newline ending the line at ``i``; a backslash-newline continues it."""
    n = len(src)
    while i < n and src[i] != "\n":
        if src[i] == "\\" and src.startswith(("\n", "\r\n"), i + 1):
            i += 1 if src[i + 1] == "\n" else 2
        i += 1
    return i


def _blank_code_noise(src):
    """``src`` with comments, string and character literals and ``#`` lines replaced by spaces.

    Newlines and offsets are kept. One pass lexes raw strings, escapes, ``\\`` line
    continuations and C++14 digit separators (``1'000``), so a brace or quote inside a
    literal, comment or macro body can never reach the scanner. A literal ``"C"`` that
    follows ``extern`` is kept, since that is what the scanner looks for.
    """
    out = list(src)
    i, n = 0, len(src)
    bol = True

    def blank(a, b):
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    def end_quoted(j, q):
        # Exclusive end of the literal opened at j: past its closing quote, or the end of its line.
        j += 1
        while j < n and src[j] != q and src[j] != "\n":
            j += 2 if src[j] == "\\" else 1
        return j + 1 if j < n and src[j] == q else min(j, n)

    while i < n:
        c = src[i]
        if c == "\n":
            bol = True
            i += 1
        elif c in " \t\r\f\v":
            i += 1
        elif c == "#" and bol:
            j = i
            while j < n and src[j] != "\n":
                if src[j] == "\\" and src.startswith(("\n", "\r\n"), j + 1):
                    j += 2 if src[j + 1] == "\n" else 3
                elif src.startswith("/*", j):
                    k = src.find("*/", j + 2)
                    j = n if k < 0 else k + 2
                elif src.startswith("//", j):
                    j = _line_end(src, j)
                elif src[j] == '"':
                    j = end_quoted(j, '"')
                else:
                    j += 1
            blank(i, j)
            i = j
        elif src.startswith("//", i):
            j = _line_end(src, i)
            blank(i, j)
            i = j
        elif src.startswith("/*", i):
            k = src.find("*/", i + 2)
            j = n if k < 0 else k + 2
            blank(i, j)
            i = j
        elif c.isdigit():
            i += 1
            while i < n:
                d = src[i]
                sep = (
                    d == "'"
                    and i + 1 < n
                    and (src[i + 1].isalnum() or src[i + 1] == "_")
                )
                if (
                    sep
                    or d.isalnum()
                    or d in "_."
                    or (d in "+-" and src[i - 1] in "eEpP")
                ):
                    i += 2 if sep else 1
                else:
                    break
            bol = False
        else:
            bol = False
            q = i
            prefix = ""
            if c.isalpha() or c == "_":
                prefix = IDENT_RE.match(src, i).group(0)
                q = i + len(prefix)
            if (
                q >= n
                or src[q] not in "\"'"
                or (prefix and prefix not in LITERAL_PREFIXES)
            ):
                i = max(q, i + 1)
                continue
            raw = (
                RAW_OPEN_RE.match(src, q)
                if prefix.endswith("R") and src[q] == '"'
                else None
            )
            if raw:
                end = src.find(")" + raw.group(1) + '"', raw.end())
                j = n if end < 0 else end + len(raw.group(1)) + 2
            else:
                j = end_quoted(q, src[q])
            lead = "".join(out[max(0, q - 32) : q])
            if src[q:j] != '"C"' or not re.search(r"\bextern\s*$", lead):
                blank(q, j)
            i = j
    return "".join(out)


def _extern_c_decls(text):
    """``(offset, name)`` of every ``extern "C"`` function declaration in blanked ``text``."""
    found = []
    pos = 0
    while True:
        m = EXTERN_C_RE.search(text, pos)
        if not m:
            return found
        i = m.end()
        pos = i
        if i < len(text) and text[i] == "{":
            depth, start = 1, i + 1
            j = i + 1
            while j < len(text) and depth:
                c = text[j]
                if c == "{":
                    depth += 1
                elif c == "}":
                    depth -= 1
                    start = j + 1
                elif c == ";" and depth == 1:
                    stmt = text[start:j]
                    nm = CALL_NAME_RE.search(stmt)
                    if nm:
                        found.append((start + stmt.index(nm.group(0)), nm.group(1)))
                    start = j + 1
                j += 1
            pos = j
        else:
            j = i
            while j < len(text) and text[j] not in ";{":
                j += 1
            if j < len(text) and text[j] == ";":
                nm = CALL_NAME_RE.search(text[i:j])
                if nm:
                    found.append((i + text.index(nm.group(0), i), nm.group(1)))
                pos = j


def check_extern_c_decls(src_dir=None):
    """A cross-module ``extern "C"`` function is declared once, in a header, never in a ``.cpp``."""
    src_dir = src_dir or os.path.join(ROOT, "src")
    errs = []
    for fn in sorted(os.listdir(src_dir)):
        if not fn.endswith(".cpp"):
            continue
        with open(os.path.join(src_dir, fn), encoding="utf-8", errors="replace") as f:
            raw = f.read()
        text = _blank_code_noise(raw)
        for off, name in _extern_c_decls(text):
            line = raw.count("\n", 0, off) + 1
            errs.append(
                f'{fn}:{line}: extern "C" declaration of {name} in a .cpp; '
                "declare it in the owning module header (s2x_extern.h for cross-module glue)"
            )
    return errs


BUILDCHK_INC_ROW = re.compile(
    r'^\s*\{R"\(([^)]*)\)", 0x([0-9a-f]+), "([^"]*)", (true|false)\},$'
)


def _tsv_rows(text):
    """``(header, rows)`` of a tab table: ``#exe`` fields as a dict, data rows as lists."""
    head, rows = {}, []
    for line in text.split("\n"):
        line = line.rstrip("\r")
        if not line:
            continue
        cells = line.split("\t")
        if line.startswith("#"):
            if cells[0] == "#exe":
                head = dict(c.split("=", 1) for c in cells[1:] if "=" in c)
            continue
        if cells[0] != "name":
            rows.append(cells)
    return head, rows


def check_buildchk_tsv(hooks_text, buildchk_text, inc_text):
    """data/buildchk.tsv and src/s2x_buildchk_tab.inc must carry every data/hooks.tsv row.

    The generator needs the game executable, so CI cannot rerun it; this compares the
    committed hooks table with the committed outputs instead and catches a hooks.tsv edit
    that was never regenerated.
    """
    errs = []
    hooks_head, hooks = _tsv_rows(hooks_text)
    bc_head, bc = _tsv_rows(buildchk_text)
    for key in ("ts", "build"):
        if key in hooks_head and hooks_head[key] != bc_head.get(key):
            errs.append(
                f"buildchk.tsv {key}={bc_head.get(key)} differs from hooks.tsv {key}={hooks_head[key]}"
            )
    want = []
    for r in hooks:
        r = r + [""] * (12 - len(r))
        want.append((r[0], int(r[2], 16), int(r[3] or r[2], 16), r[4].split(), r[11]))
    got = [
        (r[0], int(r[1], 16), int(r[2], 16), r[4].split(), r[3][len("manifest:") :])
        for r in bc
        if r[3].startswith("manifest:")
    ]
    if [w[:3] + (w[4],) for w in want] != [g[:3] + (g[4],) for g in got]:
        only_h = sorted({w[0] for w in want} - {g[0] for g in got})
        only_b = sorted({g[0] for g in got} - {w[0] for w in want})
        errs.append(
            "buildchk.tsv manifest rows differ from hooks.tsv "
            f"(missing {only_h[:5]}, stale {only_b[:5]}); rerun tools/gen_buildchk.py"
        )
    else:
        for w, g in zip(want, got, strict=True):
            if len(w[3]) != len(g[3]) or any(
                b not in (h, "??") for h, b in zip(w[3], g[3], strict=True)
            ):
                errs.append(
                    f"buildchk.tsv pattern of {w[0]} differs from hooks.tsv; rerun tools/gen_buildchk.py"
                )
    inc = [
        m.groups()
        for m in (
            BUILDCHK_INC_ROW.match(ln.rstrip("\r")) for ln in inc_text.split("\n")
        )
        if m
    ]
    if [(n, int(a, 16), p, t == "true") for n, a, p, t in inc] != [
        (r[0], int(r[2], 16), r[4], r[3].startswith("manifest:")) for r in bc
    ]:
        errs.append(
            "s2x_buildchk_tab.inc differs from buildchk.tsv; rerun tools/gen_buildchk.py"
        )
    # kBcTs is a hex literal; kBcBuild is whatever build tag the manifest carries.
    for const, key, rx in (
        ("kBcTs", "ts", r"\bkBcTs = 0x([0-9a-f]+);"),
        ("kBcBuild", "build", r'\bkBcBuild\[\] = "([^"]*)";'),
    ):
        m = re.search(rx, inc_text)
        if bc_head.get(key) and (m is None or m.group(1) != bc_head[key]):
            errs.append(f"s2x_buildchk_tab.inc {const} differs from buildchk.tsv {key}")
    return errs


def check_buildchk_files(data_dir=None, src_dir=None):
    data_dir = data_dir or DATA
    src_dir = src_dir or os.path.join(ROOT, "src")
    texts = []
    for path in (
        os.path.join(data_dir, "hooks.tsv"),
        os.path.join(data_dir, "buildchk.tsv"),
        os.path.join(src_dir, "s2x_buildchk_tab.inc"),
    ):
        try:
            with open(path, encoding="utf-8", newline="") as f:
                texts.append(f.read())
        except OSError as exc:
            return [f"{path}: {exc}"]
    return check_buildchk_tsv(*texts)


def main():
    errs = []
    errs.extend(check_flags_tsv(os.path.join(DATA, "flags.tsv")))
    errs.extend(
        check_flags_doc(os.path.join(DATA, "flags.tsv"), os.path.join(ROOT, "FLAGS.md"))
    )
    errs.extend(check_mc_tags_tsv(os.path.join(DATA, "mc_tags.tsv")))
    errs.extend(check_alternatename_pragmas())
    errs.extend(check_extern_c_decls())
    errs.extend(check_mod_meta_tsv(os.path.join(DATA, "mod_meta.tsv")))
    errs.extend(check_artspawn_tsv(os.path.join(DATA, "s2u_artspawn.tsv")))
    errs.extend(check_detector_tsv(os.path.join(DATA, "s2u_detector.tsv")))
    errs.extend(check_nat_abilities_tsv(os.path.join(DATA, "nat_abilities.tsv")))
    errs.extend(
        check_flags_hc_marks(
            os.path.join(DATA, "flags.tsv"), os.path.join(ROOT, "FLAGS.md")
        )
    )
    errs.extend(
        check_overlay_schema(
            os.path.join(ROOT, "src", "s2x_data.rc"),
            os.path.join(ROOT, "src", "s2x_overlay_logic.h"),
        )
    )
    errs.extend(check_buildchk_files())
    # Add further table and source drift checks here, before the generator checks.
    errs.extend(check_gen_x0_data())
    errs.extend(check_gen_texts())
    errs.extend(check_logfmt_lint())
    if errs:
        for e in errs:
            print(f"FAIL {e}", file=sys.stderr)
        return 1
    print("PASS check_ci_data: all checks ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
