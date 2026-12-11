"""Locate or build/cache trumank's repak CLI (MIT/Apache-2.0) via cargo.

Usage:
  uv run --no-project python -I tools/repak_bootstrap.py --print-path
  uv run --no-project python -I tools/repak_bootstrap.py --cache-dir <dir>
"""

import argparse
import os
import shutil
import subprocess
import sys


def find_repak(cache_dir):
    env_p = os.environ.get("REPAK", "").strip()
    if env_p and os.path.isfile(env_p):
        return os.path.abspath(env_p)
    cands = [
        os.path.join(cache_dir, "bin", "repak.exe"),
        os.path.join(cache_dir, "repak.exe"),
        shutil.which("repak"),
        os.path.join(os.path.expanduser("~"), ".cargo", "bin", "repak.exe"),
    ]
    for p in cands:
        if p and os.path.isfile(p):
            return os.path.abspath(p)
    return ""


def ensure_repak(cache_dir):
    found = find_repak(cache_dir)
    if found:
        return found
    cargo = shutil.which("cargo") or os.path.join(
        os.path.expanduser("~"), ".cargo", "bin", "cargo.exe"
    )
    if not cargo or not os.path.isfile(cargo):
        sys.exit(
            "ERROR: repak.exe not found and cargo is not installed (install Rust or set REPAK env var)"
        )
    os.makedirs(cache_dir, exist_ok=True)
    cmd = [
        cargo,
        "install",
        "--locked",
        "--git",
        "https://github.com/trumank/repak",
        "repak_cli",
        "--root",
        cache_dir,
    ]
    print(
        f"Building repak_cli via cargo (one-time cache in {cache_dir})...",
        file=sys.stderr,
    )
    r = subprocess.run(cmd, check=False)
    if r.returncode != 0:
        sys.exit(f"ERROR: cargo install repak_cli failed ({r.returncode})")
    found = find_repak(cache_dir)
    if not found:
        sys.exit("ERROR: repak.exe not found after cargo install in " + cache_dir)
    return found


def main():
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser(
        description="Ensure repak CLI is installed and print its path."
    )
    ap.add_argument("--cache-dir", default=os.path.join(repo, ".tools", "repak"))
    ap.add_argument("--print-path", action="store_true")
    a = ap.parse_args()
    path = ensure_repak(os.path.abspath(a.cache_dir))
    if a.print_path:
        print(path)
    else:
        print("repak ready:", path)


if __name__ == "__main__":
    main()
