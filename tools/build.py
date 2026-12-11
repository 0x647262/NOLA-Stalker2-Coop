#!/usr/bin/env python3
"""Unified Windows build entrypoint for NolaNative and UE4SS caches.

Replaces cppbuild/build.bat, tools/ue4ss_env.bat, tools/nola_build_fast.bat,
tools/nola_build_cached.bat, and tools/ue4ss_cache_build.bat with dynamic
Visual Studio (vswhere), CMake, Ninja, Rust, and RE-UE4SS discovery.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent

DEFAULT_CONFIG = "Game__Shipping__Win64"
FAST_CXX_FLAGS = "/DWIN32 /D_WINDOWS /EHsc /utf-8 /Zc:__cplusplus /w14477"
FAST_CFG_FLAGS = (
    "/W3 /wd4005 /wd4251 /wd4068 /Zc:inline /Zc:strictStrings /Gy /Gw "
    "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR /Zc:preprocessor /O2 /Ob3 /arch:AVX2 /DNDEBUG"
)
GIT_HTTPS_KEY = "url.https://github.com/.insteadOf"
GIT_HTTPS_VAL = "git@github.com:"
UE4SS_SLIM_DEFS = [
    "-DUE4SS_VERSION_CHECK=OFF",
    "-DUE4SS_PROJECTS=UE4SS",
    "-DUE4SS_TARGET_TYPES=Game",
    "-DUE4SS_CONFIGURATION_TYPES=Shipping;Dev",
]


def cmake_path(p: str | Path) -> str:
    return str(p).replace("\\", "/")


def split_windows_args(raw: str) -> list[str]:
    """Split a Windows-style argument string without eating backslashes."""
    args: list[str] = []
    cur: list[str] = []
    in_quotes = False
    for ch in raw:
        if ch == '"':
            in_quotes = not in_quotes
        elif ch.isspace() and not in_quotes:
            if cur:
                args.append("".join(cur))
                cur = []
        else:
            cur.append(ch)
    if cur:
        args.append("".join(cur))
    return args


def vs_generator_from_version(version: str | None, vs_dir: Path | None) -> str:
    if version:
        major_str = version.split(".", 1)[0]
        if major_str.isdigit():
            major = int(major_str)
            if major >= 18:
                return "Visual Studio 18 2026"
            if major == 17:
                return "Visual Studio 17 2022"
            if major == 16:
                return "Visual Studio 16 2019"
    if vs_dir and "\\18\\" in str(vs_dir):
        return "Visual Studio 18 2026"
    return "Visual Studio 17 2022"


def find_vswhere() -> Path | None:
    for env_key in ("ProgramFiles(x86)", "ProgramFiles"):
        root = os.environ.get(env_key)
        if not root:
            continue
        cand = Path(root) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if cand.is_file():
            return cand
    return None


def find_vs(generator_override: str | None = None) -> dict[str, str | None]:
    vs_dir: Path | None = None
    vs_ver: str | None = None
    vswhere = find_vswhere()

    if vswhere:
        try:
            proc = subprocess.run(
                [
                    str(vswhere),
                    "-latest",
                    "-requires",
                    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                    "-products",
                    "*",
                    "-format",
                    "json",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            if proc.returncode == 0 and proc.stdout.strip():
                items = json.loads(proc.stdout)
                if isinstance(items, list):
                    for item in items:
                        ip = item.get("installationPath")
                        if (
                            ip
                            and (
                                Path(ip) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
                            ).is_file()
                        ):
                            vs_dir = Path(ip)
                            vs_ver = item.get("installationVersion")
                            break
        except (OSError, json.JSONDecodeError):
            pass

    if vs_dir is None:
        pf = os.environ.get("ProgramFiles", r"C:\Program Files")
        pf86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
        fallbacks = [
            Path(pf) / "Microsoft Visual Studio" / "18" / "Community",
            Path(pf) / "Microsoft Visual Studio" / "18" / "Professional",
            Path(pf) / "Microsoft Visual Studio" / "18" / "Enterprise",
            Path(pf) / "Microsoft Visual Studio" / "18" / "BuildTools",
            Path(pf) / "Microsoft Visual Studio" / "2022" / "Community",
            Path(pf) / "Microsoft Visual Studio" / "2022" / "Professional",
            Path(pf) / "Microsoft Visual Studio" / "2022" / "Enterprise",
            Path(pf) / "Microsoft Visual Studio" / "2022" / "BuildTools",
            Path(pf86) / "Microsoft Visual Studio" / "2022" / "BuildTools",
        ]
        for cand in fallbacks:
            if (cand / "VC" / "Auxiliary" / "Build" / "vcvars64.bat").is_file():
                vs_dir = cand
                break

    vcvars = (
        str(vs_dir / "VC" / "Auxiliary" / "Build" / "vcvars64.bat") if vs_dir else None
    )

    cmake_exe: str | None = None
    ninja_exe: str | None = None
    if vs_dir:
        cm_root = (
            vs_dir / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake"
        )
        bundled_cmake = cm_root / "CMake" / "bin" / "cmake.exe"
        bundled_ninja = cm_root / "Ninja" / "ninja.exe"
        if bundled_cmake.is_file():
            cmake_exe = str(bundled_cmake)
        if bundled_ninja.is_file():
            ninja_exe = str(bundled_ninja)
    if not cmake_exe:
        cmake_exe = shutil.which("cmake")
    if not ninja_exe:
        ninja_exe = shutil.which("ninja")

    generator = generator_override or vs_generator_from_version(vs_ver, vs_dir)
    return {
        "vswhere": str(vswhere) if vswhere else None,
        "vs_dir": str(vs_dir) if vs_dir else None,
        "vs_version": vs_ver,
        "generator": generator,
        "vcvars64": vcvars,
        "cmake": cmake_exe,
        "ninja": ninja_exe,
    }


def find_rustc(override: str | None = None) -> str | None:
    if override:
        return override if Path(override).is_file() else None
    found = shutil.which("rustc")
    if found:
        return found
    home = Path(os.environ.get("USERPROFILE") or str(Path.home()))
    for cand in (
        home / ".cargo" / "bin" / "rustc.exe",
        home
        / ".rustup"
        / "toolchains"
        / "stable-x86_64-pc-windows-msvc"
        / "bin"
        / "rustc.exe",
    ):
        if cand.is_file():
            return str(cand)
    return None


def find_re_ue4ss(cli_override: str | None, repo_root: Path) -> tuple[str | None, bool]:
    if cli_override:
        p = Path(cli_override)
        return str(p), (p / "CMakeLists.txt").is_file()
    env_val = os.environ.get("NOLA_RE_UE4SS_DIR", "").strip()
    if env_val:
        p = Path(env_val)
        return str(p), (p / "CMakeLists.txt").is_file()
    sibling = repo_root.parent / "RE-UE4SS"
    if (sibling / "CMakeLists.txt").is_file():
        return str(sibling), True
    legacy = Path("D:/modding/cpp/RE-UE4SS")
    if (legacy / "CMakeLists.txt").is_file():
        return str(legacy), True
    return str(sibling), False


def find_sccache(env: dict[str, str]) -> str | None:
    override = env.get("NOLA_SCCACHE", "").strip()
    if override:
        return override if Path(override).is_file() else None
    found = shutil.which("sccache", path=env.get("PATH"))
    if found:
        return found
    legacy = Path(r"D:\modding\tools\sccache\sccache.exe")
    if legacy.is_file():
        return str(legacy)
    return None


def find_lld_link(vs_info: dict[str, str | None], env: dict[str, str]) -> str | None:
    override = env.get("NOLA_LINKER", "").strip()
    if override:
        return override if Path(override).is_file() else None
    found = shutil.which("lld-link", path=env.get("PATH"))
    if found:
        return found
    vs_dir = vs_info.get("vs_dir")
    if vs_dir:
        cand = Path(vs_dir) / "VC" / "Tools" / "Llvm" / "x64" / "bin" / "lld-link.exe"
        if cand.is_file():
            return str(cand)
    legacy = Path(
        r"D:\modding\tools\llvm\clang+llvm-23.1.3-x86_64-pc-windows-msvc\bin\lld-link.exe"
    )
    if legacy.is_file():
        return str(legacy)
    return None


def has_populated_deps(build_path: Path) -> bool:
    deps_dir = build_path / "_deps"
    return deps_dir.is_dir() and any(
        p.is_dir() and p.name.endswith("-src") for p in deps_dir.iterdir()
    )


def has_configured_vs(build_path: Path) -> bool:
    if not (build_path / "CMakeCache.txt").is_file():
        return False
    return (build_path / "NolaNative" / "NolaNative.vcxproj").is_file() or any(
        build_path.glob("*.sln*")
    )


def cache_var(build_path: Path, name: str) -> str | None:
    cache_file = build_path / "CMakeCache.txt"
    if not cache_file.is_file():
        return None
    prefix = f"{name}:"
    try:
        for line in cache_file.read_text(
            encoding="utf-8", errors="replace"
        ).splitlines():
            if line.startswith(prefix) and "=" in line:
                return line.split("=", 1)[1].strip()
    except OSError:
        pass
    return None


def cache_lto_enabled(build_path: Path) -> bool | None:
    val = cache_var(build_path, "NOLA_LTO")
    return None if val is None else (val.upper() == "ON")


def cache_stale_inputs(build_path: Path, mods_dir: str | None) -> bool:
    cache_file = build_path / "CMakeCache.txt"
    if not cache_file.is_file():
        return True
    try:
        cache_mtime = cache_file.stat().st_mtime
        cmake_lists = REPO_ROOT / "src" / "CMakeLists.txt"
        if cmake_lists.is_file() and cmake_lists.stat().st_mtime > cache_mtime:
            return True
        has_mods = bool(mods_dir) or bool(cache_var(build_path, "NOLA_MODS_DIR"))
        if has_mods:
            data_dir = REPO_ROOT / "data"
            if data_dir.is_dir():
                for p in data_dir.iterdir():
                    if (
                        p.is_file()
                        and p.suffix.lower() in (".tsv", ".txt")
                        and p.stat().st_mtime > cache_mtime
                    ):
                        return True
    except OSError:
        return True
    return False


def apply_git_https_rewrite(env: dict[str, str]) -> bool:
    """Append SSH->HTTPS rewrite rule unless NOLA_GIT_SSH=1 is set.

    Preserves any existing GIT_CONFIG_COUNT / GIT_CONFIG_KEY_* / GIT_CONFIG_VALUE_*
    entries instead of clobbering user Git configuration.
    """
    if env.get("NOLA_GIT_SSH", "").strip() == "1":
        return False
    try:
        count = int(env.get("GIT_CONFIG_COUNT", "0") or "0")
        count = max(count, 0)
    except ValueError:
        count = 0
    for i in range(count):
        if (
            env.get(f"GIT_CONFIG_KEY_{i}") == GIT_HTTPS_KEY
            and env.get(f"GIT_CONFIG_VALUE_{i}") == GIT_HTTPS_VAL
        ):
            return True
    env[f"GIT_CONFIG_KEY_{count}"] = GIT_HTTPS_KEY
    env[f"GIT_CONFIG_VALUE_{count}"] = GIT_HTTPS_VAL
    env["GIT_CONFIG_COUNT"] = str(count + 1)
    return True


def build_tool_env(
    vs_info: dict[str, str | None], *, load_vcvars: bool
) -> dict[str, str]:
    env = dict(os.environ)

    if load_vcvars:
        vcvars = vs_info.get("vcvars64")
        if not vcvars or not Path(vcvars).is_file():
            raise RuntimeError("Visual Studio C++ toolchain (vcvars64.bat) not found")
        already_x64 = (
            bool(env.get("VSCMD_VER"))
            and env.get("VSCMD_ARG_TGT_ARCH", "").lower() == "x64"
        )
        if not already_x64:
            sentinel = "__NOLA_VCVARS_ENV_START__"
            cmd_str = (
                f'cmd.exe /d /s /c "call "{vcvars}" >nul && echo {sentinel} && set"'
            )
            proc = subprocess.run(
                cmd_str,
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            if proc.returncode != 0 or sentinel not in proc.stdout:
                detail = (proc.stderr or proc.stdout).strip()
                raise RuntimeError(f"vcvars64.bat failed ({proc.returncode}): {detail}")
            after = proc.stdout.split(sentinel, 1)[1]
            captured: dict[str, str] = {}
            for line in after.splitlines():
                if "=" in line and not line.startswith("="):
                    k, v = line.split("=", 1)
                    captured[k] = v
            if captured:
                env = captured

    # Prepend VS Installer, bundled CMake, Ninja, and Cargo bin to PATH.
    prepend: list[str] = []
    vswhere = vs_info.get("vswhere")
    if vswhere:
        prepend.append(str(Path(vswhere).parent))
    if vs_info.get("cmake"):
        prepend.append(str(Path(vs_info["cmake"]).parent))
    if vs_info.get("ninja"):
        prepend.append(str(Path(vs_info["ninja"]).parent))
    cargo_bin = Path(env.get("USERPROFILE") or str(Path.home())) / ".cargo" / "bin"
    if cargo_bin.is_dir():
        prepend.append(str(cargo_bin))

    path_key = next((k for k in env if k.upper() == "PATH"), "PATH")
    cur_path = env.get(path_key, "")
    cur_parts = [p for p in cur_path.split(os.pathsep) if p]
    cur_lower = {p.lower() for p in cur_parts}
    new_parts = [p for p in prepend if p and p.lower() not in cur_lower]
    if new_parts:
        env[path_key] = os.pathsep.join(new_parts + cur_parts)

    apply_git_https_rewrite(env)
    return env


def format_cmd(cmd: list[str]) -> str:
    return subprocess.list2cmdline(cmd)


def run_step(cmd: list[str], *, cwd: Path, env: dict[str, str], dry_run: bool) -> int:
    print(f"[build.py] ({cwd}) $ {format_cmd(cmd)}", flush=True)
    if dry_run:
        return 0
    proc = subprocess.run(cmd, cwd=str(cwd), env=env, check=False)
    return proc.returncode


def check_env(
    vs_info: dict[str, str | None],
    rustc: str | None,
    re_ue4ss: str | None,
    re_ue4ss_ok: bool,
) -> int:
    git_ssh_bypass = os.environ.get("NOLA_GIT_SSH", "").strip() == "1"
    git_count = os.environ.get("GIT_CONFIG_COUNT", "0")

    print("NOLA Build Environment Check")
    print("----------------------------")
    print(f"repo_root     : {REPO_ROOT}")
    print(f"vswhere       : {vs_info['vswhere'] or 'NOT FOUND'}")
    print(f"vs_dir        : {vs_info['vs_dir'] or 'NOT FOUND'}")
    print(f"vs_version    : {vs_info['vs_version'] or 'unknown'}")
    print(f"generator     : {vs_info['generator']}")
    print(f"vcvars64      : {vs_info['vcvars64'] or 'NOT FOUND'}")
    print(f"cmake         : {vs_info['cmake'] or 'NOT FOUND'}")
    print(f"ninja         : {vs_info['ninja'] or 'NOT FOUND (only needed for --fast)'}")
    print(f"rustc         : {rustc or 'NOT FOUND'}")
    if re_ue4ss_ok:
        print(f"re_ue4ss      : {re_ue4ss} (OK)")
    else:
        print(
            f"re_ue4ss      : NOT FOUND (checked {re_ue4ss}; "
            "set NOLA_RE_UE4SS_DIR or pass --re-ue4ss <path>)"
        )
    if git_ssh_bypass:
        print("git_rewrite   : disabled (NOLA_GIT_SSH=1)")
    else:
        print(
            f"git_rewrite   : enabled ({GIT_HTTPS_KEY}={GIT_HTTPS_VAL}, "
            f"appending to GIT_CONFIG_COUNT={git_count})"
        )

    missing_required: list[str] = []
    if not vs_info["vs_dir"] or not vs_info["vcvars64"]:
        missing_required.append("Visual Studio C++ toolchain (vcvars64.bat)")
    if not vs_info["cmake"]:
        missing_required.append("cmake.exe")
    if missing_required:
        print(
            "ERROR: missing required build tools: " + ", ".join(missing_required),
            file=sys.stderr,
        )
        return 1
    if not rustc:
        print(
            "WARN: rustc.exe not found (required when compiling RE-UE4SS from scratch)"
        )
    if not re_ue4ss_ok:
        print(
            "WARN: RE-UE4SS checkout not found yet (clone RE-UE4SS or set NOLA_RE_UE4SS_DIR before building)"
        )
    print("OK: core MSVC + CMake toolchain ready")
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(
        description="Unified Windows build script for NolaNative and UE4SS caches."
    )
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument(
        "--fast",
        nargs="*",
        metavar="DIR",
        help="Fast Ninja + sccache dev build linking against cached UE4SS libs (0, 1, or 2 paths: [CPPBUILD_DIR [UE4SS_BUILD_DIR]])",
    )
    mode.add_argument(
        "--cached",
        nargs=2,
        metavar=("CPPBUILD_DIR", "CACHE_DIR"),
        help="VS build reusing cached UE4SS Output libs without rebuilding project references (replaces nola_build_cached.bat)",
    )
    mode.add_argument(
        "--cache-ue4ss",
        metavar="CACHE_DIR",
        help="Build the UE4SS static library cache inside CACHE_DIR (replaces ue4ss_cache_build.bat)",
    )

    ap.add_argument(
        "--cppbuild-dir",
        default=None,
        help="cppbuild directory for default mode (default: <repo>/cppbuild)",
    )
    ap.add_argument(
        "--re-ue4ss",
        default=None,
        help="Path to RE-UE4SS checkout (overrides NOLA_RE_UE4SS_DIR)",
    )
    ap.add_argument(
        "--mods-dir",
        default=None,
        help="Optional third-party ~mods folder (-DNOLA_MODS_DIR=...)",
    )
    ap.add_argument(
        "--mod-quests",
        nargs="?",
        const="ON",
        default=None,
        help="Enable modded quests (-DNOLA_MOD_QUESTS=ON or comma-separated QuestSIDs)",
    )
    ap.add_argument(
        "--game-dir",
        default=None,
        help="Optional STALKER 2 install root (-DNOLA_GAME_DIR=...)",
    )
    ap.add_argument(
        "--build-dir",
        default=None,
        help="CMake build directory name/path (default: OutFast for --fast, Output otherwise)",
    )
    ap.add_argument(
        "--config",
        default=DEFAULT_CONFIG,
        help=f"CMake build configuration (default: {DEFAULT_CONFIG})",
    )
    ap.add_argument(
        "--target",
        default=None,
        help="CMake build target (default: UE4SS for --cache-ue4ss, NolaNative otherwise; supports nola_dist, nola_pak, etc.)",
    )
    ap.add_argument(
        "--generator",
        default=None,
        help="Override CMake Visual Studio generator (default: auto-detected via vswhere)",
    )
    ap.add_argument(
        "--rustc",
        default=None,
        help="Override rustc.exe path for -DRust_COMPILER",
    )
    ap.add_argument(
        "--cmake-arg",
        action="append",
        default=[],
        help="Extra argument forwarded to CMake configure (repeatable)",
    )
    ap.add_argument(
        "--release",
        action="store_true",
        help="Enable -DNOLA_LTO=ON for shipping release builds",
    )
    ap.add_argument(
        "--reconfigure",
        action="store_true",
        help="Force running CMake configure even when CMakeCache.txt already exists",
    )
    ap.add_argument(
        "--check-env",
        action="store_true",
        help="Verify detected VS, CMake, Ninja, Rust, and RE-UE4SS paths without building",
    )
    ap.add_argument(
        "--dry-run",
        action="store_true",
        help="Print resolved CMake/build commands without executing them",
    )
    args = ap.parse_args(argv)
    if args.fast is not None and len(args.fast) > 2:
        ap.error("--fast accepts at most 2 paths (CPPBUILD_DIR [UE4SS_BUILD_DIR])")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    vs_info = find_vs(args.generator)
    rustc = find_rustc(args.rustc)
    re_ue4ss, re_ue4ss_ok = find_re_ue4ss(args.re_ue4ss, REPO_ROOT)

    if args.check_env:
        return check_env(vs_info, rustc, re_ue4ss, re_ue4ss_ok)

    if not args.dry_run:
        if not vs_info["vs_dir"] or not vs_info["vcvars64"]:
            print(
                "ERROR: Visual Studio C++ toolchain (vcvars64.bat) not found.",
                file=sys.stderr,
            )
            return 1
        if not vs_info["cmake"]:
            print(
                "ERROR: cmake.exe not found (install Visual Studio CMake tools or add cmake to PATH).",
                file=sys.stderr,
            )
            return 1
        if args.fast is not None and not vs_info["ninja"]:
            print(
                "ERROR: ninja.exe not found (required for --fast mode).",
                file=sys.stderr,
            )
            return 1
        if not re_ue4ss_ok:
            print(
                f"ERROR: RE-UE4SS not found at '{re_ue4ss}'. "
                "Pass --re-ue4ss <path> or set NOLA_RE_UE4SS_DIR (or place RE-UE4SS next to this repo as ../RE-UE4SS).",
                file=sys.stderr,
            )
            return 1

    cmake_exe = vs_info["cmake"] or "cmake"
    generator = vs_info["generator"] or "Visual Studio 17 2022"

    try:
        env = build_tool_env(vs_info, load_vcvars=not args.dry_run)
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    if re_ue4ss and (
        re_ue4ss_ok or args.re_ue4ss or os.environ.get("NOLA_RE_UE4SS_DIR")
    ):
        env["NOLA_RE_UE4SS_DIR"] = cmake_path(re_ue4ss)

    common_defs: list[str] = []
    if re_ue4ss and (
        re_ue4ss_ok or args.re_ue4ss or os.environ.get("NOLA_RE_UE4SS_DIR")
    ):
        common_defs.append(f"-DNOLA_RE_UE4SS_DIR={cmake_path(re_ue4ss)}")
    if rustc:
        common_defs.append(f"-DRust_COMPILER={cmake_path(rustc)}")
    if args.mods_dir:
        common_defs.append(f"-DNOLA_MODS_DIR={cmake_path(args.mods_dir)}")
    if args.mod_quests is not None:
        common_defs.append(f"-DNOLA_MOD_QUESTS={args.mod_quests}")
    if args.game_dir:
        common_defs.append(f"-DNOLA_GAME_DIR={cmake_path(args.game_dir)}")

    env_cmake_args = split_windows_args(env.get("NOLA_CMAKE_ARGS", ""))
    extra_cmake_args = env_cmake_args + list(args.cmake_arg)
    explicit_lto = any(a.startswith("-DNOLA_LTO=") for a in extra_cmake_args)
    want_lto = bool(args.release or args.target == "nola_dist")
    has_cfg_inputs = bool(
        args.reconfigure
        or args.mods_dir
        or args.mod_quests is not None
        or args.game_dir
        or args.cmake_arg
    )

    if args.fast is not None:
        if len(args.fast) == 0:
            cppbuild_dir = REPO_ROOT / "cppbuild"
            ue4ss_build_dir = cmake_path(cppbuild_dir)
        elif len(args.fast) == 1:
            cppbuild_dir = Path(args.fast[0]).resolve()
            ue4ss_build_dir = cmake_path(cppbuild_dir)
        else:
            cppbuild_dir = Path(args.fast[0]).resolve()
            ue4ss_build_dir = cmake_path(Path(args.fast[1]).resolve())
        build_dir = args.build_dir or "OutFast"
        target = args.target or "NolaNative"

        sccache = find_sccache(env)
        lld_link = find_lld_link(vs_info, env)
        using_lld_or_custom = bool(lld_link or env.get("NOLA_LINKER", "").strip())

        if using_lld_or_custom:
            fast_want_lto = False
        elif explicit_lto:
            lto_args = [a for a in extra_cmake_args if a.startswith("-DNOLA_LTO=")]
            fast_want_lto = lto_args[-1].split("=", 1)[1].strip().upper() == "ON"
        else:
            fast_want_lto = want_lto

        env["SCCACHE_IGNORE_SERVER_IO_ERROR"] = "1"
        if env.get("NOLA_SCCACHE_DIR"):
            env["SCCACHE_DIR"] = env["NOLA_SCCACHE_DIR"]

        build_path = cppbuild_dir / build_dir
        build_ninja = build_path / "build.ninja"
        cur_lto = cache_lto_enabled(build_path)
        cur_build_type = cache_var(build_path, "CMAKE_BUILD_TYPE")
        lto_mismatch = (cur_lto is None) or (cur_lto != fast_want_lto)
        build_type_mismatch = cur_build_type != args.config
        if (
            (not build_ninja.is_file())
            or has_cfg_inputs
            or lto_mismatch
            or build_type_mismatch
        ):
            cfg_cmd = [
                cmake_exe,
                "-S",
                "fast",
                "-B",
                build_dir,
                "-G",
                "Ninja",
                f"-DCMAKE_BUILD_TYPE={args.config}",
                "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded",
            ]
            if sccache:
                cfg_cmd.append(f"-DCMAKE_CXX_COMPILER_LAUNCHER={cmake_path(sccache)}")
            if lld_link:
                cfg_cmd.append(f"-DCMAKE_LINKER={cmake_path(lld_link)}")
            fast_link = env.get("NOLA_FAST_LINK")
            if fast_link is None:
                fast_link = (
                    "/DEBUG:GHASH;/OPT:NOREF;/OPT:NOICF;/INCREMENTAL:NO"
                    if lld_link
                    else ""
                )
            cfg_cmd += [
                f"-DNOLA_UE4SS_LIBDIR={ue4ss_build_dir}/Output/{args.config}/lib",
                f"-DCMAKE_CXX_FLAGS={FAST_CXX_FLAGS}",
                f"-DCMAKE_CXX_FLAGS_{args.config.upper()}={FAST_CFG_FLAGS}",
                f"-DCMAKE_C_FLAGS_{args.config.upper()}={FAST_CFG_FLAGS}",
                "-DCMAKE_SHARED_LINKER_FLAGS=/machine:x64",
                "-DCMAKE_EXE_LINKER_FLAGS=/machine:x64",
                f"-DNOLA_FAST_LINK={fast_link}",
            ]
            cfg_cmd += common_defs + UE4SS_SLIM_DEFS
            if has_populated_deps(build_path):
                cfg_cmd.append("-DFETCHCONTENT_UPDATES_DISCONNECTED=ON")
            if using_lld_or_custom:
                # lld-link cannot link MSVC /GL CIL objects; always force LTO off.
                cfg_cmd += [
                    a for a in extra_cmake_args if not a.startswith("-DNOLA_LTO=")
                ]
                cfg_cmd.append("-DNOLA_LTO=OFF")
            else:
                if not explicit_lto:
                    cfg_cmd.append(f"-DNOLA_LTO={'ON' if fast_want_lto else 'OFF'}")
                cfg_cmd += extra_cmake_args
            rc = run_step(cfg_cmd, cwd=cppbuild_dir, env=env, dry_run=args.dry_run)
            if rc != 0:
                return rc

        if sccache and not args.dry_run and Path(sccache).is_file():
            subprocess.run(
                [sccache, "--start-server"],
                cwd=str(cppbuild_dir),
                env=env,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )

        build_cmd = [cmake_exe, "--build", build_dir, "--target", target]
        return run_step(build_cmd, cwd=cppbuild_dir, env=env, dry_run=args.dry_run)

    if args.cached:
        cppbuild_dir = Path(args.cached[0]).resolve()
        cache_dir = Path(args.cached[1]).resolve()
        build_dir = args.build_dir or "Output"
        target = args.target or "NolaNative"
        build_path = cppbuild_dir / build_dir

        cur_lto = cache_lto_enabled(build_path)
        lto_mismatch = (not explicit_lto) and (
            (want_lto and cur_lto is not True) or (not want_lto and cur_lto is True)
        )
        stale_inputs = cache_stale_inputs(build_path, args.mods_dir)
        if (
            (not has_configured_vs(build_path))
            or has_cfg_inputs
            or lto_mismatch
            or stale_inputs
        ):
            cfg_cmd = [
                cmake_exe,
                "-S",
                ".",
                "-B",
                build_dir,
                "-G",
                generator,
                "-A",
                "x64",
            ]
            cfg_cmd += common_defs + UE4SS_SLIM_DEFS
            if want_lto and not explicit_lto:
                cfg_cmd.append("-DNOLA_LTO=ON")
            elif not want_lto and not explicit_lto and cur_lto is True:
                cfg_cmd.append("-DNOLA_LTO=OFF")
            if has_populated_deps(build_path):
                cfg_cmd.append("-DFETCHCONTENT_UPDATES_DISCONNECTED=ON")
            cfg_cmd += extra_cmake_args
            rc = run_step(cfg_cmd, cwd=cppbuild_dir, env=env, dry_run=args.dry_run)
            if rc != 0:
                return rc
        else:
            print(
                f"[build.py] skipping cmake configure ({build_path / 'CMakeCache.txt'} exists; pass --reconfigure to force)",
                flush=True,
            )

        dst_cfg = cppbuild_dir / build_dir / args.config
        ue4ss_lib = dst_cfg / "lib" / "UE4SS.lib"
        src_cfg = cache_dir / "Output" / args.config
        if not ue4ss_lib.is_file():
            print(f"[build.py] copy UE4SS cache {src_cfg} -> {dst_cfg}", flush=True)
            if not args.dry_run:
                if not src_cfg.is_dir():
                    print(
                        f"ERROR: UE4SS cache directory not found: {src_cfg}",
                        file=sys.stderr,
                    )
                    return 1
                shutil.copytree(src_cfg, dst_cfg, dirs_exist_ok=True)

        build_cmd = [
            cmake_exe,
            "--build",
            build_dir,
            "--config",
            args.config,
            "--target",
            target,
            "--",
            "/m",
        ]
        if target == "NolaNative":
            build_cmd.append("/p:BuildProjectReferences=false")
        return run_step(build_cmd, cwd=cppbuild_dir, env=env, dry_run=args.dry_run)

    if args.cache_ue4ss:
        cache_dir = Path(args.cache_ue4ss).resolve()
        build_dir = args.build_dir or "Output"
        target = args.target or "UE4SS"
        build_path = cache_dir / build_dir

        cfg_cmd = [
            cmake_exe,
            "-S",
            "src",
            "-B",
            build_dir,
            "-G",
            generator,
            "-A",
            "x64",
        ]
        cfg_cmd += common_defs + UE4SS_SLIM_DEFS
        if has_populated_deps(build_path):
            cfg_cmd.append("-DFETCHCONTENT_UPDATES_DISCONNECTED=ON")
        cfg_cmd += list(args.cmake_arg)
        rc = run_step(cfg_cmd, cwd=cache_dir, env=env, dry_run=args.dry_run)
        if rc != 0:
            return rc

        build_cmd = [
            cmake_exe,
            "--build",
            build_dir,
            "--config",
            args.config,
            "--target",
            target,
            "--",
            "/m",
        ]
        return run_step(build_cmd, cwd=cache_dir, env=env, dry_run=args.dry_run)

    # Default mode (replaces cppbuild/build.bat)
    cppbuild_dir = (
        Path(args.cppbuild_dir).resolve()
        if args.cppbuild_dir
        else (REPO_ROOT / "cppbuild")
    )
    build_dir = args.build_dir or "Output"
    target = args.target or "NolaNative"
    build_path = cppbuild_dir / build_dir

    cur_lto = cache_lto_enabled(build_path)
    lto_mismatch = (not explicit_lto) and (
        (want_lto and cur_lto is not True) or (not want_lto and cur_lto is True)
    )
    if (not has_configured_vs(build_path)) or has_cfg_inputs or lto_mismatch:
        cfg_cmd = [cmake_exe, "-S", ".", "-B", build_dir, "-G", generator, "-A", "x64"]
        cfg_cmd += common_defs + UE4SS_SLIM_DEFS
        if want_lto and not explicit_lto:
            cfg_cmd.append("-DNOLA_LTO=ON")
        elif not want_lto and not explicit_lto and cur_lto is True:
            cfg_cmd.append("-DNOLA_LTO=OFF")
        if has_populated_deps(build_path):
            cfg_cmd.append("-DFETCHCONTENT_UPDATES_DISCONNECTED=ON")
        cfg_cmd += extra_cmake_args
        rc = run_step(cfg_cmd, cwd=cppbuild_dir, env=env, dry_run=args.dry_run)
        if rc != 0:
            return rc
    else:
        print(
            f"[build.py] skipping cmake configure ({build_path / 'CMakeCache.txt'} exists; pass --reconfigure to force)",
            flush=True,
        )

    build_cmd = [
        cmake_exe,
        "--build",
        build_dir,
        "--config",
        args.config,
        "--target",
        target,
        "--",
        "/m",
    ]
    return run_step(build_cmd, cwd=cppbuild_dir, env=env, dry_run=args.dry_run)


if __name__ == "__main__":
    sys.exit(main())
