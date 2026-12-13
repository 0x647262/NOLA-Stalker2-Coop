#!/usr/bin/env python3
"""Build and run the native test targets that used to live in tests/**/*.bat.

  uv run --no-project python -I tests/test_build.py --list-targets
  uv run --no-project python -I tests/test_build.py --build NAME [NAME ...] [--if-missing]
  uv run --no-project python -I tests/test_build.py --run NAME [--no-run] [--if-missing] [-- ARGS...]

NAME is a path under the repo without extension (bodies/build_hold). Targets with
modes use a colon (steam/build_test:glue); a bare name runs the first mode.

Environment: NOLA_TEST_OPT replaces the default optimisation flag, NOLA_CL_MP replaces
/MP, NOLA_BUILD_DIR and NOLA_UE4SS_CACHE locate PolyHook2 build output, NOLA_LLVM
points at clang-cl, NOLA_OFFLINE_DIR and NOLA_OODLE_DLL feed the offline save tests.
NOLA_TEST_COV=1 builds MSVC objects with /Od /Zi and links with /DEBUG for coverage;
it is off by default and never set by CI.

Exit codes: 0 pass, 1 build or run failure, 2 missing environment or bad arguments,
77 skipped.
"""

from __future__ import annotations

import argparse
import collections
import dataclasses
import functools
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import threading
from collections.abc import Callable
from pathlib import Path
from typing import TextIO

TESTS = Path(__file__).resolve().parent
REPO = TESTS.parent
SKIP_RC = 77
# /arch:AVX2 matches the Release and Shipping codegen in src/CMakeLists.txt.
BASE = ("/nologo", "/utf-8", "/std:c++latest", "/EHsc", "/arch:AVX2")
OUT_PREFIXES = ("/Fo:", "/Fe:", "/Fd:", "/Fo", "/Fe", "/Fd", "/OUT:", "/MAP:")
SRC_SUFFIXES = (".cpp", ".c", ".h", ".hpp", ".rc", ".tsv", ".py")
SRC = r"..\..\src"
PH = collections.namedtuple("PH", "cflags libs")


class Skip(Exception):
    pass


class Fatal(Exception):
    def __init__(self, msg: str, code: int = 1):
        super().__init__(msg)
        self.code = code


@dataclasses.dataclass
class Step:
    kind: str  # tool | run | py | mkdir | copy | rm
    argv: list[str] = dataclasses.field(default_factory=list)
    out: str | None = None  # redirect stdout into this file (tdir-relative)
    optional: bool = False  # failure or a missing source does not fail the target

    def __post_init__(self) -> None:
        if self.kind == "tool":
            self.argv = _coverage_argv(self.argv)


@dataclasses.dataclass
class Ctx:
    tdir: Path
    mode: str | None
    opt: str | None
    mp: str
    if_missing: bool
    extra: list[str]
    dry: bool

    def ph(self) -> PH | None:
        if self.dry:
            return PH([], [])
        return find_polyhook()


@dataclasses.dataclass(frozen=True)
class Target:
    fn: Callable[[Ctx], list[Step]]
    dir: str
    opt: str | None
    extra: str  # none | append | replace | custom
    needs: tuple[str, ...]
    modes: tuple[str, ...]


TARGETS: dict[str, Target] = {}


def reg(
    name: str,
    fn: Callable[[Ctx], list[Step]],
    *,
    dir: str | None = None,
    opt: str | None = "/Od",
    extra: str = "none",
    needs: tuple[str, ...] = (),
    modes: tuple[str, ...] = (),
) -> None:
    TARGETS[name] = Target(
        fn,
        dir if dir is not None else "tests/" + os.path.dirname(name),
        opt,
        extra,
        needs,
        modes,
    )


def env(name: str) -> str:
    return os.environ.get(name, "")


def _flag_value(arg: str) -> str:
    """Value of a /Fe, /Fo or /Fd flag, with or without the colon."""
    value = arg[3:]
    return value[1:] if value.startswith(":") else value


def _cov_pdb(head: list[str]) -> str | None:
    """``/Fd`` target beside the /Fe or /Fo output, or None when /Fd is already given or no output is named."""
    fe = fo = None
    for a in head:
        low = a.lower()
        if low.startswith("/fd"):
            return None
        if low.startswith("/fe"):
            fe = _flag_value(a)
        elif low.startswith("/fo"):
            fo = _flag_value(a)
    if fe:
        return os.path.splitext(fe)[0] + ".pdb"
    if not fo:
        return None
    if not fo.endswith(("\\", "/")):
        return os.path.splitext(fo)[0] + ".pdb"
    sources = [
        a
        for a in head
        if not a.startswith("/") and a.lower().endswith((".c", ".cc", ".cpp", ".cxx"))
    ]
    if not sources:
        return None
    return os.path.join(fo, os.path.splitext(os.path.basename(sources[0]))[0] + ".pdb")


def _coverage_argv(argv: list[str]) -> list[str]:
    """NOLA_TEST_COV=1: cl and link get /Od /Zi and /DEBUG for coverage mapping.

    Syntax-only compiles (/Zs) are left as they are. Injected /Zi also gets /FS, so /MP workers
    share one PDB without C1041, and an /Fd beside the output, so vc140.pdb stays out of the tree.
    """
    if not argv or argv[0] not in ("cl", "link"):
        return argv
    if os.environ.get("NOLA_TEST_COV") != "1":
        return argv
    if argv[0] == "link":
        return [*argv, "/DEBUG"]
    low = [a.lower() for a in argv]
    if "/zs" in low:
        return argv
    cut = low.index("/link") if "/link" in low else len(argv)
    head = [a for a in argv[1:cut] if not a.startswith("/O")]
    if not any(a.lower() == "/zi" for a in head):
        head.append("/Zi")
    if not any(a.lower() == "/fs" for a in head):
        head.append("/FS")
    head.append("/Od")
    pdb = _cov_pdb(head)
    if pdb is not None:
        head.append("/Fd" + pdb)
    if "/c" in low[:cut]:
        return ["cl", *head, *argv[cut:]]
    return ["cl", *head, "/link", *argv[cut + 1 :], "/DEBUG"]


def src(*names: str) -> list[str]:
    return [f"{SRC}\\{n}" for n in names]


def cl(*args: str) -> Step:
    return Step("tool", ["cl", *args])


def link(*args: str) -> Step:
    return Step("tool", ["link", *args])


def rc(*args: str) -> Step:
    return Step("tool", ["rc", *args])


def run(*argv: str) -> Step:
    return Step("run", list(argv))


def py(*argv: str) -> Step:
    return Step("py", list(argv))


def mkdir(*dirs: str) -> list[Step]:
    return [Step("mkdir", [d]) for d in dirs]


def copy(src_path: str, dst: str, optional: bool = False) -> Step:
    return Step("copy", [src_path, dst], optional=optional)


def find_on_path(name: str) -> Path | None:
    for d in os.environ.get("PATH", "").split(os.pathsep):
        if d and (Path(d) / name).is_file():
            return Path(d) / name
    return None


