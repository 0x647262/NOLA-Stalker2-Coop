"""Generate data/s2u_qevent.tsv from QuestNodePrototypes."""
from __future__ import annotations

import argparse
import os
import re
import sys
from typing import Dict, List

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s2cfg

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEST_Q = re.compile(r"^(AI2Quest|AI_|ALifeGym|UI_|.*Test|.*Benchmark|A-life)", re.I)
EV_TYPES = frozenset((
    "OnSignalReceived",
    "OnPlayerGetItem",
    "OnInteract",
    "OnDialogFinished",
    "OnQuestInteractionFinish",
    "OnPlayerLostItem",
    "OnPlayerRankReached",
    "OnUpgradeInstall",
    "OnGetCompatibleAttachment",
    "OnMoneyAmountReached",
))


def _d1_esc(s: str) -> str:
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\r", "\\r").replace("\n", "\\n")


def build_qevent(gd: str) -> Dict[str, str]:
    qn_paths = s2cfg.cfg_sources(gd, "QuestNodePrototypes")
    if not qn_paths:
        raise FileNotFoundError(f"QuestNodePrototypes not found under {gd}")

    rows: Dict[str, str] = {}
    for k, _attrs, lines in s2cfg.iter_top_blocks(qn_paths):
        et = ""
        qsid = ""
        rep = False
        for ln in lines:
            if ln.startswith("EventType"):
                et = s2cfg.strip_comment(ln.split("=", 1)[1]).split("::")[-1]
            elif ln.startswith("QuestSID") and not qsid:
                qsid = s2cfg.strip_comment(ln.split("=", 1)[1])
            elif ln.startswith("Repeatable"):
                rep = s2cfg.strip_comment(ln.split("=", 1)[1]).lower() == "true"
        if et in EV_TYPES and qsid and not TEST_Q.match(qsid):
            rows[k] = f"{qsid} {et} {'1' if rep else '0'}"
    return rows


def render_tsv(rows: Dict[str, str]) -> str:
    out: List[str] = ["k1\tk2\tt\tv"]
    for sid in sorted(rows):
        out.append(f"sev\ts{_d1_esc(sid)}\ts\t{_d1_esc(rows[sid])}")
    return "\n".join(out) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate s2u_qevent.tsv from GameData.")
    ap.add_argument("--gamedata", default=s2cfg.default_gamedata(), help="Path to GameData (or root containing Stalker2/...)")
    ap.add_argument("--out", default=os.path.join(ROOT, "data"), help="Output directory")
    ap.add_argument("--check", action="store_true", help="Compare generated output against existing file without writing")
    args = ap.parse_args()

    rows = build_qevent(args.gamedata)
    content = render_tsv(rows)
    target = os.path.join(args.out, "s2u_qevent.tsv")

    if args.check:
        if not os.path.isfile(target):
            print(f"gen_qevent --check: MISSING {target}")
            return 1
        with open(target, encoding="utf-8", newline="") as f:
            if f.read() == content:
                print(f"gen_qevent --check: OK ({len(rows)} rows)")
                return 0
        print(f"gen_qevent --check: DIFF vs {target} (generated {len(rows)} rows)")
        return 1

    os.makedirs(args.out, exist_ok=True)
    with open(target, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)
    print(f"gen_qevent: {len(rows)} rows -> {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
