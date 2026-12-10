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

FLAGS_COLS = ("key", "type", "default", "role_host", "role_client", "scope", "hc")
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
S2FAKE_MC_TAGS_COLS = ("tag", "module", "from", "scope", "relay", "rule", "lane")
HEX32_RE = re.compile(r"^[0-9A-F]{32}$")


def check_flags_tsv(path):
    if not os.path.isfile(path):
        return ["missing %s" % path]
    raw = open(path, encoding="utf-8", newline="").read()
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    if not lines:
        return ["%s is empty" % path]
    head = tuple(lines[0].split("\t"))
    if head != FLAGS_COLS:
        return ["%s header %s, expected %s" % (path, head, FLAGS_COLS)]
    if len(lines) < 2:
        return ["%s has no data rows" % path]
    errs = []
    seen = set()
    prev_key = None
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 7:
            errs.append("%s:%d expected 7 columns, got %d" % (path, lineno, len(cols)))
            continue
        key, typ, default, role_host, role_client, scope, hc = cols
        if not key:
            errs.append("%s:%d empty key" % (path, lineno))
            continue
        if key in seen:
            errs.append("%s:%d duplicate key %r" % (path, lineno, key))
        seen.add(key)
        if prev_key is not None and key < prev_key:
            errs.append(
                "%s:%d keys not sorted (%r after %r)" % (path, lineno, key, prev_key)
            )
        prev_key = key
        if typ not in ("i", "f", "s"):
            errs.append("%s:%d invalid type %r for %s" % (path, lineno, typ, key))
            continue
        if scope not in FLAGS_SCOPES:
            errs.append("%s:%d invalid scope %r for %s" % (path, lineno, scope, key))
        if hc not in ("0", "1"):
            errs.append("%s:%d invalid hc %r for %s" % (path, lineno, hc, key))
        for colname, val in (
            ("default", default),
            ("role_host", role_host),
            ("role_client", role_client),
        ):
            if val == "":
                if colname == "default" and typ in ("i", "f"):
                    errs.append(
                        "%s:%d empty numeric default for %s (%s)"
                        % (path, lineno, key, typ)
                    )
                continue
            if typ == "i":
                try:
                    int(val)
                except ValueError:
                    errs.append(
                        "%s:%d invalid int in %s=%r for %s"
                        % (path, lineno, colname, val, key)
                    )
            elif typ == "f":
                try:
                    fv = float(val)
                    if not math.isfinite(fv):
                        errs.append(
                            "%s:%d non-finite float in %s=%r for %s"
                            % (path, lineno, colname, val, key)
                        )
                except ValueError:
                    errs.append(
                        "%s:%d invalid float in %s=%r for %s"
                        % (path, lineno, colname, val, key)
                    )
    if not errs:
        print("PASS flags.tsv: %d rows valid, sorted, unique" % (len(lines) - 1))
    return errs


def check_artspawn_tsv(path):
    if not os.path.isfile(path):
        return ["missing %s" % path]
    raw = open(path, encoding="utf-8", newline="").read()
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    if not lines:
        return ["%s is empty" % path]
    head = tuple(lines[0].split("\t"))
    if head != ARTSPAWN_COLS:
        return ["%s header %s, expected %s" % (path, head, ARTSPAWN_COLS)]
    if len(lines) < 2:
        return ["%s has no data rows" % path]
    errs = []
    seen = set()
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 6:
            errs.append("%s:%d expected 6 columns, got %d" % (path, lineno, len(cols)))
            continue
        sid, proto, x, y, z, onstart = cols
        if not HEX32_RE.match(sid):
            errs.append("%s:%d invalid sid %r" % (path, lineno, sid))
        if sid in seen:
            errs.append("%s:%d duplicate sid %r" % (path, lineno, sid))
        seen.add(sid)
        if not proto:
            errs.append("%s:%d empty proto for %s" % (path, lineno, sid))
        for axis, val in (("x", x), ("y", y), ("z", z)):
            try:
                fv = float(val)
                if not math.isfinite(fv):
                    errs.append(
                        "%s:%d non-finite %s=%r for %s" % (path, lineno, axis, val, sid)
                    )
            except ValueError:
                errs.append(
                    "%s:%d invalid float %s=%r for %s" % (path, lineno, axis, val, sid)
                )
        if onstart not in ("true", "false"):
            errs.append(
                "%s:%d invalid onstart %r for %s" % (path, lineno, onstart, sid)
            )
    if not errs:
        print("PASS s2u_artspawn.tsv: %d unique valid rows" % (len(lines) - 1))
    return errs


