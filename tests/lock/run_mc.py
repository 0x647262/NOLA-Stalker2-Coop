"""Replay the lock multi-client expectation transcripts against test_lock.exe."""

import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
EXE = HERE / "out" / "test_lock.exe"
DATA = HERE.parent.parent / "data"
EXPECT = HERE / "mc_expect"

fails = 0
if not EXE.exists():
    print("test_lock.exe missing: run tests/run_tests.py --only lock")
    sys.exit(2)

for exp_path in sorted(EXPECT.glob("*.txt")):
    expected = exp_path.read_text(encoding="utf-8").replace("\r\n", "\n")
    commands = [line[2:] for line in expected.split("\n") if line.startswith("> ")]
    with tempfile.TemporaryDirectory(prefix="s2lock_") as td:
        scenario = Path(td) / "scenario.txt"
        scenario.write_text("\n".join(commands) + "\n", encoding="utf-8")
        r = subprocess.run(
            [str(EXE), str(DATA), str(scenario)],
            capture_output=True,
            text=True,
            check=False,
        )
    got = r.stdout.replace("\r\n", "\n")
    if r.returncode != 0 or got != expected:
        fails += 1
        print("FAIL", exp_path.stem, r.returncode)
        a, b = expected.split("\n"), got.split("\n")
        for i in range(max(len(a), len(b))):
            x = a[i] if i < len(a) else "<end>"
            y = b[i] if i < len(b) else "<end>"
            if x != y:
                print("  line", i, "\n  exp:", x, "\n  got:", y)
                break
    else:
        print("PASS", exp_path.stem)

sys.exit(1 if fails else 0)
