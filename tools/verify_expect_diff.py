#!/usr/bin/env python3
"""Verify that modified .expect and _spec.txt files have zero non-LOG diffs."""

import argparse
import difflib
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
LOG_LINE_RE = re.compile(rb"^(?:(?:h|c\d+) )?(?:LOG[ \t]|\[NOLA:)")
TARGET_SUFFIXES = (".expect", "_spec.txt")


def is_target(path_str: str) -> bool:
    return path_str.endswith(TARGET_SUFFIXES)


def non_log_lines(raw: bytes) -> list[bytes]:
    lines = raw.replace(b"\r\n", b"\n").split(b"\n")
    return [ln for ln in lines if not LOG_LINE_RE.match(ln)]


def git_bytes(*args: str) -> tuple[int, bytes, bytes]:
    r = subprocess.run(
        ["git", "-C", str(REPO), *args],
        capture_output=True,
        stdin=subprocess.DEVNULL,
        check=False,
    )
    return r.returncode, r.stdout, r.stderr


def modified_targets(base: str) -> list[str]:
    rc, out, err = git_bytes("diff", "--name-only", "--diff-filter=M", base)
    if rc != 0:
        sys.stderr.write(err.decode("utf-8", errors="replace"))
        sys.exit(2)
    files = []
    for raw in out.decode("utf-8", errors="replace").splitlines():
        p = raw.strip().replace("\\", "/")
        if p and is_target(p):
            files.append(p)
    return sorted(files)


def normalize_rel(p: str) -> str:
    path = Path(p)
    if path.is_absolute():
        return path.resolve().relative_to(REPO.resolve()).as_posix()
    return path.as_posix().lstrip("./")


def check_file(base: str, rel: str) -> bool:
    rc, base_raw, err = git_bytes("show", f"{base}:{rel}")
    if rc != 0:
        print(
            f"FAIL {rel}: not found in {base} ({err.decode('utf-8', errors='replace').strip()})"
        )
        return False
    work_path = REPO / rel
    if not work_path.is_file():
        print(f"FAIL {rel}: missing in working tree")
        return False
    work_raw = work_path.read_bytes()

    base_lines = non_log_lines(base_raw)
    work_lines = non_log_lines(work_raw)
    if base_lines == work_lines:
        return True

    print(f"FAIL {rel}: non-LOG behavioral diff detected")
    base_txt = [ln.decode("utf-8", errors="replace") for ln in base_lines]
    work_txt = [ln.decode("utf-8", errors="replace") for ln in work_lines]
    for d in difflib.unified_diff(
        base_txt,
        work_txt,
        fromfile=f"{base}:{rel} (non-LOG)",
        tofile=f"work:{rel} (non-LOG)",
        lineterm="",
        n=2,
    ):
        print("  " + d)
    return False


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Assert 100%% byte-identical non-LOG lines in modified .expect / _spec.txt files."
    )
    ap.add_argument(
        "--base", default="HEAD", help="Git base ref to diff against (default: HEAD)"
    )
    ap.add_argument(
        "files",
        nargs="*",
        help="Specific .expect / _spec.txt files to check (default: all git-modified)",
    )
    args = ap.parse_args()

    if args.files:
        targets = [normalize_rel(f) for f in args.files]
    else:
        targets = modified_targets(args.base)

    diffs = 0
    for rel in targets:
        if not check_file(args.base, rel):
            diffs += 1

    if diffs == 0:
        print(f"PASS verify_expect_diff: {len(targets)} files checked, 0 non-LOG diffs")
        return 0
    print(f"FAIL verify_expect_diff: {diffs}/{len(targets)} files have non-LOG diffs")
    return 1


if __name__ == "__main__":
    sys.exit(main())