def find_vcvars() -> Path:
    pf = os.environ.get("PROGRAMFILES", r"C:\Program Files")
    pf86 = os.environ.get("PROGRAMFILES(X86)", r"C:\Program Files (x86)")
    vswhere = Path(pf86) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        r = subprocess.run(
            [
                str(vswhere),
                "-latest",
                "-products",
                "*",
                "-requires",
                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                "-find",
                r"VC\Auxiliary\Build\vcvars64.bat",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        for line in r.stdout.splitlines():
            if line.strip() and Path(line.strip()).is_file():
                return Path(line.strip())
    for root in (pf, pf86):
        for ver in ("18", "2022"):
            for ed in ("Community", "Professional", "Enterprise", "BuildTools"):
                p = Path(root) / "Microsoft Visual Studio" / ver / ed
                p = p / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
                if p.is_file():
                    return p
    raise Fatal("Visual Studio x64 build tools not found (vcvars64.bat)")


def vs_env() -> None:
    """Import the MSVC x64 environment once so cl/link/rc/dumpbin resolve on PATH."""
    if os.environ.get("VSCMD_VER"):
        return
    vcvars = find_vcvars()
    r = subprocess.run(
        f'cmd.exe /d /s /c "call "{vcvars}" >nul && set"',
        capture_output=True,
        text=True,
        check=False,
    )
    if r.returncode != 0:
        raise Fatal(f"vcvars64.bat failed: {vcvars}")
    for line in r.stdout.splitlines():
        k, sep, v = line.partition("=")
        if sep and k and not k.startswith("="):
            os.environ[k] = v


@functools.lru_cache(maxsize=1)
def find_polyhook() -> PH | None:
    cands: list[Path] = []
    if env("NOLA_BUILD_DIR"):
        cands.append(Path(env("NOLA_BUILD_DIR")))
    cands.append(REPO / "cppbuild" / "Output")
    cands.append(REPO / "cppbuild" / "OutFast")
    if env("NOLA_UE4SS_CACHE"):
        cands.append(Path(env("NOLA_UE4SS_CACHE")) / "Output")
    if env("USERPROFILE"):
        cands.append(
            Path(env("USERPROFILE")) / "modding" / "cpp" / "cppbuild-local" / "Output"
        )
    for bd in cands:
        deps = bd / "_deps"
        if not (deps / "polyhook2-src").is_dir():
            continue
        ph2 = deps / "polyhook2-src"
        cflags = [
            f"/I{ph2}",
            f"/I{ph2 / 'asmjit' / 'src'}",
            f"/I{ph2 / 'asmtk' / 'src'}",
            f"/I{deps / 'zydis-src' / 'include'}",
            f"/I{deps / 'zydis-src' / 'dependencies' / 'zycore' / 'include'}",
            "/DZYDIS_STATIC_BUILD",
            "/DZYCORE_STATIC_BUILD",
            "/DASMJIT_STATIC",
        ]
        lib = bd / "Game__Shipping__Win64" / "lib"
        libs = [
            str(lib / n)
            for n in (
                "PolyHook_2.lib",
                "asmtk.lib",
                "asmjit.lib",
                "Zydis.lib",
                "Zycore.lib",
            )
        ]
        return PH(cflags, libs)
    return None


def _polyhook_required(ctx: Ctx) -> PH:
    ph = ctx.ph()
    if ph is None:
        raise Fatal(
            "PolyHook2 build output not found; set NOLA_BUILD_DIR or build cppbuild\\Output"
        )
    return ph


# ---------------------------------------------------------------------------
# _cl_test family: one cl compile into out\<stem>.exe, optionally run it.
# ---------------------------------------------------------------------------


def cl_test(
    stem: str, args: list[str], run_args: list[str] | None
) -> Callable[[Ctx], list[Step]]:
    def fn(ctx: Ctx) -> list[Step]:
        exe = f"out\\{stem}.exe"
        steps = [
            cl(
                *BASE,
                "/W4",
                ctx.mp,
                ctx.opt,
                "/I..\\..\\src",
                f"/Fo:out\\{stem}\\",
                f"/Fe:{exe}",
                *args,
            )
        ]
        if run_args is not None:
            steps.append(run(exe, *run_args))
        return steps

    return fn


CL_TESTS: list[tuple[str, str, list[str], list[str] | None]] = [
    # (target, stem, compile args, run args or None for compile-only)
    ("bodies/build_avbones", "test_avbones", ["test_avbones.cpp"], None),
    ("bodies/build_cgcmc", "test_cgcmc", ["test_cgcmc.cpp"], None),
    ("bodies/build_farbody", "test_farbody", ["test_farbody.cpp"], None),
    ("bodies/build_mvring", "test_mvring", ["test_mvring.cpp"], None),
    ("bodies/build_hold", "test_hold", ["test_hold.cpp"], None),
    ("bodies/build_modanim", "test_modanim", ["test_modanim.cpp"], None),
    ("bodies/build_pcmark", "test_pcmark", ["test_pcmark.cpp"], None),
    ("bodies/build_pend", "test_pend", ["test_pend.cpp"], None),
    ("bodies/build_ro", "test_ro", ["test_ro.cpp"], None),
    ("bodies/build_tgthb", "test_tgthb", ["test_tgthb.cpp"], None),
    ("bodies/build_wsock", "test_wsock", ["test_wsock.cpp"], None),
    ("bodies/build_yaw", "test_yaw", ["test_yaw.cpp"], None),
    ("bodies/build_r7b", "test_r7b", ["test_r7b.cpp"], []),
    ("bodies/build_t5vis", "test_t5vis", ["test_t5vis.cpp"], []),
    ("bodies/build_views", "test_views", ["test_views.cpp"], []),
    ("bodies/build_wdwatch", "test_wdwatch", ["test_wdwatch.cpp"], []),
    (
        "buildchk/build_test",
        "test_buildchk",
        [
            "/DNOMINMAX",
            "/DWIN32_LEAN_AND_MEAN",
            "test_buildchk.cpp",
            *src("s2x_buildchk.cpp"),
        ],
        None,
    ),
    ("census/build_test", "test_census", ["test_census.cpp"], ["..\\..\\data", "out"]),
    (
        "damage/build_test",
        "test_damage",
        ["test_damage.cpp", *src("s2m_damage.cpp")],
        ["--selftest", "..\\..\\data"],
    ),
    ("flight/build_test", "test_fr", ["/MD", "test_fr.cpp"], None),
    ("fnv/build_test", "test_fnv", ["test_fnv.cpp"], []),
    ("gather/build_test", "test_gather", ["test_gather.cpp"], []),
    ("hot/build_test", "test_hot", ["test_hot.cpp"], []),
    (
        "istate/build_test",
        "test_istate",
        ["/wd4100", "test_istate.cpp", *src("s2x_istate.cpp")],
        [],
    ),
    ("loadscreen/build_test", "test_loadscreen", ["test_loadscreen.cpp"], []),
    (
        "lshold/build_test",
        "test_lshold",
        ["/wd4100", "test_lshold.cpp", *src("s2m_wpkg.cpp", "s2m_savefile.cpp")],
        [],
    ),
    (
        "menu/build_test",
        "test_menu",
        [
            "/MD",
            "test_menu.cpp",
            *src("s2r_net_relay.cpp", "s2r_net_hub.cpp", "s2r_net_bridge.cpp"),
            "ws2_32.lib",
        ],
        [],
    ),
    ("mod_overlay/build_test", "test_det_cfg", ["/wd4100", "test_det_cfg.cpp"], []),
    (
        "modbus/build_test",
        "test_modbus",
        ["/wd4100", "/I..\\..\\include", "test_modbus.cpp", *src("s2x_modbus.cpp")],
        [],
    ),
    (
        "nbot/build_test",
        "test_nbot_scene",
        ["/I..\\..\\tools\\bench\\nbot", "test_nbot_scene.cpp"],
        ["..\\..\\tools\\bench\\scenes"],
    ),
    (
        "net/build_sxreq",
        "test_sxreq",
        [
            "/MD",
            "test_sxreq.cpp",
            *src(
                "s2r_bin.cpp",
                "s2r_net_relay.cpp",
                "s2r_net_hub.cpp",
                "s2r_net_bridge.cpp",
            ),
            "ws2_32.lib",
        ],
        [],
    ),
    ("pcompass/build_test", "test_pcompass", ["/wd4100", "test_pcompass.cpp"], []),
    (
        "pid/build_test",
        "test_pid",
        ["/wd4100", "test_pid.cpp", *src("s2m_pid.cpp")],
        [],
    ),
    ("pop/build_test", "pop_test", ["test_pop.cpp", *src("s2m_pop.cpp")], []),
    (
        "save/build_join_api",
        "test_join_api",
        [
            "/DS2N_JOIN_TEST",
            "/DS2N_SAVE_TEST",
            "test_join_api.cpp",
            *src("s2n_join.cpp", "s2n_save.cpp", "s2m_wpkg.cpp", "s2m_savefile.cpp"),
        ],
        None,
    ),
    (
        "save/build_test",
        "test_save",
        ["/wd4100", "/DS2M_SAVE_TEST", "test_save.cpp", *src("s2m_save.cpp")],
        None,
    ),
    (
        "save/build_vault_timeline",
        "test_vault_timeline",
        [
            "/wd4100",
            "/DS2M_VAULT_TEST",
            "test_vault_timeline.cpp",
            *src("s2m_vault.cpp", "s2m_wpkg.cpp", "s2m_savefile.cpp"),
        ],
        [],
    ),
    (
        "savefile/build_qi",
        "test_savefile_qi",
        ["test_savefile_qi.cpp", *src("s2m_savefile.cpp")],
        [],
    ),
    (
        "strip/build_unit",
        "test_strip_unit",
        ["test_strip.cpp", *src("s2m_strip.cpp")],
        ["--unit"],
    ),
    ("text/build_test", "test_text", ["/MD", "test_text.cpp"], []),
    (
        "title/build_test",
        "test_title",
        ["test_title.cpp"],
        ["..\\..\\assets\\nola_title.png"],
    ),
    (
        "savescan/build_test",
        "test_savescan",
        ["test_savescan.cpp", *src("s2n_save.cpp")],
        [],
    ),
    ("worn/build_test", "test_worn", ["test_worn.cpp"], []),
    ("wshot/build_test", "test_wshot", ["/wd4100", "test_wshot.cpp"], []),
    (
        "wsplice/build_cap",
        "test_cap",
        ["test_cap.cpp", *src("s2m_wsplice.cpp", "s2m_strip.cpp", "s2m_savefile.cpp")],
        [],
    ),
    (
        "wsplice/build_override_pos",
        "test_override_pos",
        [
            "test_override_pos.cpp",
            *src("s2m_wsplice.cpp", "s2m_strip.cpp", "s2m_savefile.cpp"),
        ],
        [],
    ),
]

for _name, _stem, _args, _run in CL_TESTS:
    reg(_name, cl_test(_stem, _args, _run), opt="/O2")


# ---------------------------------------------------------------------------
# Hand-written targets.
# ---------------------------------------------------------------------------


def bodies_adapter(ctx: Ctx) -> list[Step]:
    ph = ctx.ph()
    if ph is None:
        raise Skip("polyhook sources not found")
    return [
        cl(
            *BASE,
            "/W4",
            "/MP",
            "/c",
            "/I.",
            *ph.cflags,
            f"/Fo{tempfile_dir()}\\",
            "s2m_bodies_pup.cpp",
            "s2m_bodies_anim.cpp",
            "s2m_bodies_tgt.cpp",
            "s2m_audio.cpp",
        )
    ]


def tempfile_dir() -> str:
    import tempfile

    return tempfile.gettempdir()


def bodies_drsim(ctx: Ctx) -> list[Step]:
    return mkdir("out") + [
        cl(
            "/nologo",
            "/utf-8",
            "/std:c++latest",
            "/arch:AVX2",
            "/EHsc",
            "/W3",
            "/O2",
            "/I..\\..\\src",
            "/Fo:out\\",
            "/Fe:out\\dr_sim.exe",
            "dr_sim.cpp",
        )
    ]


def m5_adapter(ctx: Ctx) -> list[Step]:
    ph = ctx.ph() or PH([], [])
    return [
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/c",
            "/I.",
            *ph.cflags,
            f"/Fo{tempfile_dir()}\\",
            "s2m_world_x0.cpp",
            "s2m_world.cpp",
        )
    ]


def pop_adapter(ctx: Ctx) -> list[Step]:
    return [
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/c",
            "/I.",
            f"/Fo{tempfile_dir()}\\",
            "s2m_pop_x0.cpp",
            "s2m_pop.cpp",
        )
    ]


