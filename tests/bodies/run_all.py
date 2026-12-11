import concurrent.futures
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SKIP_RC = 77

JOBS = [
    (["cmd.exe", "/c", "build_hold.bat"], [os.path.join(HERE, "out", "test_hold.exe")]),
    (["cmd.exe", "/c", "build_views.bat"], None),
    (["cmd.exe", "/c", "build_wdwatch.bat"], None),
    (["cmd.exe", "/c", "build_yaw.bat"], [os.path.join(HERE, "out", "test_yaw.exe")]),
    (["cmd.exe", "/c", "build_adapter.bat"], None),
    (["cmd.exe", "/c", "build_pend.bat"], [os.path.join(HERE, "out", "test_pend.exe")]),
    (
        ["cmd.exe", "/c", "build_wsock.bat"],
        [os.path.join(HERE, "out", "test_wsock.exe")],
    ),
    (["cmd.exe", "/c", "build_ro.bat"], [os.path.join(HERE, "out", "test_ro.exe")]),
    (
        ["cmd.exe", "/c", "build_cgcmc.bat"],
        [os.path.join(HERE, "out", "test_cgcmc.exe")],
    ),
    (
        ["cmd.exe", "/c", "build_avbones.bat"],
        [os.path.join(HERE, "out", "test_avbones.exe")],
    ),
    (
        ["cmd.exe", "/c", "build_tgthb.bat"],
        [os.path.join(HERE, "out", "test_tgthb.exe")],
    ),
    (["cmd.exe", "/c", "build_r7b.bat"], None),
    (
        ["cmd.exe", "/c", "build_modanim.bat"],
        [os.path.join(HERE, "out", "test_modanim.exe")],
    ),
    (
        ["cmd.exe", "/c", "build_pcmark.bat"],
        [os.path.join(HERE, "out", "test_pcmark.exe")],
    ),
    (
        ["cmd.exe", "/c", "build_t5vis.bat"],
        [os.path.join(HERE, "out", "test_t5vis.exe")],
    ),
]


def run_job(job):
    build_cmd, exe_cmd = job
    out = []
    r = subprocess.run(
        build_cmd,
        check=False,
        cwd=HERE,
        capture_output=True,
        stdin=subprocess.DEVNULL,
    )
    out.append((r.stdout + b"\n" + r.stderr).decode("utf-8", "replace"))
    if r.returncode == SKIP_RC:
        return SKIP_RC, "\n".join(out)
    if r.returncode != 0:
        return r.returncode, "\n".join(out)
    if exe_cmd:
        r2 = subprocess.run(
            exe_cmd,
            check=False,
            cwd=HERE,
            capture_output=True,
            stdin=subprocess.DEVNULL,
        )
        out.append((r2.stdout + b"\n" + r2.stderr).decode("utf-8", "replace"))
        return r2.returncode, "\n".join(out)
    return 0, "\n".join(out)


def main():
    workers = min(len(JOBS), os.cpu_count() or 4)
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        results = list(ex.map(run_job, JOBS))
    rc = 0
    for code, text in results:
        if text.strip():
            print(text.rstrip())
        if code not in (0, SKIP_RC) and rc == 0:
            rc = code
    return rc


if __name__ == "__main__":
    sys.exit(main())
