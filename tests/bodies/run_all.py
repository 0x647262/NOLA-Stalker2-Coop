import concurrent.futures
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import test_build

# (target, exe stem run here after the build). A None stem means test_build
# either runs the binary itself or the target is compile-only with no run.
JOBS = [
    ("bodies/build_hold", "test_hold"),
    ("bodies/build_views", None),
    ("bodies/build_wdwatch", None),
    ("bodies/build_yaw", "test_yaw"),
    ("bodies/build_pend", "test_pend"),
    ("bodies/build_wsock", "test_wsock"),
    ("bodies/build_ro", "test_ro"),
    ("bodies/build_cgcmc", "test_cgcmc"),
    ("bodies/build_avbones", "test_avbones"),
    ("bodies/build_tgthb", "test_tgthb"),
    ("bodies/build_r7b", None),
    ("bodies/build_modanim", "test_modanim"),
    ("bodies/build_pcmark", "test_pcmark"),
    ("bodies/build_t5vis", "test_t5vis"),
    ("bodies/build_farbody", "test_farbody"),
    ("bodies/build_mvring", "test_mvring"),
]
TARGETS = [name for name, _ in JOBS]


def run_exe(stem, sink):
    r = subprocess.run(
        [str(HERE / "out" / f"{stem}.exe")],
        cwd=HERE,
        capture_output=True,
        text=True,
        errors="replace",
        stdin=subprocess.DEVNULL,
        check=False,
    )
    sink.append(r.stdout + "\n" + r.stderr)
    return r.returncode


def run_job(job, failures):
    name, stem = job
    sink: list[str] = []
    try:
        err = failures.get(test_build.plan_key(name, False, []))
        if err is not None:
            raise err
        rc = test_build.run_target(name, sink=sink)
        if rc == 0 and stem:
            rc = run_exe(stem, sink)
    except test_build.Skip as e:
        sink.append(f"SKIP: {e}\n")
        rc = test_build.SKIP_RC
    except test_build.Fatal as e:
        sink.append(f"ERROR: {e}\n")
        rc = e.code
    return rc, "".join(sink)


def main():
    failures = test_build.prebuild_batch([(t, False, ()) for t in TARGETS])
    workers = min(len(JOBS), os.cpu_count() or 4)
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        results = list(ex.map(lambda j: run_job(j, failures), JOBS))
    rc = 0
    for code, text in results:
        if text.strip():
            print(text.rstrip())
        if code not in (0, test_build.SKIP_RC) and rc == 0:
            rc = code
    return rc


if __name__ == "__main__":
    sys.exit(main())