def lock_prod_check(ctx: Ctx) -> list[Step]:
    return [cl(*BASE, ctx.mp, ctx.opt, "/W3", "/Zs", "/Isrc", "src\\s2m_lock.cpp")]


def lock_build_test(ctx: Ctx) -> list[Step]:
    return mkdir("out") + [
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/DS2M_LOCK_TEST",
            "/I..\\..\\src",
            "/Fo:out\\",
            "/Fe:out\\test_lock.exe",
            "test_lock.cpp",
            *src("s2m_lock.cpp", "s2m_pop.cpp"),
        )
    ]


def eos_build_test(ctx: Ctx) -> list[Step]:
    def c(*tail: str) -> Step:
        return cl(*BASE, ctx.mp, ctx.opt, "/W4", "/MD", "/I..\\..\\src", *tail)

    steps = mkdir("out")
    steps.append(
        c("/LD", "/Foout\\", "/Feout\\EOSSDK-Win64-Shipping.dll", "fake_eos_sdk.cpp")
    )
    steps.append(c("/Foout\\", "/Feout\\check_abi.exe", "check_abi.cpp"))
    steps.append(run("out\\check_abi.exe"))
    steps.append(
        c(
            "/Foout\\",
            "/Feout\\eos_test.exe",
            "eos_test.cpp",
            *src("s2r_eos.cpp"),
            "/link",
            "ws2_32.lib",
            "bcrypt.lib",
        )
    )
    steps.append(run("out\\eos_test.exe"))
    steps.append(c("/Foout\\", "/Feout\\smoke_real_dll.exe", "smoke_real_dll.cpp"))
    steps.append(run("out\\smoke_real_dll.exe"))
    return steps


FZ_NET = [
    *src("s2r_net_relay.cpp", "s2r_net_hub.cpp", "s2r_net_bridge.cpp"),
    "..\\x0\\stubs.cpp",
    *src("s2x_flags.cpp", "s2x_bridge.cpp", "s2x_io.cpp", "s2x_sched.cpp"),
]
FZ_NET_SEED = src("s2r_net_relay.cpp", "s2r_net_hub.cpp", "s2r_net_bridge.cpp")
FZ_MODS = [
    # (module, driver source, module sources, selftest seeds directory)
    (
        "sav",
        "fuzz_sav.cpp",
        src("s2m_savefile.cpp", "s2m_strip.cpp", "s2m_wsplice.cpp"),
        "seeds_sav",
    ),
    ("overlay", "fuzz_overlay.cpp", [], "seeds_overlay"),
    (
        "vault_tlv",
        "fuzz_vault_tlv.cpp",
        src("s2m_wpkg.cpp", "s2m_savefile.cpp"),
        "seeds_vault",
    ),
    ("npcb", "fuzz_npcb.cpp", src("s2r_bin.cpp"), "seeds_npcb"),
]
FZ_RP_FLAGS = (
    "/W3",
    "/MD",
    "/DNOMINMAX",
    "/DWIN32_LEAN_AND_MEAN",
    "/DFUZZ_REPLAY",
    "/I..\\..\\src",
)


def fuzz_build_test(ctx: Ctx) -> list[Step]:
    steps = mkdir(
        "out",
        "out\\rp",
        "out\\sg",
        "out\\seeds",
        *(f"out\\rp_{mod}" for mod, *_ in FZ_MODS),
    )
    steps.append(rc("/nologo", "/fo", "out\\s2x_data.res", src("s2x_data.rc")[0]))
    steps.append(
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            *FZ_RP_FLAGS,
            "/Foout\\rp\\",
            "/Feout\\fuzz_replay.exe",
            "fuzz_net.cpp",
            *FZ_NET,
            "out\\s2x_data.res",
            "ws2_32.lib",
            "user32.lib",
        )
    )
    steps.append(
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/MD",
            "/I..\\..\\src",
            "/Foout\\sg\\",
            "/Feout\\seedgen.exe",
            "seedgen.cpp",
            *FZ_NET_SEED,
            "ws2_32.lib",
        )
    )
    steps.append(run("out\\seedgen.exe", "..\\net\\fixtures", "out\\seeds"))
    steps.append(run("out\\fuzz_replay.exe", "--selftest"))
    steps.append(run("out\\fuzz_replay.exe", "out\\seeds", "seeds", "regress"))
    for mod, main, mod_srcs, seeds in FZ_MODS:
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                *FZ_RP_FLAGS,
                f"/Foout\\rp_{mod}\\",
                f"/Feout\\fuzz_{mod}.exe",
                main,
                *mod_srcs,
            )
        )
        steps.append(run(f"out\\fuzz_{mod}.exe", "--selftest"))
        steps.append(run(f"out\\fuzz_{mod}.exe", seeds))
    return steps


def fuzz_build_msvc(ctx: Ctx) -> list[Step]:
    steps = mkdir(
        "out", "out\\fm", "out\\msvc", *(f"out\\fm_{mod}" for mod, *_ in FZ_MODS)
    )
    steps.append(rc("/nologo", "/fo", "out\\s2x_data.res", src("s2x_data.rc")[0]))
    fz = (
        "/Zi",
        "/MD",
        "/DNOMINMAX",
        "/DWIN32_LEAN_AND_MEAN",
        "/fsanitize=address",
        "/fsanitize=fuzzer",
        "/I..\\..\\src",
    )
    steps.append(
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            *fz,
            "/Foout\\fm\\",
            "/Feout\\msvc\\fuzz_net.exe",
            "fuzz_net.cpp",
            *FZ_NET,
            "out\\s2x_data.res",
            "ws2_32.lib",
            "user32.lib",
        )
    )
    for mod, main, mod_srcs, _ in FZ_MODS:
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                *fz,
                f"/Foout\\fm_{mod}\\",
                f"/Feout\\msvc\\fuzz_{mod}.exe",
                main,
                *mod_srcs,
            )
        )
    steps.append(
        copy(
            str(
                find_on_path("clang_rt.asan_dynamic-x86_64.dll")
                or "clang_rt.asan_dynamic-x86_64.dll"
            ),
            "out\\msvc",
            optional=True,
        )
    )
    return steps


_ASAN_DLL = "clang_rt.asan_dynamic-x86_64.dll"


def _find_clang_asan_dll(clang_exe: str | None) -> Path | None:
    """clang's ASan runtime: the resource dir of clang_exe, else the newest NOLA_LLVM install."""
    if clang_exe:
        try:
            done = subprocess.run(
                [clang_exe, "--print-resource-dir"],
                capture_output=True,
                text=True,
                check=True,
            )
        except (OSError, subprocess.CalledProcessError):
            done = None
        if done is not None:
            cand = Path(done.stdout.strip()) / "lib" / "windows" / _ASAN_DLL
            if cand.is_file():
                return cand
    if env("NOLA_LLVM"):
        hits = glob.glob(
            str(
                Path(env("NOLA_LLVM"))
                / "lib"
                / "clang"
                / "*"
                / "lib"
                / "windows"
                / _ASAN_DLL
            )
        )
        if hits:
            return Path(max(hits, key=lambda p: _version_key(Path(p).parts[-4])))
    return None


def _version_key(version: str) -> tuple[int, ...]:
    return tuple(int(part) for part in re.findall(r"\d+", version))


def fuzz_build_fuzz(ctx: Ctx) -> list[Step]:
    clang = None
    if env("NOLA_LLVM") and (Path(env("NOLA_LLVM")) / "bin" / "clang-cl.exe").is_file():
        clang = str(Path(env("NOLA_LLVM")) / "bin" / "clang-cl.exe")
    else:
        clang = shutil.which("clang-cl")
    if clang is None:
        raise Skip("no clang-cl (set NOLA_LLVM or put clang-cl on PATH)")
    flags = [
        "/nologo",
        "/utf-8",
        "/std:c++latest",
        "/arch:AVX2",
        "/EHsc",
        "/Od",
        "/Zi",
        "/MT",
        "/D_DISABLE_STRING_ANNOTATION",
        "/D_DISABLE_VECTOR_ANNOTATION",
        "/DNOMINMAX",
        "/DWIN32_LEAN_AND_MEAN",
        "-fsanitize=fuzzer,address",
        "-Wno-everything",
        "/I..\\..\\src",
        "/Foout\\fz\\",
    ]
    steps = mkdir("out", "out\\fz")
    steps.append(rc("/nologo", "/fo", "out\\s2x_data.res", src("s2x_data.rc")[0]))
    steps.append(
        Step(
            "tool",
            [
                clang,
                *flags,
                "/Feout\\fuzz_net.exe",
                "fuzz_net.cpp",
                *FZ_NET,
                "out\\s2x_data.res",
                "ws2_32.lib",
                "user32.lib",
            ],
        )
    )
    for mod, main, mod_srcs, _ in FZ_MODS:
        steps.append(
            Step("tool", [clang, *flags, f"/Feout\\fuzz_{mod}.exe", main, *mod_srcs])
        )
    dll = _find_clang_asan_dll(clang)
    if dll is not None:
        steps.append(copy(str(dll), "out", optional=True))
    return steps


