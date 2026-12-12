"""Analysis-only C++ static analysis runner (pinned clang-tidy 22.1.8 + opt-in MSVC /analyze).

Never emits .obj/.dll files and never modifies cppbuild/OutFast. Supports:
  - Local 91-TU shadow DB from cppbuild/OutFast/compile_commands.json (default)
  - Synthetic 58-TU offline DB (--ci-offline) for GitHub windows-2022 CI without UE4SS/PolyHook2
  - Incremental --changed [base] mode mapping edited src/*.cpp and src|include headers to TUs
  - Tier-2 --deep checks (Clang Static Analyzer + unchecked-optional-access, advisory)
  - Opt-in --msvc-analyze pass (cl.exe /analyze:only /analyze:WX- /analyze:external-)
"""

from __future__ import annotations

import argparse
import collections
import concurrent.futures
import importlib
import importlib.util
import json
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

REPO = pathlib.Path(__file__).resolve().parent.parent
SRC_DIR = REPO / "src"
INC_DIR = REPO / "include"
DEFAULT_BUILD_DIR = REPO / "cppbuild" / "OutFast"

PINNED_VERSION = "22.1.8"
PINNED_TUPLE = (22, 1, 8)
LOCAL_LLVM_CANDIDATES = (pathlib.Path(r"C:\Program Files\LLVM\bin\clang-tidy.exe"),)

TIER2_CHECKS = (
    "clang-analyzer-core.*,"
    "clang-analyzer-deadcode.DeadStores,"
    "clang-analyzer-cplusplus.*,"
    "bugprone-unchecked-optional-access"
)

# Headers included everywhere or via forced PCH: editing any of these triggers a full sweep in --changed mode.
CORE_HEADERS = frozenset(
    {
        "nola_pch.h",
        "s2x.h",
        "nola_strmap.h",
        "nola_loglevel.h",
        "nola_seh.h",
        "nola_hash.h",
        "nola_diag.h",
    }
)

# TUs that compile cleanly without UE4SS/PolyHook2 when S2M_CONSOLE_PURE is defined.
CONSOLE_PURE_TUS = frozenset({"s2m_throw.cpp", "s2m_wshot.cpp", "s2m_console.cpp"})

# External third-party include prefixes absent on offline CI runners.
_EXT_INC_RE = re.compile(
    r'^\s*#\s*include\s*[<"]'
    r"(?:Unreal/|Mod/|DynamicOutput/|SigScanner/|LuaMadeSimple/|Helpers/|File/|polyhook2/|Zydis/|asmjit/)"
)
_EXT_SYM_RE = re.compile(r"\bx0::hot::Detour\b")
_LOCAL_INC_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"')
_HAS_INC_RE = re.compile(r"^\s*#\s*if\b.*(?:__has_include|S2M_DAMAGE_HAS_DETOUR)")
_PURE_GUARD_RE = re.compile(
    r"^\s*#\s*(?:ifndef\s+S2M_CONSOLE_PURE|if\s+!defined\(\s*S2M_CONSOLE_PURE\s*\))"
)
_IF_RE = re.compile(r"^\s*#\s*if(?:def|ndef)?\b")
_ELSE_RE = re.compile(r"^\s*#\s*(?:else|elif)\b")
_ENDIF_RE = re.compile(r"^\s*#\s*endif\b")
_VER_RE = re.compile(r"LLVM version\s+(\d+)\.(\d+)\.(\d+)")

# MSVC flags stripped from OutFast compile_commands.json for clang-tidy shadow DB.
_STRIP_EXACT = frozenset(
    {
        "/WX",
        "-WX",
        "/Gw",
        "-Gw",
        "/FS",
        "-FS",
        "/Gy",
        "-Gy",
        "/Z7",
        "-Z7",
        "/Zi",
        "-Zi",
        "/Zc:lambda",
        "/Zc:preprocessor",
        "/external:anglebrackets",
        "-external:anglebrackets",
    }
)
_STRIP_PREFIXES = ("/Yc", "/Yu", "/Fp", "/Ob", "/MP", "/w1", "/Fo", "/Fd")

