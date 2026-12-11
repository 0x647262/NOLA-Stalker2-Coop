"""Statically verify UE4SS_Signatures/*.lua AOB patterns against Stalker2-Win64-Shipping.exe.

Run this immediately after a S.T.A.L.K.E.R. 2 update to catch broken UE4SS engine signatures
before launching the game. Note: full UObject/UClass/UFunction reflection checks still require
a live game boot since UE5 builds reflection metadata at runtime.
"""

import argparse
import datetime
import hashlib
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import pe_util

REPO = os.path.dirname(HERE)
DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
DEFAULT_UE4SS = os.environ.get(
    "NOLA_RE_UE4SS_DIR",
    os.environ.get("RE_UE4SS_DIR", os.path.join(os.path.dirname(REPO), "RE-UE4SS")),
)
RET_RE = re.compile(r'function\s+Register\s*\(\s*\).*?return\s+"([^"]+)"', re.DOTALL)


def main():
    ap = argparse.ArgumentParser(
        description="Verify UE4SS Stalker2 AOB signatures against Stalker2-Win64-Shipping.exe."
    )
    ap.add_argument("--exe", default="", help="Path to Stalker2-Win64-Shipping.exe")
    ap.add_argument("--game-dir", default=os.environ.get("S2_GAME_DIR", DEFAULT_GAME))
    ap.add_argument(
        "--sigs-dir", default="", help="Folder containing UE4SS_Signatures/*.lua"
    )
    ap.add_argument("--ue4ss-src", default=DEFAULT_UE4SS)
    a = ap.parse_args()

    exe_path = a.exe or os.path.join(
        a.game_dir, "Stalker2", "Binaries", "Win64", "Stalker2-Win64-Shipping.exe"
    )
    if not os.path.isfile(exe_path):
        sys.exit("ERROR: game EXE not found: " + exe_path)

    sigs_dir = a.sigs_dir
    if not sigs_dir:
        live_sigs = os.path.join(
            a.game_dir, "Stalker2", "Binaries", "Win64", "ue4ss", "UE4SS_Signatures"
        )
        repo_sigs = os.path.join(
            a.ue4ss_src,
            "assets",
            "CustomGameConfigs",
            "Stalker2",
            "steam",
            "UE4SS_Signatures",
        )
        sigs_dir = live_sigs if os.path.isdir(live_sigs) else repo_sigs
    if not os.path.isdir(sigs_dir):
        sys.exit("ERROR: UE4SS_Signatures folder not found: " + sigs_dir)

    with open(exe_path, "rb") as f:
        data = f.read()
    sha = hashlib.sha256(data).hexdigest().upper()
    try:
        pe = pe_util.Pe(data)
    except ValueError as exc:
        sys.exit("ERROR: " + str(exc))
    text = pe.section_by_name(".text")
    if text is None:
        sys.exit("ERROR: .text section not found in PE")
    ts = pe.timestamp
    vad, rptr, rsz = text[1], text[3], text[4]
    ts_str = datetime.datetime.fromtimestamp(ts, datetime.UTC).strftime(
        "%Y-%m-%d %H:%M:%S UTC"
    )
    print(f"EXE    {exe_path}")
    print(f"SHA256 {sha}")
    print(
        f"PE     TimeDateStamp={ts_str} (0x{ts:08X}) "
        f".text RVA=0x{vad:X} size={rsz} bytes"
    )

    text_bytes = data[rptr : rptr + rsz]
    lua_files = sorted(f for f in os.listdir(sigs_dir) if f.lower().endswith(".lua"))
    if not lua_files:
        sys.exit("ERROR: no .lua signatures in " + sigs_dir)

    fails = 0
    for fn in lua_files:
        with open(os.path.join(sigs_dir, fn), encoding="utf-8", errors="replace") as f:
            src = f.read()
        m = RET_RE.search(src)
        if not m:
            print(f"FAIL   {fn:<32} could not parse Register() pattern")
            fails += 1
            continue
        rx = pe_util.compile_aob(m.group(1))
        hits = [hm.start() for hm in rx.finditer(text_bytes)]
        if len(hits) == 1:
            print(f"PASS   {fn:<32} 1 match at RVA 0x{vad + hits[0]:X}")
        elif len(hits) == 0:
            print(f"FAIL   {fn:<32} 0 matches (signature broken on this EXE!)")
            fails += 1
        else:
            print(
                f"WARN   {fn:<32} {len(hits)} matches (first RVA 0x{vad + hits[0]:X})"
            )

    print(
        f"RESULT {'PASS' if fails == 0 else 'FAIL'} "
        f"({len(lua_files) - fails}/{len(lua_files)} signatures matched)"
    )
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