def fuzz_build_asan_replay(ctx: Ctx) -> list[Step]:
    cf = [
        "/nologo",
        "/utf-8",
        "/std:c++latest",
        "/arch:AVX2",
        "/EHsc",
        "/MD",
        "/W3",
        "/DNOMINMAX",
        "/DWIN32_LEAN_AND_MEAN",
        "/DFUZZ_REPLAY",
        "/I..\\..\\src",
        "/fsanitize=address",
        "/Zi",
        "/O1",
    ]
    steps = mkdir(
        "out\\asan",
        "out\\asan\\net",
        "out\\asan\\sg",
        "out\\asan\\sav",
        "out\\asan\\overlay",
        "out\\asan\\vault_tlv",
        "out\\asan\\npcb",
        "out\\asan\\seeds",
    )
    cl_exe = shutil.which("cl")
    dll_dir = Path(cl_exe).parent if cl_exe else Path()
    steps.append(copy(str(dll_dir / "clang_rt.asan_dynamic-x86_64.dll"), "out\\asan"))
    steps.append(rc("/nologo", "/fo", "out\\asan\\s2x_data.res", src("s2x_data.rc")[0]))
    steps.append(
        cl(
            *cf,
            "/Fd:out\\asan\\fuzz_net.pdb",
            "/Foout\\asan\\net\\",
            "/Feout\\asan\\fuzz_net.exe",
            "fuzz_net.cpp",
            *FZ_NET,
            "out\\asan\\s2x_data.res",
            "ws2_32.lib",
            "user32.lib",
        )
    )
    steps.append(
        cl(
            *BASE,
            "/MD",
            "/W3",
            "/DNOMINMAX",
            "/DWIN32_LEAN_AND_MEAN",
            "/I..\\..\\src",
            "/Foout\\asan\\sg\\",
            "/Feout\\asan\\seedgen.exe",
            "seedgen.cpp",
            *FZ_NET_SEED,
            "ws2_32.lib",
        )
    )
    steps.append(run("out\\asan\\seedgen.exe", "..\\net\\fixtures", "out\\asan\\seeds"))
    steps.append(run("out\\asan\\fuzz_net.exe", "--selftest"))
    steps.append(run("out\\asan\\fuzz_net.exe", "out\\asan\\seeds", "seeds", "regress"))
    mods = [
        (
            "sav",
            "fuzz_sav.cpp",
            src("s2m_savefile.cpp", "s2m_strip.cpp", "s2m_wsplice.cpp"),
            "seeds_sav",
        ),
        ("overlay", "fuzz_overlay.cpp", [], "seeds_overlay"),
        (
            "vault_tlv",
            "fuzz_vault_tlv.cpp",
            src("s2m_wpkg.cpp", "s2m_savefile.cpp"),
            "seeds_vault",
        ),
        ("npcb", "fuzz_npcb.cpp", src("s2r_bin.cpp"), "seeds_npcb"),
    ]
    for mod, main, mod_srcs, seeds in mods:
        steps.append(
            cl(
                *cf,
                f"/Fd:out\\asan\\fuzz_{mod}.pdb",
                f"/Foout\\asan\\{mod}\\",
                f"/Feout\\asan\\fuzz_{mod}.exe",
                main,
                *mod_srcs,
            )
        )
        steps.append(run(f"out\\asan\\fuzz_{mod}.exe", "--selftest"))
        steps.append(run(f"out\\asan\\fuzz_{mod}.exe", seeds))
    return steps


def items_build_test(ctx: Ctx) -> list[Step]:
    steps = [
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/Fe:test_items.exe",
            "test_items.cpp",
            *src(
                "s2m_items_inv.cpp",
                "s2m_items_art.cpp",
                "s2m_items_loot.cpp",
                "s2m_items_drop.cpp",
                "s2m_items_qg.cpp",
                "s2x_istate.cpp",
            ),
        ),
        run("test_items.exe"),
        cl(
            "/nologo",
            "/c",
            "/utf-8",
            "/std:c++latest",
            "/arch:AVX2",
            "/EHsc",
            ctx.mp,
            ctx.opt,
            "/W3",
            "/Fo:x0_check.obj",
            *src("s2m_items_x0.cpp"),
        ),
        Step("rm", ["*.obj"]),
    ]
    return steps


def m11_build_test(ctx: Ctx) -> list[Step]:
    return [
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/Fe:test_session.exe",
            "test_session.cpp",
            *src("s2m_session.cpp"),
        ),
        run("test_session.exe"),
        cl(
            "/nologo",
            "/c",
            "/utf-8",
            "/std:c++latest",
            "/arch:AVX2",
            "/EHsc",
            ctx.mp,
            ctx.opt,
            "/W3",
            "/Fo:x0_check.obj",
            *src("s2m_session_x0.cpp"),
        ),
        Step("rm", ["*.obj", "test_session.exe"]),
    ]


def log_build_test(ctx: Ctx) -> list[Step]:
    return mkdir("out") + [
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\log_test.exe",
            "log_test.cpp",
        ),
        run("out\\log_test.exe"),
    ]


def ui_build_test(ctx: Ctx) -> list[Step]:
    flags = ("/W4", "/permissive-", ctx.mp, ctx.opt, "/DNOMINMAX", "/I..\\..\\src")
    steps = mkdir("out", "out\\shared")
    steps.append(cl(*BASE, *flags, "/c", "/Foout\\shared\\", *src("s2x_uiq.cpp")))
    steps.append(
        cl(
            *BASE,
            *flags,
            "/Foout\\",
            "/Feout\\test_uiq.exe",
            "test_uiq.cpp",
            "out\\shared\\s2x_uiq.obj",
        )
    )
    steps.append(run("out\\test_uiq.exe"))
    steps.append(
        cl(
            *BASE,
            *flags,
            "/Foout\\",
            "/Feout\\test_tutl.exe",
            "test_tutl.cpp",
            "out\\shared\\s2x_uiq.obj",
        )
    )
    steps.append(run("out\\test_tutl.exe"))
    return steps


def orphans_build_test(ctx: Ctx) -> list[Step]:
    flags = ("/W4", ctx.mp, ctx.opt, "/DS2M_CONSOLE_PURE", "/I..\\..\\src", "/I.")
    steps = mkdir("out", "out\\shared")
    steps.append(
        cl(
            "/nologo",
            "/c",
            "/utf-8",
            "/std:c++latest",
            "/arch:AVX2",
            "/EHsc",
            *flags,
            "/Fo:out\\shared\\",
            "fake_or.cpp",
            *src("s2m_wshot.cpp"),
        )
    )
    steps.append(
        cl(
            *BASE,
            *flags,
            "/Fo:out\\",
            "/Fe:out\\test_orphans.exe",
            "test_orphans.cpp",
            "out\\shared\\fake_or.obj",
            "out\\shared\\s2m_wshot.obj",
            *src("s2m_aiwatch.cpp", "s2m_console.cpp"),
        )
    )
    steps.append(run("out\\test_orphans.exe", "console"))
    if "console-only" in ctx.extra:
        return steps
    steps += mkdir("out\\ply")
    steps.append(
        cl(
            *BASE,
            *flags,
            "/Fo:out\\ply\\",
            "/Fe:out\\test_ply.exe",
            "test_ply.cpp",
            "out\\shared\\fake_or.obj",
            "out\\shared\\s2m_wshot.obj",
        )
    )
    steps.append(run("out\\test_ply.exe"))
    return steps


def quest_build_test(ctx: Ctx) -> list[Step]:
    steps = mkdir("out")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/DS2M_QUEST_STANDALONE",
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_quest.exe",
            "test_quest.cpp",
            *src("s2m_quest_host.cpp", "s2m_quest_client.cpp"),
        )
    )
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/DWIN32_LEAN_AND_MEAN",
            "/DNOMINMAX",
            "/I..\\..\\src",
            "/c",
            *src("s2m_quest_host.cpp", "s2m_quest_client.cpp"),
            "/Foout\\",
        )
    )
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_solo_logic.exe",
            "test_solo_logic.cpp",
        )
    )
    steps.append(run("out\\test_solo_logic.exe"))
    return steps


def m5_build(ctx: Ctx) -> list[Step]:
    steps = mkdir("build")
    steps.append(
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/DS2M_QUEST_STANDALONE",
            "/I..\\..\\src",
            "/c",
            "/Fo:build\\",
            *src("s2m_quest_host.cpp", "s2m_quest_client.cpp"),
        )
    )
    steps.append(
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/I..\\..\\src",
            "/Fo:build\\",
            "/Fe:build\\test_world.exe",
            "test_world.cpp",
            *src("s2m_world.cpp"),
            "build\\s2m_quest_host.obj",
            "build\\s2m_quest_client.obj",
        )
    )
    steps.append(run("build\\test_world.exe", "selftest", "..\\..\\data"))
    return steps


def natlayer_build_test(ctx: Ctx) -> list[Step]:
    steps = mkdir("out")
    steps.append(py("mkrsp.py"))
    for f in ("s2n_nat_hooks", "s2n_nat_look", "s2n_nat_host", "s2n_nat_client"):
        steps.append(
            Step(
                "tool",
                [
                    "cl",
                    "/c",
                    "/arch:AVX2",
                    "@out\\cl.rsp",
                    ctx.opt,
                    f"/Foout\\{f}.tu.obj",
                    f"..\\..\\src\\{f}.cpp",
                ],
            )
        )
    steps.append(
        Step(
            "tool",
            [
                "cl",
                "/c",
                "/arch:AVX2",
                "@out\\cl.rsp",
                ctx.mp,
                ctx.opt,
                "/Foout\\",
                "test_natlayer.cpp",
            ],
        )
    )
    steps.append(
        Step(
            "tool",
            [
                "link",
                "/nologo",
                "/OUT:out\\test_natlayer.exe",
                "out\\test_natlayer.obj",
                "@out\\link.rsp",
                "/FORCE:UNRESOLVED",
                "/IGNORE:4088",
                "/MAP:out\\test_natlayer.map",
            ],
        )
    )
    steps.append(
        Step(
            "tool",
            ["dumpbin", "/imports", "out\\test_natlayer.exe"],
            out="out\\imports.txt",
            optional=True,
        )
    )
    steps.append(py("mkstub.py"))
    steps.append(
        Step(
            "tool",
            [
                "cl",
                "/nologo",
                "/utf-8",
                "/LD",
                "/Foout\\ui_stub.obj",
                "out\\ue4ss_stub.c",
                "/Fe:out\\UE4SS.dll",
                "/link",
                "/DEF:out\\ue4ss_stub.def",
                "/NOENTRY",
                "/IGNORE:4070",
            ],
        )
    )
    steps.append(run("out\\test_natlayer.exe"))
    return steps


