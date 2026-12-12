"""Shipped defaults of the loading-screen flags, read from data/flags.tsv."""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FLAGS = os.path.join(HERE, "..", "..", "data", "flags.tsv")

rows = {}
with open(FLAGS, encoding="utf-8") as f:
    for i, line in enumerate(f):
        line = line.rstrip("\r\n")
        if i == 0 or not line:
            continue
        cols = line.split("\t")
        rows[cols[0]] = cols

fails = 0


def check(ok, what):
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        fails += 1


def default(key):
    r = rows.get(key)
    return r[2] if r and len(r) > 2 else None


# The host must press a key itself on a host load with a peer connected.
check(default("lshostskip") == "0", "lshostskip defaults to 0 (host presses a key)")
check(
    default("lsskip") == "1",
    "lsskip defaults to 1 (joiner skips the press-any-button screen)",
)
check(
    default("lsgate") == "1" and default("lshold") == "1",
    "lsgate/lshold default to 1 (joiner waits for the host world)",
)

print(f"{fails} failed")
sys.exit(1 if fails else 0)
