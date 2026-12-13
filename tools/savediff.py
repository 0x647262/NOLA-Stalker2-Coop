"""Field-by-field diff of two Stalker 2 saves, or of a joiner's save against the host's.

    uv run --no-project python tools/savediff.py A.sav B.sav
    uv run --no-project python tools/savediff.py --joiner JOINER.sav HOST.sav

A file may be a save container (.sav) or an already decoded raw. Containers need an Oodle DLL: pass
--oodle <path>, set NOLA_OODLE_DLL, or keep one at .tools/repak/bin/oo2core_9_win64.dll.
The first run compiles tools/savediff.cpp into tests/.build/savediff (needs the MSVC build tools).
"""

import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SRC = REPO / "src"
EXE = REPO / "tests" / ".build" / "savediff" / "savediff.exe"
DEPS = [
    REPO / "tools" / "savediff.cpp",
    REPO / "tests" / "savefile" / "oodle_codec.h",
    SRC / "s2m_savefile.cpp",
    SRC / "s2m_savefile.h",
    SRC / "s2m_wsplice.cpp",
    SRC / "s2m_wsplice.h",
    SRC / "s2m_strip.cpp",
    SRC / "s2m_strip.h",
]


def build() -> None:
    if EXE.is_file() and EXE.stat().st_mtime >= max(p.stat().st_mtime for p in DEPS):
        return
    sys.path.insert(0, str(REPO / "tests"))
    import test_build

    test_build.vs_env()
    out = EXE.parent
    out.mkdir(parents=True, exist_ok=True)
    cmd = [
        "cl",
        *test_build.BASE,
        "/W4",
        "/O2",
        "/MP4",
        f"/I{SRC}",
        f"/Fo:{out}\\",
        f"/Fe:{EXE}",
        str(REPO / "tools" / "savediff.cpp"),
        str(SRC / "s2m_savefile.cpp"),
        str(SRC / "s2m_wsplice.cpp"),
        str(SRC / "s2m_strip.cpp"),
    ]
    done = subprocess.run(cmd, cwd=out, capture_output=True, text=True, check=False)
    if done.returncode != 0:
        sys.stderr.write(done.stdout + done.stderr)
        raise SystemExit(done.returncode)


def main(argv: list[str]) -> int:
    build()
    env = dict(os.environ)
    fallback = REPO / ".tools" / "repak" / "bin" / "oo2core_9_win64.dll"
    if "NOLA_OODLE_DLL" not in env and fallback.is_file():
        env["NOLA_OODLE_DLL"] = str(fallback)
    return subprocess.run([str(EXE), *argv], env=env, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