def nat_build(ctx: Ctx) -> list[Step]:
    extra = {"mc": src("s2n_ag.cpp"), "bin": src("s2r_bin.cpp")}
    steps = mkdir("build")
    for t in (
        "mc",
        "gait",
        "mab",
        "abil",
        "dsdrop",
        "look",
        "qobj",
        "lockbehind",
        "l1",
        "bin",
        "npc",
        "wpn",
        "hand",
        "lookgen",
    ):
        steps.append(
            cl(
                *BASE,
                "/W3",
                ctx.mp,
                ctx.opt,
                "/Fo:build\\",
                f"/Fe:build\\test_nat_{t}.exe",
                f"test_nat_{t}.cpp",
                *extra.get(t, []),
            )
        )
        steps.append(run(f"build\\test_nat_{t}.exe"))
    return steps


def travel_build(ctx: Ctx) -> list[Step]:
    steps = mkdir("out")
    steps.append(
        cl(
            *BASE,
            "/W4",
            "/permissive-",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Fo" + "out\\",
            "/Feout\\test_travel.exe",
            "test_travel.cpp",
            *src("s2m_travel.cpp"),
        )
    )
    steps.append(run("out\\test_travel.exe"))
    return steps


def strip_build_test(ctx: Ctx) -> list[Step]:
    steps = mkdir("out")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_strip.exe",
            "test_strip.cpp",
            *src("s2m_strip.cpp"),
        )
    )
    steps.append(
        run(
            "out\\test_strip.exe",
            os.path.join(env("NOLA_OFFLINE_DIR"), "s1", "port", "oracle"),
        )
    )
    return steps


def strip_build_be(ctx: Ctx) -> list[Step]:
    off = env("NOLA_OFFLINE_DIR")
    steps = mkdir("out_be")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout_be\\",
            "/Feout_be\\test_strip_be.exe",
            "test_strip_be.cpp",
            *src("s2m_strip.cpp", "s2m_savefile.cpp", "s2m_wsplice.cpp"),
        )
    )
    steps.append(
        run(
            "out_be\\test_strip_be.exe",
            env("NOLA_OODLE_DLL"),
            os.path.join(off, "testsave", "be_26123434"),
            os.path.join(off, "testsave", "be_sav_26123434"),
        )
    )
    return steps


def savefile_build_be(ctx: Ctx) -> list[Step]:
    off = env("NOLA_OFFLINE_DIR")
    steps = mkdir("out_be")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout_be\\",
            "/Feout_be\\test_savefile_be.exe",
            "test_savefile_be.cpp",
            *src("s2m_savefile.cpp", "s2m_strip.cpp"),
        )
    )
    steps.append(
        run(
            "out_be\\test_savefile_be.exe",
            os.path.join(off, "testsave", "be_26123434"),
            "be_expect.tsv",
        )
    )
    return steps


def savefile_build_test(ctx: Ctx) -> list[Step]:
    off = env("NOLA_OFFLINE_DIR")
    spec = os.path.join(off, "s1", "reA")
    orc = os.path.join(off, "s1", "s1c_oracle")
    steps = mkdir("out")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_savefile.exe",
            "test_savefile.cpp",
            *src("s2m_savefile.cpp"),
        )
    )
    steps.append(py("oracle.py", spec, os.path.join(spec, "dec"), orc, "pairs.txt"))
    steps.append(
        run("out\\test_savefile.exe", os.path.join(spec, "dec"), orc, "pairs.txt")
    )
    return steps


def savefile_build_corpus(ctx: Ctx) -> list[Step]:
    steps = mkdir("out_corpus")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout_corpus\\",
            "/Feout_corpus\\test_savefile_corpus.exe",
            "test_savefile_corpus.cpp",
            *src("s2m_savefile.cpp", "s2m_strip.cpp", "s2m_wsplice.cpp"),
        )
    )
    steps.append(
        run(
            "out_corpus\\test_savefile_corpus.exe",
            env("NOLA_OODLE_DLL"),
            env("NOLA_SAVE_CORPUS"),
        )
    )
    return steps


def wsplice_build_be(ctx: Ctx) -> list[Step]:
    off = env("NOLA_OFFLINE_DIR")
    steps = mkdir("out_be")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout_be\\",
            "/Feout_be\\test_wsplice_be.exe",
            "test_wsplice_be.cpp",
            *src("s2m_wsplice.cpp", "s2m_strip.cpp", "s2m_savefile.cpp"),
        )
    )
    steps.append(
        run(
            "out_be\\test_wsplice_be.exe",
            env("NOLA_OODLE_DLL"),
            os.path.join(off, "testsave", "be_sav_26123434"),
            "c_33E3AF57.sav",
            "h_323723C1.sav",
            "h_BD2F5F99.sav",
        )
    )
    return steps


def wsplice_build_test(ctx: Ctx) -> list[Step]:
    off = env("NOLA_OFFLINE_DIR")
    steps = mkdir("out")
    steps.append(
        cl(
            *BASE,
            "/W4",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_wsplice.exe",
            "test_wsplice.cpp",
            *src("s2m_wsplice.cpp", "s2m_strip.cpp", "s2m_savefile.cpp"),
        )
    )
    steps.append(
        run(
            "out\\test_wsplice.exe",
            os.path.join(off, "s1", "reA", "dec"),
            os.path.join(off, "s1", "s1c_oracle"),
            "pairs.txt",
        )
    )
    return steps


def wpkg_build_test(ctx: Ctx) -> list[Step]:
    steps = mkdir("out")
    steps.append(
        cl(
            *BASE,
            "/W4",
            "/wd4100",
            ctx.mp,
            ctx.opt,
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_wpkg.exe",
            "test_wpkg.cpp",
            *src("s2m_wpkg.cpp", "s2m_savefile.cpp"),
        )
    )
    steps.append(run("out\\test_wpkg.exe", os.path.join("fixtures", "host_save.sav")))
    return steps


def x0_build_test(ctx: Ctx) -> list[Step]:
    steps = mkdir("out")
    steps.append(rc("/nologo", "/fo", "out\\s2x_data.res", src("s2x_data.rc")[0]))
    steps.append(
        cl(
            *BASE,
            "/W4",
            "/wd4100",
            ctx.mp,
            ctx.opt,
            "/DNOMINMAX",
            "/DWIN32_LEAN_AND_MEAN",
            "/I..\\..\\src",
            "/Foout\\",
            "/Feout\\test_x0.exe",
            "test_x0.cpp",
            "stubs.cpp",
            *src(
                "s2x_flags.cpp",
                "s2x_bridge.cpp",
                "s2x_io.cpp",
                "s2x_sched.cpp",
                "s2m_oodle.cpp",
            ),
            "out\\s2x_data.res",
            "user32.lib",
        )
    )
    return steps


def steam_build_test(ctx: Ctx) -> list[Step]:
    mode = ctx.mode or "full"
    out = "out_glue" if mode == "glue" else "out"
    ph = _polyhook_required(ctx) if mode in ("full", "glue") else None
    steps = mkdir(out, f"{out}\\shared", f"{out}\\glue")
    steps.append(
        cl(
            *BASE,
            ctx.mp,
            ctx.opt,
            "/W3",
            "/MD",
            "/LD",
            f"/Fo{out}\\",
            f"/Fe{out}\\steam_api64.dll",
            "fake_steam_api.cpp",
        )
    )
    if mode != "glue":
        steps += [
            copy(f"{out}\\steam_api64.dll", f"{out}\\fake_{x}.dll") for x in "bcde"
        ]
    steps.append(
        cl(
            "/nologo",
            "/c",
            "/utf-8",
            "/std:c++latest",
            "/arch:AVX2",
            "/EHsc",
            ctx.mp,
            ctx.opt,
            "/W3",
            "/MD",
            "/I..\\..\\src",
            f"/Fo{out}\\shared\\",
            *src(
                "s2r_steam.cpp",
                "s2r_net_relay.cpp",
                "s2r_net_hub.cpp",
                "s2r_net_bridge.cpp",
            ),
        )
    )
    objs = [
        f"{out}\\shared\\{n}.obj"
        for n in ("s2r_steam", "s2r_net_relay", "s2r_net_hub", "s2r_net_bridge")
    ]
    if mode in ("full", "core"):
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                "/W3",
                "/MD",
                "/I..\\..\\src",
                f"/Fo{out}\\",
                f"/Fe{out}\\steam_test.exe",
                "steam_test.cpp",
                *objs,
                "/link",
                f"{out}\\steam_api64.lib",
                "delayimp.lib",
                "/DELAYLOAD:steam_api64.dll",
                "ws2_32.lib",
            )
        )
    if mode in ("full", "glue"):
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                "/W3",
                "/MD",
                "/I..\\..\\src",
                *ph.cflags,
                f"/Fo{out}\\glue\\",
                f"/Fe{out}\\glue_steam_test.exe",
                "glue_steam_test.cpp",
                *src("s2r_x0.cpp", "s2r_steam_x0.cpp", "s2r_eos.cpp", "s2r_eos_x0.cpp"),
                *objs,
                "/link",
                f"{out}\\steam_api64.lib",
                "delayimp.lib",
                "/DELAYLOAD:steam_api64.dll",
                "ws2_32.lib",
                "bcrypt.lib",
                "user32.lib",
                *ph.libs,
            )
        )
    return steps


