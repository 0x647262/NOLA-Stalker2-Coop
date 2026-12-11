"""Stage a drop-in NOLA distribution folder (and optional .zip) rooted at Stalker2/.

Extract the output folder or zip directly onto the S.T.A.L.K.E.R. 2 install root
(e.g. C:\\Program Files (x86)\\Steam\\steamapps\\common\\S.T.A.L.K.E.R. 2 Heart of Chornobyl\\).
Zero installer scripts, zero files outside the game root: NOLA creates its own per-user
state directory at %LOCALAPPDATA%\\Stalker2\\Saved\\NOLA\\ on first launch.
"""

import argparse
import hashlib
import os
import re
import shutil
import struct
import sys
import zipfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA_DIR = os.path.join(REPO, "data")
TITLE_SRC = os.path.join(REPO, "assets", "nola_title.png")
DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
DEFAULT_UE4SS_SRC = os.environ.get(
    "NOLA_RE_UE4SS_DIR",
    os.environ.get("RE_UE4SS_DIR", os.path.join(os.path.dirname(REPO), "RE-UE4SS")),
)
SIGNATURES = (
    "FName_ToString.lua",
    "GMalloc.lua",
    "GNatives.lua",
    "GUObjectArray.lua",
    "GUObjectHashTables.lua",
    "ProcessLocalScriptFunction.lua",
)
PNG_SIG = b"\x89PNG\r\n\x1a\n"


