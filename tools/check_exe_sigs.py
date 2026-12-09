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
import struct
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
DEFAULT_UE4SS = os.environ.get(
    "NOLA_RE_UE4SS_DIR",
    os.environ.get("RE_UE4SS_DIR", os.path.join(os.path.dirname(REPO), "RE-UE4SS")),
)
RET_RE = re.compile(r'function\s+Register\s*\(\s*\).*?return\s+"([^"]+)"', re.DOTALL)


def parse_pe_text(data):
    if data[:2] != b"MZ":
        raise SystemExit("ERROR: not a PE executable")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe : pe + 4] != b"PE\0\0":
        raise SystemExit("ERROR: bad PE header")
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    ts = struct.unpack_from("<I", data, pe + 8)[0]
    osz = struct.unpack_from("<H", data, pe + 20)[0]
    so = pe + 24 + osz
    text_sec = None
    for i in range(nsec):
        off = so + 40 * i
        name = data[off : off + 8].rstrip(b"\x00").decode("ascii", "replace")
        vsz, vad, rsz, rptr = struct.unpack_from("<IIII", data, off + 8)
        if name == ".text":
            text_sec = (vad, rptr, rsz)
            break
    if text_sec is None:
        raise SystemExit("ERROR: .text section not found in PE")
    return ts, text_sec


def compile_aob(pattern):
    parts = []
    for tok in pattern.strip().split():
        if tok in ("?", "??"):
            parts.append(b".")
        else:
            b = bytes([int(tok, 16)])
            parts.append(re.escape(b))
    return re.compile(b"".join(parts), re.DOTALL)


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

    data = open(exe_path, "rb").read()
    sha = hashlib.sha256(data).hexdigest().upper()
    ts, (vad, rptr, rsz) = parse_pe_text(data)
    ts_str = datetime.datetime.fromtimestamp(ts, datetime.UTC).strftime(
        "%Y-%m-%d %H:%M:%S UTC"
    )
    print("EXE    %s" % exe_path)
    print("SHA256 %s" % sha)
    print(
        "PE     TimeDateStamp=%s (0x%08X) .text RVA=0x%X size=%d bytes"
        % (ts_str, ts, vad, rsz)
    )

    text_bytes = data[rptr : rptr + rsz]
    lua_files = sorted(f for f in os.listdir(sigs_dir) if f.lower().endswith(".lua"))
    if not lua_files:
        sys.exit("ERROR: no .lua signatures in " + sigs_dir)

    fails = 0
    for fn in lua_files:
        src = open(
            os.path.join(sigs_dir, fn), encoding="utf-8", errors="replace"
        ).read()
        m = RET_RE.search(src)
        if not m:
            print("FAIL   %-32s could not parse Register() pattern" % fn)
            fails += 1
            continue
        rx = compile_aob(m.group(1))
        hits = [hm.start() for hm in rx.finditer(text_bytes)]
        if len(hits) == 1:
            print("PASS   %-32s 1 match at RVA 0x%X" % (fn, vad + hits[0]))
        elif len(hits) == 0:
            print("FAIL   %-32s 0 matches (signature broken on this EXE!)" % fn)
            fails += 1
        else:
            print(
                "WARN   %-32s %d matches (first RVA 0x%X)"
                % (fn, len(hits), vad + hits[0])
            )

    print(
        "RESULT %s (%d/%d signatures matched)"
        % ("PASS" if fails == 0 else "FAIL", len(lua_files) - fails, len(lua_files))
    )
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