def net_build_test(ctx: Ctx) -> list[Step]:
    mode = ctx.mode or "full"
    out = "out_glue" if mode == "glue" else "out"
    if mode == "core" and ctx.if_missing and (ctx.tdir / out / "net_tool.exe").exists():
        return []
    ph = _polyhook_required(ctx) if mode in ("full", "glue") else None
    steps = mkdir(out, f"{out}\\shared")
    steps.append(
        cl(
            "/nologo",
            "/c",
            "/utf-8",
            "/std:c++latest",
            "/arch:AVX2",
            "/EHsc",
            ctx.mp,
            ctx.opt,
            "/W3",
            "/MD",
            "/I..\\..\\src",
            f"/Fo{out}\\shared\\",
            *src(
                "s2r_bin.cpp",
                "s2r_net_relay.cpp",
                "s2r_net_hub.cpp",
                "s2r_net_bridge.cpp",
            ),
        )
    )
    objs = [
        f"{out}\\shared\\{n}.obj"
        for n in ("s2r_bin", "s2r_net_relay", "s2r_net_hub", "s2r_net_bridge")
    ]
    if mode in ("full", "core") and not (
        ctx.if_missing and (ctx.tdir / out / "net_tool.exe").exists()
    ):
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                "/W3",
                "/MD",
                f"/Fo{out}\\",
                f"/Fe{out}\\net_tool.exe",
                "net_tool.cpp",
                *objs,
                "ws2_32.lib",
            )
        )
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                "/W3",
                "/MD",
                "/I..\\..\\src",
                f"/Fo{out}\\",
                f"/Fe{out}\\test_sxpace.exe",
                "test_sxpace.cpp",
            )
        )
        steps.append(run(f"{out}\\test_sxpace.exe"))
    if mode in ("full", "glue"):
        steps.append(
            cl(
                *BASE,
                ctx.mp,
                ctx.opt,
                "/W3",
                "/MD",
                "/I..\\..\\src",
                *ph.cflags,
                f"/Fo{out}\\",
                f"/Fe{out}\\glue_test.exe",
                "glue_test.cpp",
                *src("s2r_x0.cpp"),
                *objs,
                "ws2_32.lib",
                *ph.libs,
            )
        )
    return steps


def nbot_play(ctx: Ctx) -> list[Step]:
    import tempfile

    o = os.path.join(tempfile.gettempdir(), "nbot_play_test")
    steps = mkdir(o)
    steps.append(
        cl(
            *BASE,
            "/W4",
            "/O2",
            f"/Fo{o}\\",
            f"/Fe{o}\\test_nbot_play.exe",
            "test_nbot_play.cpp",
        )
    )
    steps.append(run(f"{o}\\test_nbot_play.exe", "quest_goals.tsv"))
    if os.path.isfile(r"C:\modding\s2dev\plugins\s2dev_api.h"):
        steps.append(
            cl(
                "/nologo",
                "/utf-8",
                "/O2",
                "/MT",
                "/arch:AVX2",
                "/EHsc",
                "/std:c++latest",
                "/DWIN32_LEAN_AND_MEAN",
                "/DNOMINMAX",
                r"/IC:\modding\s2dev\plugins",
                r"/IC:\modding\s2dev\plugins\nbot",
                "/LD",
                "nbot.cpp",
                f"/Fo{o}\\",
                f"/Fe{o}\\nbot_check.dll",
            )
        )
    return steps


reg("bodies/build_adapter", bodies_adapter, dir="src", opt=None)
reg("bodies/build_drsim", bodies_drsim, opt=None)
reg("m5/build_adapter", m5_adapter, dir="src", opt="/Od")
reg("pop/build_adapter", pop_adapter, dir="src", opt="/Od")
reg("lock/build_prod_check", lock_prod_check, dir="", opt="/Od")
reg("lock/build_test", lock_build_test, opt="/Od")
reg("eos/build_test", eos_build_test, opt="/Od")
reg("fuzz/build_test", fuzz_build_test, opt="/O2")
reg("fuzz/build_fuzz_msvc", fuzz_build_msvc, opt="/O2")
reg("fuzz/build_fuzz", fuzz_build_fuzz, opt=None)
reg("fuzz/build_asan_replay", fuzz_build_asan_replay, opt=None)
reg("items/build_test", items_build_test, opt="/Od")
reg("m11/build_test", m11_build_test, opt="/Od")
reg("log/build_test", log_build_test, opt="/Od")
reg("ui/build_test", ui_build_test, opt="/Od")
reg("orphans/build_test", orphans_build_test, opt="/Od", extra="custom")
reg("quest/build_test", quest_build_test, opt="/Od")
reg("m5/build", m5_build, opt="/Od")
reg("natlayer/build_test", natlayer_build_test, opt="/Od")
reg("nat/build", nat_build, opt="/Od")
reg("travel/build", travel_build, opt="/Od")
reg(
    "strip/build_test",
    strip_build_test,
    opt="/O2",
    extra="append",
    needs=("NOLA_OFFLINE_DIR",),
)
reg(
    "strip/build_be",
    strip_build_be,
    opt="/O2",
    needs=("NOLA_OFFLINE_DIR", "NOLA_OODLE_DLL"),
)
reg("savefile/build_be", savefile_build_be, opt="/Od", needs=("NOLA_OFFLINE_DIR",))
reg(
    "savefile/build_corpus",
    savefile_build_corpus,
    opt="/O2",
    needs=("NOLA_SAVE_CORPUS", "NOLA_OODLE_DLL"),
)
reg(
    "savefile/build_test",
    savefile_build_test,
    opt="/Od",
    extra="append",
    needs=("NOLA_OFFLINE_DIR",),
)
reg(
    "wsplice/build_be",
    wsplice_build_be,
    opt="/O2",
    needs=("NOLA_OFFLINE_DIR", "NOLA_OODLE_DLL"),
)
reg(
    "wsplice/build_test",
    wsplice_build_test,
    opt="/O2",
    extra="append",
    needs=("NOLA_OFFLINE_DIR",),
)
reg("wpkg/build_test", wpkg_build_test, opt="/Od", extra="replace")
reg("x0/build_test", x0_build_test, opt="/O2")
reg("steam/build_test", steam_build_test, opt="/Od", modes=("full", "core", "glue"))
reg("net/build_test", net_build_test, opt="/Od", modes=("full", "core", "glue"))
reg("tools/bench/nbot/build_play_test", nbot_play, dir="tools/bench/nbot", opt=None)


# ---------------------------------------------------------------------------
# Execution. cl/rc steps become edges of one build.ninja, with a content-keyed
# object cache shared across targets. Every other step runs in order in-process.
# ---------------------------------------------------------------------------

BUILD_DIR = REPO / "tests" / ".build"
OBJ_CACHE = BUILD_DIR / "obj"
NINJA_FILE = BUILD_DIR / "build.ninja"
ALIASES = {
    "steam_glue": "steam/build_test:glue",
    "net_glue": "net/build_test:glue",
    "wpkg": "wpkg/build_test",
    "nbot_play": "tools/bench/nbot/build_play_test",
}
# Characters that cmd.exe or the ninja file format would misread in a token.
_CMD_UNSAFE = frozenset('"%&|<>^$() \t')
_CSRC = (".c", ".cpp")
_RC_REF = re.compile(r'"([^"]+)"')
_PLANNED: dict[str, tuple[Path, list[Step]]] = {}
_PLAN_LOCK = threading.Lock()
_VS_READY = False


def lookup(name: str) -> tuple[Target, str | None]:
    base, _, mode = ALIASES.get(name, name).partition(":")
    t = TARGETS.get(base)
    if t is None:
        raise Fatal(f"unknown target {base!r}; see: test_build.py --list-targets", 2)
    if mode and mode not in t.modes:
        raise Fatal(
            f"{base} has no mode {mode!r}; modes: {', '.join(t.modes) or 'none'}", 2
        )
    return t, (mode or (t.modes[0] if t.modes else None))


def plan_key(name: str, if_missing: bool, extra: list[str]) -> str:
    base = ALIASES.get(name, name).partition(":")[0]
    _, mode = lookup(name)
    return "|".join([f"{base}:{mode or ''}", str(int(if_missing)), " ".join(extra)])


def _ensure_vs() -> None:
    global _VS_READY
    if not _VS_READY:
        vs_env()
        _VS_READY = True


def _ninja_exe() -> str:
    found = shutil.which("ninja")
    if found:
        return found
    vc = os.environ.get("VCINSTALLDIR", "")
    if vc:
        cand = (
            Path(vc).parent
            / "Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe"
        )
        if cand.is_file():
            return str(cand)
    raise Fatal("ninja not found: put it on PATH or install the VS CMake component", 1)


class _Ineligible(Exception):
    """The step stays in-process: ninja cannot express it safely."""


@dataclasses.dataclass(frozen=True)
class _Edge:
    outs: tuple[str, ...]
    rule: str  # cc | run
    ins: tuple[str, ...]
    cmd: str
    implicit: tuple[str, ...] = ()


def _safe_tok(tok: str) -> str:
    if tok.startswith("@") or tok.lower().startswith("/zs") or set(tok) & _CMD_UNSAFE:
        raise _Ineligible(tok)
    return tok


def _win(p: str | Path) -> str:
    return _safe_tok(os.path.normpath(str(p)).replace("/", "\\"))


def _posix_rel(p: str | Path) -> str:
    try:
        rel = os.path.relpath(os.path.normpath(str(p)), REPO).replace("\\", "/")
    except ValueError as e:  # different drive
        raise _Ineligible(str(p)) from e
    if rel == ".." or rel.startswith("../") or set(rel) & (_CMD_UNSAFE | {":"}):
        raise _Ineligible(rel)
    return rel


def _pkey(tdir: Path, tok: str) -> str:
    return os.path.normcase(os.path.normpath(os.path.join(tdir, tok)))


def _is_build_path(tok: str) -> bool:
    low = tok.lower()
    return any(p in low for p in ("out\\", "build\\", "out/", "build/"))


def _opt_value(tok: str) -> str:
    v = tok[3:].lstrip(":")
    if not v:
        raise _Ineligible(tok)
    return v


def _orig_obj(tdir: Path, fo: str | None, stem: str, nsrc: int) -> str:
    if fo is None:
        return os.path.join(tdir, stem + ".obj")
    if fo.endswith(("\\", "/")):
        return os.path.join(tdir, fo, stem + ".obj")
    if nsrc > 1:
        raise _Ineligible("one /Fo file for several sources")
    return os.path.join(tdir, fo)