def check_detector_tsv(path):
    if not os.path.isfile(path):
        return ["missing %s" % path]
    raw = open(path, encoding="utf-8", newline="").read()
    lines = [l.rstrip("\r") for l in raw.split("\n") if l.strip()]
    if not lines:
        return ["%s is empty" % path]
    head = tuple(lines[0].split("\t"))
    if head != DETECTOR_COLS:
        return ["%s header %s, expected %s" % (path, head, DETECTOR_COLS)]
    if len(lines) < 2:
        return ["%s has no data rows" % path]
    errs = []
    seen = set()
    for lineno, line in enumerate(lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 5:
            errs.append("%s:%d expected 5 columns, got %d" % (path, lineno, len(cols)))
            continue
        sid, det_type, work_rad, show_rad, min_rad = cols
        if not sid:
            errs.append("%s:%d empty sid" % (path, lineno))
            continue
        if sid in seen:
            errs.append("%s:%d duplicate sid %r" % (path, lineno, sid))
        seen.add(sid)
        if not det_type:
            errs.append("%s:%d empty detector_type for %s" % (path, lineno, sid))
        for colname, val in (
            ("work_radius", work_rad),
            ("show_radius", show_rad),
            ("min_detect_radius", min_rad),
        ):
            if val.endswith(("f", "F")):
                errs.append(
                    "%s:%d unstripped float suffix in %s=%r for %s"
                    % (path, lineno, colname, val, sid)
                )
                continue
            try:
                fv = float(val)
                if not math.isfinite(fv) or fv < 0:
                    errs.append(
                        "%s:%d invalid %s=%r for %s" % (path, lineno, colname, val, sid)
                    )
            except ValueError:
                errs.append(
                    "%s:%d invalid float %s=%r for %s"
                    % (path, lineno, colname, val, sid)
                )
    if not errs:
        print("PASS s2u_detector.tsv: %d unique valid rows" % (len(lines) - 1))
    return errs


def check_mc_tags_tsv(d1_path, s2fake_path):
    if not os.path.isfile(d1_path):
        return ["missing %s" % d1_path]
    if not os.path.isfile(s2fake_path):
        return ["missing %s" % s2fake_path]
    errs = []

    d1_raw = open(d1_path, encoding="utf-8", newline="").read()
    d1_lines = [ln.rstrip("\r") for ln in d1_raw.split("\n") if ln.strip()]
    if not d1_lines:
        return ["%s is empty" % d1_path]
    if tuple(d1_lines[0].split("\t")) != MC_TAGS_COLS:
        return [
            "%s header %s, expected %s"
            % (d1_path, tuple(d1_lines[0].split("\t")), MC_TAGS_COLS)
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
            errs.append(
                "%s:%d expected 4 columns, got %d" % (d1_path, lineno, len(cols))
            )
            continue
        k1, k2, typ, val = cols
        if len(k1) < 2 or not k1.startswith("s"):
            errs.append("%s:%d invalid k1 %r" % (d1_path, lineno, k1))
            continue
        tag = k1[1:]
        if k2 not in expected_types:
            errs.append("%s:%d unexpected k2 %r for %s" % (d1_path, lineno, k2, tag))
            continue
        if typ != expected_types[k2]:
            errs.append(
                "%s:%d type %r != %r for %s.%s"
                % (d1_path, lineno, typ, expected_types[k2], tag, k2)
            )
        ent = d1_tags.setdefault(tag, {})
        if k2 in ent:
            errs.append("%s:%d duplicate %s.%s" % (d1_path, lineno, tag, k2))
        ent[k2] = val

    s2_raw = open(s2fake_path, encoding="utf-8", newline="").read()
    s2_lines = [ln.rstrip("\r") for ln in s2_raw.split("\n") if ln.strip()]
    if not s2_lines:
        return errs + ["%s is empty" % s2fake_path]
    if tuple(s2_lines[0].split("\t")) != S2FAKE_MC_TAGS_COLS:
        return errs + [
            "%s header %s, expected %s"
            % (s2fake_path, tuple(s2_lines[0].split("\t")), S2FAKE_MC_TAGS_COLS)
        ]

    s2_tags = {}
    for lineno, line in enumerate(s2_lines[1:], 2):
        cols = line.split("\t")
        if len(cols) != 7:
            errs.append(
                "%s:%d expected 7 columns, got %d" % (s2fake_path, lineno, len(cols))
            )
            continue
        tag, mod, frm, scope, relay, rule, lane = cols
        if not tag or tag in s2_tags:
            errs.append("%s:%d empty or duplicate tag %r" % (s2fake_path, lineno, tag))
            continue
        s2_tags[tag] = {
            "smodule": mod,
            "sfrom": frm,
            "sscope": scope,
            "srelay": relay,
            "srule": rule,
            "slane": lane,
        }

    if set(d1_tags.keys()) != set(s2_tags.keys()):
        only_d1 = sorted(set(d1_tags.keys()) - set(s2_tags.keys()))
        only_s2 = sorted(set(s2_tags.keys()) - set(d1_tags.keys()))
        errs.append(
            "mc_tags.tsv vs s2fake tag mismatch: only_d1=%s only_s2=%s"
            % (only_d1, only_s2)
        )

    for tag, ent in sorted(d1_tags.items()):
        missing_cols = sorted(set(expected_types.keys()) - set(ent.keys()))
        if missing_cols:
            errs.append("mc_tags.tsv %s missing columns: %s" % (tag, missing_cols))
            continue
        if tag in s2_tags and ent != s2_tags[tag]:
            errs.append(
                "mc_tags.tsv vs s2fake mismatch for %s: %r != %r"
                % (tag, ent, s2_tags[tag])
            )
        if ent["sfrom"] not in ("both", "host", "client"):
            errs.append("mc_tags.tsv %s invalid sfrom %r" % (tag, ent["sfrom"]))
        if ent["sscope"] not in ("peer", "host", "personal"):
            errs.append("mc_tags.tsv %s invalid sscope %r" % (tag, ent["sscope"]))
        if ent["srelay"] not in ("0", "1"):
            errs.append("mc_tags.tsv %s invalid srelay %r" % (tag, ent["srelay"]))
        if ent["slane"] not in ("0", "1", "2"):
            errs.append("mc_tags.tsv %s invalid slane %r" % (tag, ent["slane"]))
        if ent["srelay"] == "1" and ent["sfrom"] != "both":
            errs.append(
                "mc_tags.tsv %s has srelay=1 but sfrom=%r (must be 'both')"
                % (tag, ent["sfrom"])
            )

    if "GT" in d1_tags:
        gt = d1_tags["GT"]
        if gt.get("srelay") != "0" or gt.get("sfrom") != "host":
            errs.append("mc_tags.tsv GT must be host-only (srelay=0, sfrom=host)")

    for tag in ("H", "CK", "CR", "ND", "TH", "RVA", "Dv", "DB"):
        if tag not in d1_tags or d1_tags[tag].get("slane") != "0":
            errs.append("mc_tags.tsv %s must have slane=0" % tag)
    if "VS" not in d1_tags or d1_tags["VS"].get("slane") != "2":
        errs.append("mc_tags.tsv VS must have slane=2")

    nr_tags = {"AS", "AK", "RS"}
    bridge_path = os.path.join(ROOT, "src", "s2x_bridge.cpp")
    if os.path.isfile(bridge_path):
        bridge_src = open(bridge_path, encoding="utf-8", errors="replace").read()
        m_nr = re.search(r"bool\s+nr_tag\s*\([^)]*\)\s*\{(.*?)\n\}", bridge_src, re.S)
        if m_nr:
            for tm in re.finditer(r'"([A-Z0-9_@]+)"', m_nr.group(1)):
                tname = tm.group(1)
                if tname != "DR":
                    nr_tags.add(tname)
    for tag in sorted(nr_tags):
        if tag not in d1_tags or d1_tags[tag].get("slane") != "1":
            errs.append("mc_tags.tsv nr_tag/netrel %s must have slane=1" % tag)

    src_dir = os.path.join(ROOT, "src")
    src_tags = set()
    for fn in sorted(os.listdir(src_dir)):
        if not (fn.endswith(".cpp") or fn.endswith(".inc")):
            continue
        src = open(os.path.join(src_dir, fn), encoding="utf-8", errors="replace").read()
        for m in re.finditer(r'own_tag(?:_view|_hub)?\s*\([^,]+,\s*"([^"]+)"', src):
            src_tags.add(m.group(1))
        for m in re.finditer(
            r"for\s*\(\s*(?:const\s+)?char\s*\*\s*\w+\s*:\s*\{([^}]+)\}\s*\)[^\n]*\n[^\n]*own_tag",
            src,
        ):
            for tm in re.finditer(r'"([^"]+)"', m.group(1)):
                src_tags.add(tm.group(1))
    missing_src = sorted(src_tags - set(d1_tags.keys()))
    if missing_src:
        errs.append("mc_tags.tsv missing own_tag* tags from src/: %s" % missing_src)

    if not errs:
        print(
            "PASS mc_tags.tsv: %d tags valid, s2fake parity ok, %d src own_tag* covered"
            % (len(d1_tags), len(src_tags))
        )
    return errs


def check_gen_x0_data():
    script = os.path.join(TOOLS, "gen_x0_data.py")
    r = subprocess.run(
        [sys.executable, "-I", script, "--check"], capture_output=True, text=True
    )
    if r.stdout.strip():
        print(r.stdout.strip())
    if r.returncode != 0:
        msg = (r.stderr or r.stdout).strip() or ("exit %d" % r.returncode)
        return ["gen_x0_data.py --check failed: %s" % msg]
    return []


def check_gen_texts():
    script = os.path.join(TOOLS, "gen_texts.py")
    r = subprocess.run(
        [sys.executable, "-I", script, "--check"], capture_output=True, text=True
    )
    if r.stdout.strip():
        print(r.stdout.strip())
    if r.returncode != 0:
        msg = (r.stderr or r.stdout).strip() or ("exit %d" % r.returncode)
        return ["gen_texts.py --check failed: %s" % msg]
    return []


def check_logfmt_lint():
    script = os.path.join(TOOLS, "log_audit.py")
    spec = importlib.util.spec_from_file_location("log_audit", script)
    if spec is None or spec.loader is None:
        return ["unable to load %s" % script]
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
            errs.append(
                "logfmt %s:%d [%s:%s] %s"
                % (rel, v.lineno, v.kind, v.detail, v.line[:120])
            )
    if not errs:
        print(
            "PASS logfmt_lint: %d .expect files, %d LOG lines valid"
            % (len(files), checked_lines)
        )
    return errs


def check_mod_meta_tsv(path):
    if not os.path.isfile(path):
        return ["missing %s" % path]
    raw = open(path, encoding="utf-8", newline="").read()
    errs = []
    seen = set()
    rows = 0
    for lineno, raw_line in enumerate(raw.split("\n"), 1):
        line = raw_line.rstrip("\r")
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) not in (3, 4):
            errs.append(
                "%s:%d expected 3-4 columns, got %d" % (path, lineno, len(cols))
            )
            continue
        kind, target, mode = cols[0], cols[1], cols[2]
        if kind == "subsystem":
            if mode not in ("player", "world"):
                errs.append("%s:%d invalid subsystem mode %r" % (path, lineno, mode))
        elif kind == "quest":
            if mode not in ("host_only", "mirror", "local"):
                errs.append("%s:%d invalid quest mode %r" % (path, lineno, mode))
        else:
            errs.append("%s:%d invalid kind %r" % (path, lineno, kind))
            continue
        if not target:
            errs.append("%s:%d empty target" % (path, lineno))
            continue
        key = (kind, target)
        if key in seen:
            errs.append("%s:%d duplicate %r" % (path, lineno, key))
        seen.add(key)
        rows += 1
    if not errs:
        print("PASS mod_meta.tsv: %d rows valid" % rows)
    return errs


def main():
    errs = []
    errs.extend(check_flags_tsv(os.path.join(DATA, "flags.tsv")))
    errs.extend(
        check_mc_tags_tsv(
            os.path.join(DATA, "mc_tags.tsv"),
            os.path.join(ROOT, "modwork", "s2coop", "tools", "s2fake", "mc_tags.tsv"),
        )
    )
    errs.extend(check_mod_meta_tsv(os.path.join(DATA, "mod_meta.tsv")))
    errs.extend(check_artspawn_tsv(os.path.join(DATA, "s2u_artspawn.tsv")))
    errs.extend(check_detector_tsv(os.path.join(DATA, "s2u_detector.tsv")))
    errs.extend(check_gen_x0_data())
    errs.extend(check_gen_texts())
    errs.extend(check_logfmt_lint())
    if errs:
        for e in errs:
            print("FAIL %s" % e, file=sys.stderr)
        return 1
    print("PASS check_ci_data: all checks ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
