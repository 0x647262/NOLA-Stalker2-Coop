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


def main():
    errs = []
    errs.extend(check_flags_tsv(os.path.join(DATA, "flags.tsv")))
    errs.extend(check_artspawn_tsv(os.path.join(DATA, "s2u_artspawn.tsv")))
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