def _cc_edge(src: str, tdir: Path, flags: list[str], zi: bool) -> tuple[_Edge, str]:
    # No cd: the command depends only on source and flags, so two targets that
    # compile the same source the same way share one edge and one object.
    abs_src = os.path.normpath(os.path.join(tdir, src))
    if not os.path.isfile(abs_src):
        raise _Ineligible(src)
    stem = Path(src).stem
    digest = hashlib.sha1(
        "\0".join([os.path.normcase(abs_src), *flags]).encode()
    ).hexdigest()[:16]
    cdir = OBJ_CACHE / digest
    obj = cdir / (stem + ".obj")
    cmd_flags = list(flags)
    if zi:
        cmd_flags.append("/Fd" + _win(cdir / (stem + ".pdb")))
    cmd = f"cl /nologo {' '.join(cmd_flags)} /showIncludes /c {_win(abs_src)} /Fo{_win(obj)}"
    return _Edge((_posix_rel(obj),), "cc", (_posix_rel(abs_src),), cmd), str(obj)


def _cl_edges(
    argv: list[str], tdir: Path, products: dict[str, tuple[str, str]]
) -> tuple[list[_Edge], list[tuple[str, _Edge]]]:
    args = [_safe_tok(a) for a in argv[1:]]
    low = [a.lower() for a in args]
    cut = low.index("/link") if "/link" in low else len(args)
    head, tail = args[:cut], args[cut + 1 :]
    if any(_is_build_path(a) for a in tail):
        raise _Ineligible("linker output path")
    compile_only = "/c" in low[:cut]
    fo = fe = fd = None
    flags: list[str] = []
    srcs: list[str] = []
    objs: list[str] = []
    for a in head:
        la = a.lower()
        if la.startswith("/fo"):
            fo = _opt_value(a)
        elif la.startswith("/fe"):
            fe = _opt_value(a)
        elif la.startswith("/fd"):
            fd = _opt_value(a)
        elif la in ("/c", "/nologo") or la.startswith("/mp"):
            continue
        elif not a.startswith("/") and la.endswith(_CSRC):
            srcs.append(a)
        elif not a.startswith("/") and la.endswith((".obj", ".res")):
            objs.append(a)
        elif a.startswith("/I") and len(a) > 2:
            flags.append("/I" + _win(os.path.join(tdir, a[2:])))
        elif (
            not a.startswith("/") or _is_build_path(a) or any(c in a[1:] for c in "\\/")
        ):
            # A relative path flag would resolve against the wrong directory.
            raise _Ineligible(a)
        else:
            flags.append(a)
    if not srcs and not objs:
        raise _Ineligible("no inputs")
    if compile_only and (objs or fe is not None or not srcs):
        raise _Ineligible("compile-only shape")
    zi = any(f.lower() == "/zi" for f in flags)
    ld = any(f.lower() == "/ld" for f in flags)
    edges: list[_Edge] = []
    copies: list[tuple[str, _Edge]] = []
    cache_objs: list[str] = []
    for s in srcs:
        edge, cache = _cc_edge(s, tdir, flags, zi)
        edges.append(edge)
        cache_objs.append(cache)
        orig = _orig_obj(tdir, fo, Path(s).stem, len(srcs))
        if compile_only:
            products[_pkey(tdir, orig)] = (_posix_rel(cache), _win(cache))
        copies.append(
            (
                Path(orig).name.lower(),
                _Edge(
                    (_posix_rel(orig),),
                    "run",
                    (_posix_rel(cache),),
                    f"copy /Y {_win(cache)} {_win(orig)}",
                ),
            )
        )
    if compile_only:
        return edges, copies
    if fe is None:
        raise _Ineligible("link without /Fe")
    exe = os.path.join(tdir, fe)
    ins = [_posix_rel(c) for c in cache_objs]
    obj_args = [_win(c) for c in cache_objs]
    for o in objs:
        key = _pkey(tdir, o)
        if key not in products:
            raise _Ineligible(o)
        rel, win_path = products[key]
        ins.append(rel)
        obj_args.append(win_path)
    outs = [_posix_rel(exe)]
    if ld and not any(t.lower().startswith("/implib") for t in tail):
        outs.append(_posix_rel(os.path.splitext(exe)[0] + ".lib"))
    parts = ["cl", *flags, *obj_args, "/Fe" + _win(exe)]
    if fd is not None:
        parts.append("/Fd" + _win(os.path.join(tdir, fd)))
    if cut < len(args):
        parts += ["/link", *tail]
    cmd = f"cd /d {_win(tdir)} && " + " ".join(parts)
    edges.append(_Edge(tuple(outs), "run", tuple(ins), cmd))
    return edges, copies


def _rc_resources(rc_abs: str) -> tuple[str, ...]:
    base = os.path.dirname(rc_abs)
    refs: set[str] = set()
    with open(rc_abs, encoding="utf-8", errors="replace") as fh:
        for m in _RC_REF.finditer(fh.read()):
            p = os.path.normpath(os.path.join(base, m.group(1).replace("\\", "/")))
            if os.path.isfile(p):
                refs.add(_posix_rel(p))
    return tuple(sorted(refs))


def _rc_edges(
    argv: list[str], tdir: Path, products: dict[str, tuple[str, str]]
) -> list[_Edge]:
    args = [_safe_tok(a) for a in argv[1:]]
    low = [a.lower() for a in args]
    if "/fo" not in low or low.index("/fo") + 1 >= len(args):
        raise _Ineligible("rc without /fo")
    j = low.index("/fo")
    srcs = [a for a in args if a.lower().endswith(".rc")]
    if len(srcs) != 1:
        raise _Ineligible("rc needs one .rc")
    out_abs = os.path.join(tdir, args[j + 1])
    rc_abs = os.path.join(tdir, srcs[0])
    keep = [a for k, a in enumerate(args) if k not in (j, j + 1) and a != srcs[0]]
    cmd = (
        f"cd /d {_win(tdir)} && rc {' '.join(keep)} /fo {_win(out_abs)} {_win(rc_abs)}"
    )
    out_rel = _posix_rel(out_abs)
    products[_pkey(tdir, args[j + 1])] = (out_rel, _win(out_abs))
    return [_Edge((out_rel,), "run", (_posix_rel(rc_abs),), cmd, _rc_resources(rc_abs))]


def _split(steps: list[Step], tdir: Path) -> tuple[list[_Edge], list[Step]]:
    """Split one target's steps into ninja edges and the in-process remainder."""
    products: dict[str, tuple[str, str]] = {}
    edges: list[_Edge] = []
    copies: list[tuple[str, _Edge]] = []
    rest: list[Step] = []
    for st in steps:
        tool = st.argv[0].lower() if st.kind == "tool" and st.argv else ""
        if st.optional or st.out or tool not in ("cl", "rc"):
            rest.append(st)
            continue
        trial = dict(products)
        _with_out_dirs(st.argv, tdir)
        try:
            if tool == "cl":
                new, new_copies = _cl_edges(st.argv, tdir, trial)
            else:
                new, new_copies = _rc_edges(st.argv, tdir, trial), []
        except _Ineligible:
            rest.append(st)
            continue
        products = trial
        edges += new
        copies += new_copies
    # Objects are copied into the target dir only when an in-process step reads them by name.
    used = {Path(t).name.lower() for st in rest for t in st.argv}
    edges += [e for base, e in copies if base in used]
    return edges, rest


def _merge(owner: dict[str, _Edge], edges: list[_Edge]) -> None:
    staged: dict[str, _Edge] = {}
    for e in edges:
        for o in e.outs:
            prev = owner.get(o) or staged.get(o)
            if prev is not None and prev != e:
                raise Fatal(f"output {o} is produced by two different steps", 2)
            staged[o] = e
    owner.update(staged)


def _ninja_text(edges: list[_Edge]) -> str:
    lines = [
        "ninja_required_version = 1.7",
        f"builddir = {BUILD_DIR.relative_to(REPO).as_posix()}",
        "",
        "rule cc",
        "  command = $cmd",
        "  deps = msvc",
        "  description = CC $out",
        "",
        "rule run",
        '  command = cmd /d /s /c "$cmd"',
        "  description = BUILD $out",
        "",
    ]
    seen: set[tuple[str, ...]] = set()
    for e in edges:
        if e.outs in seen:
            continue
        seen.add(e.outs)
        impl = (" | " + " ".join(e.implicit)) if e.implicit else ""
        lines.append(f"build {' '.join(e.outs)}: {e.rule} {' '.join(e.ins)}{impl}")
        lines.append(f"  cmd = {e.cmd}")
        lines.append("")
    return "\n".join(lines) + "\n"


def _resolve(name: str) -> tuple[Target, str | None, Path]:
    target, mode = lookup(name)
    for var in target.needs:
        if not os.environ.get(var):
            raise Fatal(f"{var} is not set - see tests/README.md", 2)
    return target, mode, REPO / target.dir


def _ctx(
    target: Target, mode: str | None, tdir: Path, if_missing: bool, extra: list[str]
) -> Ctx:
    return Ctx(
        tdir=tdir,
        mode=mode,
        opt=target.opt
        if target.opt is None
        else (os.environ.get("NOLA_TEST_OPT") or target.opt),
        mp=os.environ.get("NOLA_CL_MP") or "/MP",
        if_missing=if_missing,
        extra=extra,
        dry=False,
    )