# Flags stripped when running cl.exe /analyze:only directly on shadow commands.
_ANALYZE_STRIP_EXACT = frozenset(
    {"/WX", "-WX", "/FS", "-FS", "/Z7", "-Z7", "/Zi", "-Zi", "/GL", "-GL"}
)
_ANALYZE_STRIP_PREFIXES = ("/Yc", "/Yu", "/Fp", "/Fo", "/Fd", "/MP")


def _norm_key(p: pathlib.Path | str) -> str:
    return os.path.normcase(os.path.realpath(str(p)))


def bootstrap_vs_env() -> None:
    """Import MSVC x64 %INCLUDE%/%PATH% via tests/test_build.py::vs_env()."""
    if os.environ.get("VSCMD_VER") and os.environ.get("INCLUDE"):
        return
    tb_path = REPO / "tests" / "test_build.py"
    spec = importlib.util.spec_from_file_location("_nola_test_build", tb_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {tb_path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    mod.vs_env()


def parse_clang_tidy_version(exe: str) -> tuple[int, int, int] | None:
    try:
        r = subprocess.run(
            [exe, "--version"], capture_output=True, text=True, check=False, timeout=15
        )
    except OSError:
        return None
    m = _VER_RE.search(r.stdout + "\n" + r.stderr)
    if not m:
        return None
    return (int(m.group(1)), int(m.group(2)), int(m.group(3)))


def find_clang_tidy(explicit: str | None = None) -> tuple[str, tuple[int, int, int]]:
    candidates: list[str] = []
    seen_keys: set[str] = set()

    def _add(path: str | pathlib.Path | None) -> None:
        if not path:
            return
        s = str(path)
        key = _norm_key(s)
        if key not in seen_keys:
            seen_keys.add(key)
            candidates.append(s)

    if explicit:
        _add(explicit)
    else:
        try:
            wheel_exe = importlib.import_module("clang_tidy").get_executable(
                "clang-tidy"
            )
        except Exception:
            wheel_exe = None
        if wheel_exe and pathlib.Path(wheel_exe).is_file():
            _add(wheel_exe)
        if sys.executable:
            _add(
                shutil.which(
                    os.path.join(str(pathlib.Path(sys.executable).parent), "clang-tidy")
                )
            )
        for raw_dir in os.environ.get("PATH", "").split(os.pathsep):
            d = raw_dir.strip().strip('"')
            if d:
                _add(shutil.which(os.path.join(d, "clang-tidy")))
        for p in LOCAL_LLVM_CANDIDATES:
            if p.is_file():
                _add(p)

    seen_versions: list[str] = []
    for cand in candidates:
        ver = parse_clang_tidy_version(cand)
        if ver is None:
            continue
        ver_str = ".".join(str(x) for x in ver)
        if ver == PINNED_TUPLE:
            return cand, ver
        seen_versions.append(f"{cand} ({ver_str})")

    found_msg = "; ".join(seen_versions) if seen_versions else "none"
    raise RuntimeError(
        f"clang-tidy {PINNED_VERSION} required (found: {found_msg}). "
        f"Install LLVM {PINNED_VERSION} or run via: uv run --no-project --with clang-tidy=={PINNED_VERSION}"
    )


def _split_win_cmd(cmd: str) -> list[str]:
    """Split a Windows compile_commands.json command string without eating backslashes."""
    tokens = shlex.split(cmd, posix=False)
    out: list[str] = []
    for tok in tokens:
        if len(tok) >= 2 and tok[0] == '"' and tok[-1] == '"':
            tok = tok[1:-1]
        tok = tok.replace(r"\"", '"')
        out.append(tok)
    return out


def _rewrite_for_clang_tidy(cmd: str, repo_root: pathlib.Path) -> list[str]:
    pch_header = str(repo_root / "src" / "nola_pch.h")
    tokens = _split_win_cmd(cmd)
    out: list[str] = []
    for tok in tokens:
        if tok in _STRIP_EXACT:
            continue
        if any(tok.startswith(pfx) for pfx in _STRIP_PREFIXES):
            continue
        if tok in ("/EHsc", "-EHsc"):
            out.append("/EHa")
            continue
        if (tok.startswith("/FI") or tok.startswith("-FI")) and tok.lower().endswith(
            "cmake_pch.hxx"
        ):
            out.append("/FI" + pch_header)
            continue
        out.append(tok)
    return out


def _rewrite_for_msvc_analyze(cmd: str, repo_root: pathlib.Path) -> list[str]:
    pch_header = str(repo_root / "src" / "nola_pch.h")
    tokens = _split_win_cmd(cmd)
    out: list[str] = []
    for i, tok in enumerate(tokens):
        if i == 0:
            out.append(tok)
            continue
        if tok in _ANALYZE_STRIP_EXACT:
            continue
        if any(tok.startswith(pfx) for pfx in _ANALYZE_STRIP_PREFIXES):
            continue
        if (tok.startswith("/FI") or tok.startswith("-FI")) and tok.lower().endswith(
            "cmake_pch.hxx"
        ):
            out.append("/FI" + pch_header)
            continue
        out.append(tok)
    out[1:1] = ["/analyze:only", "/analyze:WX-", "/analyze:external-", "/external:W0"]
    return out


def load_local_repo_entries(build_dir: pathlib.Path) -> list[dict]:
    db_path = build_dir / "compile_commands.json"
    if not db_path.is_file():
        raise RuntimeError(f"missing {db_path}; build OutFast or pass --ci-offline")
    raw = json.loads(db_path.read_text(encoding="utf-8"))
    src_prefix = _norm_key(SRC_DIR) + os.sep
    out: list[dict] = []
    for entry in raw:
        f = entry.get("file", "")
        if not f.lower().endswith(".cpp"):
            continue
        if not _norm_key(f).startswith(src_prefix):
            continue
        cmd = entry.get("command", "")
        if not cmd:
            args = entry.get("arguments", [])
            cmd = " ".join(args)
        first = _split_win_cmd(cmd)[0].lower() if cmd else ""
        if not (first.endswith("cl.exe") or first == "cl"):
            continue
        out.append(entry)
    return out


def _scan_file_includes(
    path: pathlib.Path, assume_console_pure: bool = False
) -> tuple[bool, list[str]]:
    """Return (requires_external_headers, local_includes) respecting __has_include and S2M_CONSOLE_PURE."""
    needs_ext = False
    locals_found: list[str] = []
    skip_stack: list[bool] = []
    text = path.read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        if _IF_RE.match(line):
            skip = (
                any(skip_stack)
                or bool(_HAS_INC_RE.match(line))
                or (assume_console_pure and bool(_PURE_GUARD_RE.match(line)))
            )
            skip_stack.append(skip)
            continue
        if _ELSE_RE.match(line) and skip_stack:
            if not any(skip_stack[:-1]):
                skip_stack[-1] = not skip_stack[-1]
            continue
        if _ENDIF_RE.match(line) and skip_stack:
            skip_stack.pop()
            continue
        if any(skip_stack):
            continue
        code_line = line.split("//", 1)[0]
        if _EXT_INC_RE.match(line) or _EXT_SYM_RE.search(code_line):
            needs_ext = True
        m = _LOCAL_INC_RE.match(line)
        if m:
            locals_found.append(m.group(1))
    return needs_ext, locals_found


def discover_offline_tus() -> tuple[
    list[tuple[pathlib.Path, bool]], list[pathlib.Path]
]:
    """Return ([(src_cpp_path, needs_console_pure), ...], [logic_h_paths])."""
    cache: dict[tuple[str, bool], bool] = {}

    def requires_ext(p: pathlib.Path, console_pure: bool, visiting: set[str]) -> bool:
        key = (_norm_key(p), console_pure)
        if key in cache:
            return cache[key]
        if key[0] in visiting:
            return False
        visiting.add(key[0])
        needs_ext, locals_found = _scan_file_includes(
            p, assume_console_pure=console_pure
        )
        if not needs_ext:
            for rel in locals_found:
                for base in (p.parent, SRC_DIR, INC_DIR):
                    cand = base / rel
                    if cand.is_file():
                        if requires_ext(cand, console_pure, visiting):
                            needs_ext = True
                        break
                if needs_ext:
                    break
        visiting.remove(key[0])
        cache[key] = needs_ext
        return needs_ext

    cpps: list[tuple[pathlib.Path, bool]] = []
    for p in sorted(SRC_DIR.glob("*.cpp")):
        pure_flag = p.name.lower() in CONSOLE_PURE_TUS
        if not requires_ext(p, pure_flag, set()):
            cpps.append((p, pure_flag))

    logics: list[pathlib.Path] = []
    for p in sorted(SRC_DIR.glob("*_logic.h")):
        if not requires_ext(p, True, set()):
            logics.append(p)
    return cpps, logics


def build_offline_db(
    shadow_dir: pathlib.Path,
) -> tuple[list[dict], pathlib.Path, list[pathlib.Path]]:
    cpps, logics = discover_offline_tus()
    cl_exe = shutil.which("cl.exe") or "cl.exe"
    pch_header = str(SRC_DIR / "nola_pch.h")

    base_args = [
        cl_exe,
        "/nologo",
        "/TP",
        "/DNOMINMAX",
        "/DWIN32_LEAN_AND_MEAN",
        "/DNOLA_TEXT_EXTERN",
        "/DS2X_DEVCMD",
        "/DS2X_FR",
        f"/I{SRC_DIR}",
        f"/I{INC_DIR}",
        f"/FI{pch_header}",
        "/EHa",
        "/utf-8",
        "/Zc:__cplusplus",
        "/W4",
        "/permissive-",
        "/arch:AVX2",
        "-std:c++latest",
        "-MD",
    ]

    entries: list[dict] = []
    for cpp, needs_console_pure in cpps:
        args = list(base_args)
        if needs_console_pure:
            args.append("/DS2M_CONSOLE_PURE")
        args.extend(["-c", str(cpp)])
        entries.append({"directory": str(REPO), "arguments": args, "file": str(cpp)})

    driver = shadow_dir / "_nola_logic_driver.cpp"
    driver_lines = [f'#include "{h.name}"' for h in logics]
    driver.write_text("\n".join(driver_lines) + "\n", encoding="utf-8")
    driver_args = list(base_args) + ["/DS2M_CONSOLE_PURE", "-c", str(driver)]
    entries.append(
        {"directory": str(REPO), "arguments": driver_args, "file": str(driver)}
    )

    (shadow_dir / "compile_commands.json").write_text(
        json.dumps(entries, indent=2), encoding="utf-8"
    )
    return entries, driver, logics


def build_local_shadow_db(
    build_dir: pathlib.Path, shadow_dir: pathlib.Path
) -> list[dict]:
    raw_entries = load_local_repo_entries(build_dir)
    entries: list[dict] = []
    for e in raw_entries:
        cmd = e.get("command", "") or " ".join(e.get("arguments", []))
        args = _rewrite_for_clang_tidy(cmd, REPO)
        entries.append(
            {
                "directory": e.get("directory", str(build_dir)),
                "arguments": args,
                "file": str(pathlib.Path(e["file"]).resolve()),
            }
        )
    (shadow_dir / "compile_commands.json").write_text(
        json.dumps(entries, indent=2), encoding="utf-8"
    )
    return entries


def build_reverse_include_graph() -> dict[str, set[str]]:
    """Map normalized header/inc path -> set of normalized files in src/ or include/ that include it."""
    rev: dict[str, set[str]] = collections.defaultdict(set)
    for root in (SRC_DIR, INC_DIR):
        if not root.is_dir():
            continue
        for p in root.iterdir():
            if not p.is_file() or p.suffix.lower() not in (
                ".cpp",
                ".h",
                ".hpp",
                ".inc",
            ):
                continue
            src_key = _norm_key(p)
            text = p.read_text(encoding="utf-8", errors="replace")
            for line in text.splitlines():
                m = _LOCAL_INC_RE.match(line)
                if not m:
                    continue
                rel = m.group(1)
                for base in (p.parent, SRC_DIR, INC_DIR):
                    cand = base / rel
                    if cand.is_file():
                        rev[_norm_key(cand)].add(src_key)
                        break
    return rev


def git_changed_files(base: str | None) -> list[pathlib.Path]:
    paths: set[pathlib.Path] = set()
    cmds: list[list[str]] = []
    if base:
        cmds.append(["git", "diff", "--name-only", f"{base}...HEAD"])
    cmds.append(["git", "diff", "--name-only", "HEAD"])
    cmds.append(["git", "ls-files", "--others", "--exclude-standard", "src", "include"])
    for cmd in cmds:
        r = subprocess.run(cmd, cwd=REPO, capture_output=True, text=True, check=False)
        if r.returncode != 0:
            continue
        for line in r.stdout.splitlines():
            line = line.strip()
            if not line:
                continue
            p = (REPO / line).resolve()
            if p.is_file():
                paths.add(p)
    return sorted(paths)


def select_changed_tus(
    changed_files: list[pathlib.Path],
    db_files: list[pathlib.Path],
    logic_driver: pathlib.Path | None = None,
    logic_headers: list[pathlib.Path] | None = None,
) -> tuple[list[pathlib.Path], bool]:
    """Resolve edited C++ sources/headers to TUs in db_files. Returns (selected_tus, saw_cpp_changes)."""
    src_pfx = _norm_key(SRC_DIR) + os.sep
    inc_pfx = _norm_key(INC_DIR) + os.sep
    cpp_changed = [
        p
        for p in changed_files
        if (_norm_key(p).startswith(src_pfx) or _norm_key(p).startswith(inc_pfx))
        and p.suffix.lower() in (".cpp", ".h", ".hpp", ".inc")
    ]
    if not cpp_changed:
        return [], False

    for p in cpp_changed:
        if p.name.lower() in CORE_HEADERS:
            return list(db_files), True

    db_by_key = {_norm_key(p): p for p in db_files}
    logic_keys = {_norm_key(h) for h in (logic_headers or [])}
    rev = build_reverse_include_graph()

    selected: dict[str, pathlib.Path] = {}
    for p in cpp_changed:
        k = _norm_key(p)
        if k in db_by_key:
            selected[k] = db_by_key[k]
        if p.suffix.lower() in (".h", ".hpp", ".inc"):
            queue = collections.deque([k])
            seen = {k}
            while queue:
                cur = queue.popleft()
                if cur in db_by_key:
                    selected[cur] = db_by_key[cur]
                if logic_driver is not None and cur in logic_keys:
                    selected[_norm_key(logic_driver)] = logic_driver
                for parent in rev.get(cur, ()):
                    if parent not in seen:
                        seen.add(parent)
                        queue.append(parent)
    return [selected[k] for k in sorted(selected)], True


def _header_filter_regex(repo_root: pathlib.Path) -> str:
    escaped = re.escape(str(repo_root.resolve()).replace("\\", "/")).replace(
        "/", r"[/\\]"
    )
    return rf"^{escaped}[/\\](src|include)[/\\]"


def run_one_clang_tidy(
    exe: str,
    shadow_dir: pathlib.Path,
    tu: pathlib.Path,
    header_filter: str,
    ms_compat: str,
    deep: bool,
    werror: bool,
) -> tuple[pathlib.Path, int, str]:
    cmd = [
        exe,
        "-p",
        str(shadow_dir),
        f"--config-file={REPO / '.clang-tidy'}",
        f"--header-filter={header_filter}",
        f"--extra-arg=-fms-compatibility-version={ms_compat}",
        "--extra-arg=-U__clang_analyzer__",
        "--extra-arg=-Wno-unknown-pragmas",
        "--extra-arg=-Wno-microsoft-exception-spec",
    ]
    if deep:
        cmd.append(f"--checks={TIER2_CHECKS}")
    if werror:
        cmd.append("--warnings-as-errors=*")
    cmd.append(str(tu))
    r = subprocess.run(cmd, cwd=REPO, capture_output=True, text=True, check=False)
    combined = (r.stdout or "") + (("\n" + r.stderr) if r.stderr else "")
    return tu, r.returncode, combined.strip()


def run_msvc_analyze(
    entries: list[dict],
    selected_keys: set[str],
    jobs: int,
    raw_local: bool,
    shadow_dir: pathlib.Path,
) -> int:
    work = [e for e in entries if _norm_key(e["file"]) in selected_keys]
    if not work:
        print("msvc-analyze: 0 TUs selected")
        return 0
    t0 = time.monotonic()

    def _run(entry: dict) -> tuple[str, int, str]:
        if raw_local:
            cmd = entry.get("command", "") or " ".join(entry.get("arguments", []))
            argv = _rewrite_for_msvc_analyze(cmd, REPO)
        else:
            argv = list(entry["arguments"])
            argv[1:1] = [
                "/analyze:only",
                "/analyze:WX-",
                "/analyze:external-",
                "/external:W0",
            ]
        log_xml = (
            shadow_dir / f"{pathlib.Path(entry['file']).stem}.nativecodeanalysis.xml"
        )
        argv.insert(1, f"/analyze:log{log_xml}")
        cwd = entry.get("directory", str(REPO))
        r = subprocess.run(argv, cwd=cwd, capture_output=True, text=True, check=False)
        out = ((r.stdout or "") + "\n" + (r.stderr or "")).strip()
        return entry["file"], r.returncode, out

    warns = 0
    errors = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        for fpath, rc, out in ex.map(_run, work):
            lines = [
                ln
                for ln in out.splitlines()
                if ": warning C" in ln or ": error C" in ln
            ]
            if lines:
                rel = os.path.relpath(fpath, REPO)
                print(f"--- {rel} ({len(lines)} finding(s)) ---")
                for ln in lines:
                    print(ln)
                    if ": warning C" in ln:
                        warns += 1
                    elif ": error C" in ln:
                        errors += 1
            if rc != 0:
                errors += 1
                if not lines:
                    print(f"ERROR msvc-analyze rc={rc} on {fpath}:\n{out}")
    dt = time.monotonic() - t0
    print(
        f"msvc-analyze: tus={len(work)} warnings={warns} errors={errors} wall={dt:.1f}s"
    )
    return 1 if errors else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Run pinned clang-tidy or opt-in MSVC /analyze on NOLA C++ TUs."
    )
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument(
        "--changed",
        nargs="?",
        const="",
        default=None,
        metavar="BASE",
        help="Analyze changed src/*.cpp and TUs importing changed headers (optional git base ref)",
    )
    mode.add_argument(
        "--all", action="store_true", help="Analyze every TU in the active database"
    )
    ap.add_argument(
        "--files", nargs="+", default=None, help="Explicit src/*.cpp files to analyze"
    )
    ap.add_argument(
        "--ci-offline",
        action="store_true",
        help="Use synthetic 58-TU offline DB (no UE4SS/PolyHook2)",
    )
    ap.add_argument(
        "--deep",
        action="store_true",
        help="Add Tier-2 CSA + unchecked-optional-access (advisory)",
    )
    ap.add_argument(
        "--msvc-analyze",
        action="store_true",
        help="Run opt-in MSVC cl.exe /analyze:only instead of clang-tidy",
    )
    ap.add_argument(
        "--werror",
        action="store_true",
        help="Treat warnings as errors even under --deep",
    )
    ap.add_argument(
        "--build-dir",
        default=str(DEFAULT_BUILD_DIR),
        help="OutFast build dir with compile_commands.json",
    )
    ap.add_argument("--clang-tidy", default=None, help="Explicit clang-tidy.exe path")
    ap.add_argument(
        "--ms-compat",
        default="19.40",
        help="Clang -fms-compatibility-version (default 19.40)",
    )
    ap.add_argument(
        "--jobs",
        type=int,
        default=max(1, min(8, os.cpu_count() or 4)),
        help="Parallel workers",
    )
    args = ap.parse_args(argv)

    if args.changed is None and not args.all and not args.files:
        args.all = True
    if os.environ.get("NOLA_ANALYZE") == "1":
        args.msvc_analyze = True

    bootstrap_vs_env()

    exe = ""
    ver_str = ""
    if not args.msvc_analyze:
        exe, ver = find_clang_tidy(args.clang_tidy)
        ver_str = ".".join(str(x) for x in ver)

    with tempfile.TemporaryDirectory(prefix="nola_tidy_") as tmp:
        shadow_dir = pathlib.Path(tmp)
        logic_driver: pathlib.Path | None = None
        logic_headers: list[pathlib.Path] | None = None

        if args.ci_offline:
            entries, logic_driver, logic_headers = build_offline_db(shadow_dir)
            min_tus = 58
        else:
            build_dir = pathlib.Path(args.build_dir)
            entries = build_local_shadow_db(build_dir, shadow_dir)
            min_tus = 91

        if len(entries) < min_tus:
            print(
                f"FAIL: expected >= {min_tus} TUs in {'ci-offline' if args.ci_offline else 'local'} DB, got {len(entries)}",
                file=sys.stderr,
            )
            return 2

        db_files = [pathlib.Path(e["file"]) for e in entries]
        if args.files:
            want_keys = {
                _norm_key(REPO / f if not os.path.isabs(f) else f) for f in args.files
            }
            selected = [p for p in db_files if _norm_key(p) in want_keys]
            if not selected:
                print(
                    f"FAIL: none of --files matched active DB ({len(db_files)} TUs)",
                    file=sys.stderr,
                )
                return 2
        elif args.changed is not None:
            changed = git_changed_files(args.changed or None)
            selected, saw_cpp = select_changed_tus(
                changed, db_files, logic_driver, logic_headers
            )
            if not saw_cpp:
                print(
                    "clang-tidy: 0 C++ files changed under src/ or include/; nothing to analyze"
                )
                return 0
            if not selected:
                if args.ci_offline:
                    print(
                        "clang-tidy: changed C++ files require UE4SS/PolyHook2 (outside offline DB); 0 offline TUs matched"
                    )
                    return 0
                print(
                    "FAIL: changed C++ files matched 0 TUs in local compile_commands.json (rebuild OutFast?)",
                    file=sys.stderr,
                )
                return 2
        else:
            selected = db_files

        if args.msvc_analyze:
            raw_entries = (
                load_local_repo_entries(pathlib.Path(args.build_dir))
                if not args.ci_offline
                else entries
            )
            return run_msvc_analyze(
                raw_entries,
                {_norm_key(p) for p in selected},
                args.jobs,
                not args.ci_offline,
                shadow_dir,
            )

        header_filter = _header_filter_regex(REPO)
        werror = (not args.deep) or args.werror
        t0 = time.monotonic()
        diag_re = re.compile(r":\d+:\d+:\s+(warning|error):\s+")
        total_warns = 0
        total_errs = 0
        failed_tus = 0

        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as ex:
            futs = [
                ex.submit(
                    run_one_clang_tidy,
                    exe,
                    shadow_dir,
                    tu,
                    header_filter,
                    args.ms_compat,
                    args.deep,
                    werror,
                )
                for tu in selected
            ]
            for fut in concurrent.futures.as_completed(futs):
                tu, rc, out = fut.result()
                diag_lines = [ln for ln in out.splitlines() if diag_re.search(ln)]
                tu_w = sum(1 for ln in diag_lines if ": warning:" in ln)
                tu_e = sum(1 for ln in diag_lines if ": error:" in ln)
                total_warns += tu_w
                total_errs += tu_e
                if rc != 0 or diag_lines:
                    rel = (
                        os.path.relpath(tu, REPO)
                        if _norm_key(tu).startswith(_norm_key(REPO))
                        else tu.name
                    )
                    print(f"=== {rel} (rc={rc}, warnings={tu_w}, errors={tu_e}) ===")
                    print(out)
                if rc != 0:
                    failed_tus += 1

        dt = time.monotonic() - t0
        tier = "tier2-deep" if args.deep else "tier1"
        db_kind = "ci-offline" if args.ci_offline else "local-shadow"
        print(
            f"clang-tidy {ver_str} [{db_kind}/{tier}]: "
            f"analyzed={len(selected)}/{len(db_files)} warnings={total_warns} errors={total_errs} "
            f"failed_tus={failed_tus} wall={dt:.1f}s"
        )
        return (
            1
            if (failed_tus > 0 or (werror and (total_warns > 0 or total_errs > 0)))
            else 0
        )


if __name__ == "__main__":
    sys.exit(main())