def die(msg):
    sys.exit("ERROR: " + msg)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def pe_pdb_patch(data):
    """Neutralize the embedded absolute PDB path inside a PE DLL to NolaNative.pdb."""
    b = bytearray(data)
    pe = struct.unpack_from("<I", b, 0x3C)[0]
    nsec = struct.unpack_from("<H", b, pe + 6)[0]
    osz = struct.unpack_from("<H", b, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", b, opt)[0]
    ddoff = opt + (112 if magic == 0x20B else 96)
    rva, size = struct.unpack_from("<II", b, ddoff + 6 * 8)
    if rva == 0 or size == 0:
        return bytes(b), 0
    secs = []
    so = opt + osz
    for i in range(nsec):
        vsz, vad, rsz, rptr = struct.unpack_from("<IIII", b, so + 40 * i + 8)
        secs.append((vad, max(vsz, rsz), rptr))

    def rva_to_off(r):
        for vad, sz, rptr in secs:
            if vad <= r < vad + sz:
                return r - vad + rptr
        die("bad debug directory RVA in PE")

    done = 0
    base = rva_to_off(rva)
    for i in range(size // 28):
        e = base + 28 * i
        typ = struct.unpack_from("<I", b, e + 12)[0]
        ptr = struct.unpack_from("<I", b, e + 24)[0]
        if typ == 2 and bytes(b[ptr : ptr + 4]) == b"RSDS":
            s = ptr + 24
            end = b.index(0, s)
            new = b"NolaNative.pdb"
            if len(new) <= end - s:
                b[s:end] = new + b"\x00" * (end - s - len(new))
                done += 1
    return bytes(b), done


def verify_embedded_tables(dll_bytes, data_dir):
    rt_path = os.path.join(data_dir, "nola_runtime.tsv")
    if not os.path.isfile(rt_path):
        die("missing " + rt_path)
    with open(rt_path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    head = lines[0].split("\t")
    rows = [
        dict(zip(head, ln.split("\t") + [""] * len(head), strict=False))
        for ln in lines[1:]
        if ln.strip()
    ]
    missing = []
    count = 0
    for r in rows:
        if r["kind"] == "file" and r["class"] == "a":
            p = os.path.join(data_dir, r["name"])
            if not os.path.isfile(p):
                missing.append(r["name"] + " (missing from data/)")
                continue
            with open(p, "rb") as f:
                in_dll = f.read() in dll_bytes
            if not in_dll:
                missing.append(r["name"] + " (not embedded in DLL)")
                continue
            count += 1
    if missing:
        die("embedded table check failed:\n  " + "\n  ".join(missing))
    return count


def find_first(cands):
    for p in cands:
        if p and os.path.isfile(p):
            return p
    return ""


def patch_ue4ss_ini(raw):
    for key in (b"MajorVersion", b"MinorVersion"):
        raw, n = re.subn(
            rb"(?m)^" + key + rb"[ \t]*=[^\r\n]*", key + b" = 5", raw, count=1
        )
        if n != 1:
            die("UE4SS-settings.ini missing " + key.decode())
    return raw


def write_file(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser(
        description="Stage a drop-in Stalker2/ NOLA release folder and optional zip."
    )
    ap.add_argument("--dll", required=True, help="Path to built NolaNative.dll")
    ap.add_argument(
        "--out", required=True, help="Staging output folder (will contain Stalker2/)"
    )
    ap.add_argument(
        "--zip",
        dest="zip_path",
        default="",
        help="Optional output .zip path (rooted at Stalker2/)",
    )
    ap.add_argument(
        "--ue4ss-src",
        default=DEFAULT_UE4SS_SRC,
        help="RE-UE4SS repo checkout (for Stalker2 config + LICENSE)",
    )
    ap.add_argument(
        "--ue4ss-dll",
        default="",
        help="Path to UE4SS.dll (auto-detected next to --dll or in --game-dir)",
    )
    ap.add_argument(
        "--dwmapi",
        default="",
        help="Path to dwmapi.dll proxy (auto-detected from build or --game-dir)",
    )
    ap.add_argument(
        "--pak", default="", help="Path to zzzzzz_Nola_P.pak (overrides --pak-dir)"
    )
    ap.add_argument(
        "--pak-dir",
        default="",
        help="Folder containing zzzzzz_Nola_P.pak (defaults to <game-dir>/Stalker2/Content/Paks/~mods)",
    )
    ap.add_argument(
        "--no-pak", action="store_true", help="Skip staging paks (DLL/UE4SS only)"
    )
    ap.add_argument(
        "--data",
        default=DATA_DIR,
        help="Data dir used to verify embedded tables (defaults to repo data/)",
    )
    ap.add_argument(
        "--game-dir",
        default=os.environ.get("S2_GAME_DIR", DEFAULT_GAME),
        help="STALKER 2 install dir fallback",
    )
    ap.add_argument(
        "--keep-pdb-path",
        action="store_true",
        help="Do not neutralize embedded PDB path in main.dll",
    )
    a = ap.parse_args()

    if not os.path.isfile(a.dll):
        die("NolaNative.dll not found: " + a.dll)

    dll_dir = os.path.dirname(os.path.abspath(a.dll))
    build_root = os.path.normpath(os.path.join(dll_dir, "..", ".."))
    game_win64 = os.path.join(a.game_dir, "Stalker2", "Binaries", "Win64")

    ue4ss_dll = a.ue4ss_dll or find_first(
        [
            os.path.join(build_root, "Game__Shipping__Win64", "bin", "UE4SS.dll"),
            os.path.join(game_win64, "ue4ss", "UE4SS.dll"),
        ]
    )
    if not ue4ss_dll:
        die("UE4SS.dll not found; pass --ue4ss-dll")

    dwmapi_dll = a.dwmapi or find_first(
        [
            os.path.join(build_root, "Game__Shipping__Win64", "bin", "dwmapi.dll"),
            os.path.join(
                build_root,
                "RE-UE4SS",
                "UE4SS",
                "proxy_generator",
                "proxy",
                "Game__Shipping__Win64",
                "dwmapi.dll",
            ),
            os.path.join(game_win64, "dwmapi.dll"),
        ]
    )
    if not dwmapi_dll:
        die("dwmapi.dll not found; build RE-UE4SS proxy target or pass --dwmapi")

    live_cfg = os.path.join(game_win64, "ue4ss")
    repo_cfg = os.path.join(
        a.ue4ss_src, "assets", "CustomGameConfigs", "Stalker2", "steam"
    )
    cfg_dir = (
        live_cfg
        if os.path.isfile(os.path.join(live_cfg, "VTableLayout.ini"))
        else repo_cfg
    )
    if not os.path.isfile(os.path.join(cfg_dir, "VTableLayout.ini")):
        die("VTableLayout.ini not found under " + cfg_dir)

    license_path = find_first(
        [
            os.path.join(a.ue4ss_src, "LICENSE"),
            os.path.join(game_win64, "ue4ss", "LICENSE"),
        ]
    )
    if not os.path.isfile(TITLE_SRC):
        die("missing title art: " + TITLE_SRC)
    with open(TITLE_SRC, "rb") as f:
        title_bytes = f.read()
    if title_bytes[:8] != PNG_SIG:
        die("invalid PNG title art: " + TITLE_SRC)

    with open(a.dll, "rb") as f:
        dll_bytes = f.read()
    emb_count = verify_embedded_tables(dll_bytes, a.data)
    if not a.keep_pdb_path:
        dll_bytes, _ = pe_pdb_patch(dll_bytes)

    out_root = os.path.abspath(a.out)
    st_root = os.path.join(out_root, "Stalker2")
    if os.path.isdir(st_root):
        shutil.rmtree(st_root)

    win64 = os.path.join(st_root, "Binaries", "Win64")
    ue4ss_out = os.path.join(win64, "ue4ss")
    mod_out = os.path.join(ue4ss_out, "Mods", "NolaNative")
    os.makedirs(os.path.join(mod_out, "dlls"), exist_ok=True)
    os.makedirs(os.path.join(mod_out, "assets"), exist_ok=True)
    os.makedirs(os.path.join(ue4ss_out, "UE4SS_Signatures"), exist_ok=True)

    shutil.copy2(dwmapi_dll, os.path.join(win64, "dwmapi.dll"))
    shutil.copy2(ue4ss_dll, os.path.join(ue4ss_out, "UE4SS.dll"))
    if license_path:
        shutil.copy2(license_path, os.path.join(ue4ss_out, "LICENSE"))
    shutil.copy2(
        os.path.join(cfg_dir, "VTableLayout.ini"),
        os.path.join(ue4ss_out, "VTableLayout.ini"),
    )

    ini_src = find_first(
        [
            os.path.join(cfg_dir, "UE4SS-settings.ini"),
            os.path.join(a.ue4ss_src, "assets", "UE4SS-settings.ini"),
            os.path.join(game_win64, "ue4ss", "UE4SS-settings.ini"),
        ]
    )
    if not ini_src:
        die("UE4SS-settings.ini not found")
    with open(ini_src, "rb") as f:
        ini_bytes = f.read()
    write_file(
        os.path.join(ue4ss_out, "UE4SS-settings.ini"),
        patch_ue4ss_ini(ini_bytes),
    )

    for sig in SIGNATURES:
        sp = os.path.join(cfg_dir, "UE4SS_Signatures", sig)
        if not os.path.isfile(sp):
            die("missing UE4SS signature: " + sp)
        shutil.copy2(sp, os.path.join(ue4ss_out, "UE4SS_Signatures", sig))

    write_file(os.path.join(ue4ss_out, "Mods", "mods.txt"), b"NolaNative : 1\r\n")
    write_file(os.path.join(mod_out, "dlls", "main.dll"), dll_bytes)
    write_file(os.path.join(mod_out, "assets", "nola_title.png"), title_bytes)

    staged_paks = []
    if not a.no_pak:
        mods_out = os.path.join(st_root, "Content", "Paks", "~mods")
        if a.pak:
            if not os.path.isfile(a.pak):
                die("--pak not found: " + a.pak)
            os.makedirs(mods_out, exist_ok=True)
            shutil.copy2(a.pak, os.path.join(mods_out, os.path.basename(a.pak)))
            staged_paks.append(os.path.basename(a.pak))
        else:
            built_pak = os.path.join(build_root, "dist", "zzzzzz_Nola_P.pak")
            if not a.pak_dir and os.path.isfile(built_pak):
                os.makedirs(mods_out, exist_ok=True)
                shutil.copy2(built_pak, os.path.join(mods_out, "zzzzzz_Nola_P.pak"))
                staged_paks.append("zzzzzz_Nola_P.pak (generated)")
            else:
                pdir = (
                    a.pak_dir
                    or os.environ.get("NOLA_PAK_DIR")
                    or os.path.join(a.game_dir, "Stalker2", "Content", "Paks", "~mods")
                )
                # Single-pak install: zzzzzz_Nola_P.pak already carries every NOLA prototype.
                for pname in ("zzzzzz_Nola_P.pak",):
                    pp = os.path.join(pdir, pname)
                    if os.path.isfile(pp):
                        os.makedirs(mods_out, exist_ok=True)
                        shutil.copy2(pp, os.path.join(mods_out, pname))
                        staged_paks.append(pname)
            if not staged_paks:
                print("WARN: no NOLA pak found (use --pak or build nola_pak target)")

    mod_manifest = os.path.join(a.data, "mod_build_manifest.txt")
    if os.path.isfile(mod_manifest):
        shutil.copy2(
            mod_manifest,
            os.path.join(
                st_root,
                "Binaries",
                "Win64",
                "ue4ss",
                "Mods",
                "NolaNative",
                "mod_build_manifest.txt",
            ),
        )

    # Collect relative file list + SHA256
    staged = []
    for root, _, fs in os.walk(st_root):
        for fn in sorted(fs):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, out_root).replace("\\", "/")
            staged.append((rel, full, os.path.getsize(full), sha256_file(full)))
    staged.sort()

    sums_path = os.path.join(os.path.dirname(out_root), "SHA256SUMS.txt")
    with open(sums_path, "w", encoding="ascii", newline="\n") as fh:
        for rel, _, _, h in staged:
            fh.write(f"{h}  {rel}\n")

    if os.path.isfile(mod_manifest):
        shutil.copy2(
            mod_manifest,
            os.path.join(os.path.dirname(out_root), "mod_build_manifest.txt"),
        )

    if a.zip_path:
        zp = os.path.abspath(a.zip_path)
        os.makedirs(os.path.dirname(zp), exist_ok=True)
        if os.path.exists(zp):
            os.remove(zp)
        with zipfile.ZipFile(zp, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for rel, full, _, _ in staged:
                z.write(full, rel)
        print(
            f"zip    {zp} ({len(staged)} files, {os.path.getsize(zp)} bytes, sha256 {sha256_file(zp)})"
        )

    print(
        "staged {} ({} files, {} embedded tables verified, paks={})".format(
            out_root,
            len(staged),
            emb_count,
            ",".join(staged_paks) if staged_paks else "none",
        )
    )


if __name__ == "__main__":
    main()