def prebuild_batch(
    specs: list[tuple[str, bool, tuple[str, ...]]],
    jobs: int | None = None,
    out: TextIO | None = None,
) -> dict[str, Exception]:
    """Plan (name, if_missing, extra) specs and run one ninja build for them.

    Returns failures keyed by planning key; a key is absent when all of its
    outputs were produced. Skip means the target does not apply here; Fatal
    means it failed. Main thread only: this mutates os.environ and rewrites
    NINJA_FILE.
    """
    out = out or sys.stdout
    _ensure_vs()
    failures: dict[str, Exception] = {}
    owner: dict[str, _Edge] = {}
    planned: dict[str, tuple[Path, list[Step], tuple[str, ...]]] = {}
    for name, if_missing, extra in specs:
        key = plan_key(name, if_missing, list(extra))
        try:
            target, mode, tdir = _resolve(name)
            steps = target.fn(_ctx(target, mode, tdir, if_missing, list(extra)))
            edges, rest = _split(steps, tdir)
            _merge(owner, edges)
        except (Skip, Fatal) as e:
            failures[key] = e
            continue
        outs = tuple(sorted({o for e in edges for o in e.outs}))
        planned[key] = (tdir, rest, outs)
    if owner:
        for o in owner:
            (REPO / o).parent.mkdir(parents=True, exist_ok=True)
        BUILD_DIR.mkdir(parents=True, exist_ok=True)
        NINJA_FILE.write_text(_ninja_text(list(owner.values())), encoding="utf-8")
        cmd = [_ninja_exe(), "-f", str(NINJA_FILE), "-k", "0"]
        if jobs:
            cmd += ["-j", str(jobs)]
        proc = subprocess.run(
            cmd,
            cwd=REPO,
            capture_output=True,
            text=True,
            errors="replace",
            check=False,
        )
        text = proc.stdout + proc.stderr
        out.write(text)
        # ninja names every failed edge's outputs; dependents of a failure show up as missing outputs.
        failed = {
            o
            for line in text.splitlines()
            if line.startswith("FAILED: ")
            for o in line[len("FAILED: ") :].split()
        }
        for key in list(planned):
            tdir, rest, outs = planned[key]
            bad = [o for o in outs if o in failed or not (REPO / o).exists()]
            if bad or (proc.returncode and not failed):
                why = " ".join(bad) or f"ninja exited {proc.returncode}"
                failures[key] = Fatal(f"build failed: {why}", 1)
                del planned[key]
    with _PLAN_LOCK:
        for key, (tdir, rest, _) in planned.items():
            _PLANNED[key] = (tdir, rest)
    return failures


def _with_out_dirs(argv: list[str], tdir: Path) -> None:
    """Create the directories compiler and rc outputs go to; ninja does not mkdir."""
    for tok in argv:
        low = tok.lower()
        if not low.startswith(("/fo", "/fe", "/fd")) or len(tok) <= 3:
            continue
        v = tok[3:].lstrip(":")
        p = tdir / v
        (p if v.endswith(("\\", "/")) else p.parent).mkdir(parents=True, exist_ok=True)


def _resolve_exe(argv: list[str], tdir: Path) -> list[str]:
    """Run an exe built into tdir; anything else resolves through PATH."""
    cand = tdir / argv[0]
    if cand.is_file():
        return [str(cand), *argv[1:]]
    return list(argv)


def execute(
    steps: list[Step], tdir: Path, no_run: bool, sink: list[str] | None = None
) -> int:
    for st in steps:
        if st.kind == "run" and no_run:
            continue
        if st.kind == "mkdir":
            (tdir / st.argv[0]).mkdir(parents=True, exist_ok=True)
            continue
        if st.kind == "copy":
            s, d = Path(st.argv[0]), tdir / st.argv[1]
            if not s.is_absolute():
                s = tdir / s
            if s.is_file():
                shutil.copy(s, d)
            elif not st.optional:
                _say(f"ERROR: missing {s}", sink)
                return 1
            continue
        if st.kind == "rm":
            for pat in st.argv:
                for p in glob.glob(str(tdir / pat)):
                    os.remove(p)
            continue
        if st.kind == "tool":
            _with_out_dirs(st.argv, tdir)
            argv = st.argv
        elif st.kind == "py":
            argv = [sys.executable, "-I", str(tdir / st.argv[0]), *st.argv[1:]]
        else:
            argv = _resolve_exe(st.argv, tdir)
        if st.out:
            with open(tdir / st.out, "w") as out:
                rc = _run_proc(argv, tdir, out, sink)
        else:
            rc = _run_proc(argv, tdir, None, sink)
        if rc != 0 and not st.optional:
            _say(f"FAILED ({rc}): {subprocess.list2cmdline(argv)}", sink)
            return 1
    return 0


def run_target(
    name: str,
    no_run: bool = False,
    if_missing: bool = False,
    extra: list[str] | None = None,
    sink: list[str] | None = None,
) -> int:
    """Build (through ninja) and run one target. Raises Skip or Fatal.

    With sink, output is captured into it and the target must already be
    prebuilt: prebuild_batch runs on the main thread only.
    """
    extra = list(extra or [])
    target, _ = lookup(name)
    if extra and target.extra == "none":
        raise Fatal(f"{name} takes no extra arguments", 2)
    key = plan_key(name, if_missing, extra)
    with _PLAN_LOCK:
        planned = _PLANNED.get(key)
    if planned is None:
        if sink is not None:
            raise Fatal(f"{name} was not prebuilt", 2)
        failure = prebuild_batch([(name, if_missing, tuple(extra))]).get(key)
        if failure is not None:
            raise failure
        with _PLAN_LOCK:
            planned = _PLANNED[key]
    tdir, rest = planned
    steps = [dataclasses.replace(s, argv=list(s.argv)) for s in rest]
    if extra and target.extra in ("append", "replace"):
        runs = [s for s in steps if s.kind == "run"]
        if not runs:
            raise Fatal(f"{name} has no run step to receive arguments", 2)
        if target.extra == "append":
            runs[-1].argv += extra
        else:
            runs[-1].argv = [runs[-1].argv[0], *extra]
    return execute(steps, tdir, no_run, sink)


def _run_proc(
    argv: list[str], cwd: Path, out_fh: TextIO | None, sink: list[str] | None
) -> int:
    if sink is None:
        return subprocess.run(argv, cwd=cwd, stdout=out_fh, check=False).returncode
    proc = subprocess.run(
        argv,
        cwd=cwd,
        stdout=out_fh if out_fh is not None else subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        errors="replace",
        check=False,
    )
    sink.extend(t for t in (proc.stdout, proc.stderr) if t)
    return proc.returncode


def _say(msg: str, sink: list[str] | None) -> None:
    if sink is None:
        print(msg, file=sys.stderr)
    else:
        sink.append(msg + "\n")


def inputs(name: str) -> list[str]:
    """Repo-relative source and data files a target reads, for change detection."""
    target, mode = lookup(name)
    tdir = REPO / target.dir
    ctx = Ctx(
        tdir=tdir,
        mode=mode,
        opt=target.opt,
        mp="/MP",
        if_missing=False,
        extra=[],
        dry=True,
    )
    try:
        steps = target.fn(ctx)
    except Skip:
        return []
    found: set[str] = set()
    for st in steps:
        if st.kind not in ("tool", "run", "py"):
            continue
        for tok in st.argv:
            if not tok.lower().endswith(SRC_SUFFIXES):
                continue
            norm = os.path.normpath(os.path.join(tdir, tok))
            if (
                os.path.relpath(norm, tdir)
                .replace("\\", "/")
                .startswith(("out/", "out_glue/", "build/"))
            ):
                continue  # generated at build time, e.g. natlayer's out/ue4ss_stub.c
            found.add(norm)
    return sorted(os.path.relpath(p, REPO).replace("\\", "/") for p in found)


def _report(failures: dict[str, Exception]) -> int:
    rc = 0
    for key, err in failures.items():
        name = key.split("|", 1)[0]
        if isinstance(err, Skip):
            print(f"SKIP: {name}: {err}")
            rc = rc or SKIP_RC
        else:
            print(f"ERROR: {name}: {err}", file=sys.stderr)
            rc = 1
    return rc


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    extra: list[str] = []
    if "--" in argv:
        cut = argv.index("--")
        argv, extra = argv[:cut], argv[cut + 1 :]
    ap = argparse.ArgumentParser(description="Build and run native test targets.")
    ap.add_argument(
        "--list-targets", action="store_true", help="print targets and aliases"
    )
    ap.add_argument(
        "--build", nargs="+", metavar="NAME", help="prebuild targets in one ninja run"
    )
    ap.add_argument(
        "--run",
        metavar="NAME",
        help="build and run one target; args after -- go to its run step",
    )
    ap.add_argument(
        "--asan-fuzz", action="store_true", help="build and run fuzz/build_asan_replay"
    )
    ap.add_argument(
        "--fuzz-build", choices=("msvc", "clang"), help="build the libFuzzer harness"
    )
    ap.add_argument("--no-run", action="store_true", help="with --run: compile only")
    ap.add_argument(
        "--if-missing",
        action="store_true",
        help="net/build_test: skip net_tool when present",
    )
    ap.add_argument("--jobs", type=int, default=None, help="with --build: ninja -j N")
    ns = ap.parse_args(argv)
    if ns.list_targets:
        for name in sorted(TARGETS):
            t = TARGETS[name]
            suffix = f"  (modes: {', '.join(t.modes)})" if t.modes else ""
            print(f"{name}{suffix}")
        for alias in sorted(ALIASES):
            print(f"{alias} -> {ALIASES[alias]}")
        return 0
    if extra and not ns.run:
        ap.error("arguments after -- need --run")
    if ns.build:
        return _report(
            prebuild_batch([(n, ns.if_missing, ()) for n in ns.build], ns.jobs)
        )
    if ns.fuzz_build:
        name = "fuzz/build_fuzz_msvc" if ns.fuzz_build == "msvc" else "fuzz/build_fuzz"
        return _report(prebuild_batch([(name, False, ())]))
    name = "fuzz/build_asan_replay" if ns.asan_fuzz else ns.run
    if name is None:
        ap.error("choose --list-targets, --build, --run, --asan-fuzz or --fuzz-build")
    try:
        return run_target(name, ns.no_run, ns.if_missing, extra)
    except Skip as e:
        print(f"SKIP: {e}")
        return SKIP_RC
    except Fatal as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return e.code


if __name__ == "__main__":
    sys.exit(main())
