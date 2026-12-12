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
from pathlib import Path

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


def _guid_hex(raw):
    """16-byte CodeView GUID as the 32-hex-digit upper-case string used in PDB file names."""
    d1, d2, d3, d4 = struct.unpack("<IHH8s", raw)
    return f"{d1:08X}{d2:04X}{d3:04X}{d4.hex().upper()}"


def _pe_rsds_offsets(data):
    """File offsets of every CodeView RSDS record listed in a PE image's debug directory."""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    osz = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    ddoff = opt + (112 if magic == 0x20B else 96)
    rva, size = struct.unpack_from("<II", data, ddoff + 6 * 8)
    if rva == 0 or size == 0:
        return []
    so = opt + osz
    secs = []
    for i in range(nsec):
        vsz, vad, rsz, rptr = struct.unpack_from("<IIII", data, so + 40 * i + 8)
        secs.append((vad, max(vsz, rsz), rptr))
    base = None
    for vad, sz, rptr in secs:
        if vad <= rva < vad + sz:
            base = rva - vad + rptr
            break
    if base is None:
        die("bad debug directory RVA in PE")
    out = []
    for i in range(size // 28):
        e = base + 28 * i
        typ = struct.unpack_from("<I", data, e + 12)[0]
        ptr = struct.unpack_from("<I", data, e + 24)[0]
        if typ == 2 and bytes(data[ptr : ptr + 4]) == b"RSDS":
            out.append(ptr)
    return out


def pe_rsds_info(dll_bytes):
    """(GUID hex upper, age, PDB file name) from the first CodeView RSDS record, or None."""
    offs = _pe_rsds_offsets(dll_bytes)
    if not offs:
        return None
    s = offs[0]
    age = struct.unpack_from("<I", dll_bytes, s + 20)[0]
    name_end = dll_bytes.index(0, s + 24)
    name = bytes(dll_bytes[s + 24 : name_end]).decode("utf-8", "replace")
    return _guid_hex(dll_bytes[s + 4 : s + 20]), age, name


def pe_pdb_patch(data):
    """Neutralize the embedded absolute PDB path inside a PE DLL to NolaNative.pdb."""
    b = bytearray(data)
    new = b"NolaNative.pdb"
    done = 0
    for ptr in _pe_rsds_offsets(b):
        s = ptr + 24
        end = b.index(0, s)
        if len(new) <= end - s:
            b[s:end] = new + b"\x00" * (end - s - len(new))
            done += 1
    return bytes(b), done


PDB_MSF_MAGIC = b"Microsoft C/C++ MSF 7.00\r\n\x1aDS\x00\x00\x00"


def pdb_info(path):
    """(GUID hex upper, age) from an MSF 7.00 PDB's info stream (stream 1), or None if not one."""
    with open(path, "rb") as f:
        sb = f.read(56)
        if len(sb) < 56 or sb[:32] != PDB_MSF_MAGIC:
            return None
        bs, _free, _nblk, dir_bytes, _unk, map_addr = struct.unpack_from("<6I", sb, 32)
        if bs < 512:
            return None

        def block(i):
            f.seek(i * bs)
            return f.read(bs)

        def nblocks(size):
            return 0 if size == 0xFFFFFFFF else (size + bs - 1) // bs

        dir_blocks = nblocks(dir_bytes)
        if dir_blocks * 4 > bs:
            return None
        f.seek(map_addr * bs)
        dir_map = struct.unpack_from(f"<{dir_blocks}I", f.read(dir_blocks * 4))
        directory = b"".join(block(i) for i in dir_map)[:dir_bytes]
        nstreams = struct.unpack_from("<I", directory, 0)[0]
        if nstreams < 2:
            return None
        sizes = struct.unpack_from(f"<{nstreams}I", directory, 4)
        if not 28 <= sizes[1] < 0xFFFFFFFF:
            return None
        pos = 4 + 4 * nstreams + 4 * nblocks(sizes[0])
        head = block(struct.unpack_from("<I", directory, pos)[0])
        _ver, _sig, age = struct.unpack_from("<III", head, 0)
        return _guid_hex(head[12:28]), age


_M64 = (1 << 64) - 1
_XP1 = 0x9E3779B185EBCA87
_XP2 = 0xC2B2AE3D27D4EB4F
_XP3 = 0x165667B19E3779F9
_XP4 = 0x85EBCA77C2B2AE63
_XP5 = 0x27D4EB2F165667C5


def _rotl64(x, r):
    return ((x << r) | (x >> (64 - r))) & _M64


def _xxh_round(acc, lane):
    acc = (acc + lane * _XP2) & _M64
    return (_rotl64(acc, 31) * _XP1) & _M64


def _xxh_merge(acc, lane):
    acc ^= _xxh_round(0, lane)
    return ((acc * _XP1) + _XP4) & _M64


def xxh64(data, seed=0):
    """XXH64 digest of ``data``: the function behind ``nola::hash::self_build_id`` (src/nola_hash.h)."""
    n = len(data)
    p = 0
    if n >= 32:
        v1 = (seed + _XP1 + _XP2) & _M64
        v2 = (seed + _XP2) & _M64
        v3 = seed & _M64
        v4 = (seed - _XP1) & _M64
        while p + 32 <= n:
            v1 = _xxh_round(v1, int.from_bytes(data[p : p + 8], "little"))
            v2 = _xxh_round(v2, int.from_bytes(data[p + 8 : p + 16], "little"))
            v3 = _xxh_round(v3, int.from_bytes(data[p + 16 : p + 24], "little"))
            v4 = _xxh_round(v4, int.from_bytes(data[p + 24 : p + 32], "little"))
            p += 32
        h = (_rotl64(v1, 1) + _rotl64(v2, 7) + _rotl64(v3, 12) + _rotl64(v4, 18)) & _M64
        for v in (v1, v2, v3, v4):
            h = _xxh_merge(h, v)
    else:
        h = (seed + _XP5) & _M64
    h = (h + n) & _M64
    while p + 8 <= n:
        h ^= _xxh_round(0, int.from_bytes(data[p : p + 8], "little"))
        h = (_rotl64(h, 27) * _XP1 + _XP4) & _M64
        p += 8
    if p + 4 <= n:
        h ^= (int.from_bytes(data[p : p + 4], "little") * _XP1) & _M64
        h = (_rotl64(h, 23) * _XP2 + _XP3) & _M64
        p += 4
    while p < n:
        h ^= (data[p] * _XP5) & _M64
        h = (_rotl64(h, 11) * _XP1) & _M64
        p += 1
    h ^= h >> 33
    h = (h * _XP2) & _M64
    h ^= h >> 29
    h = (h * _XP3) & _M64
    h ^= h >> 32
    return h


def _is_inside(path, root):
    """True when ``path`` lies under ``root``; False across drives, where no common prefix exists."""
    try:
        return os.path.commonpath([path, root]) == root
    except ValueError:
        return False


def _display_path(path, start):
    """``path`` relative to ``start``, or its resolved absolute form when no relative path exists."""
    try:
        return os.path.relpath(path, start).replace("\\", "/")
    except ValueError:
        return str(Path(path).resolve())


def _read_manifest(path):
    """``key=value`` entries of an existing manifest.txt in file order; empty when absent."""
    entries = {}
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            for line in f.read().splitlines():
                key, sep, value = line.partition("=")
                if sep:
                    entries[key] = value
    return entries


def archive_pdb(pdb_src, dll_bytes, archive_dir):
    """Copy the DLL's PDB to archive_dir/NolaNative-<guid>-<age>.pdb and merge its facts into manifest.txt.

    ``self_build_id`` is the XXH64 of the staged DLL bytes (what the running mod reports), so a
    runtime build id maps to its PDB. Keys already in manifest.txt are kept unless this run sets them.
    """
    info = pe_rsds_info(dll_bytes)
    if info is None:
        die("NolaNative.dll has no CodeView RSDS record; cannot archive its PDB")
    guid, age, _ = info
    if pdb_info(pdb_src) != (guid, age):
        die(
            f"{pdb_src} does not match NolaNative.dll (GUID/age); rebuild before staging"
        )
    os.makedirs(archive_dir, exist_ok=True)
    name = f"NolaNative-{guid}-{age}.pdb"
    dst = os.path.join(archive_dir, name)
    shutil.copyfile(pdb_src, dst)
    manifest_path = os.path.join(archive_dir, "manifest.txt")
    entries = _read_manifest(manifest_path)
    entries.update(
        dll_sha256=sha256_bytes(dll_bytes),
        self_build_id=f"{xxh64(dll_bytes):016X}",
        pdb_sha256=sha256_file(dst),
        rsds_guid=guid,
        rsds_age=str(age),
        pdb_file=name,
    )
    text = "".join(f"{k}={v}\n" for k, v in entries.items())
    write_file(manifest_path, text.encode("utf-8"))
    return dst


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
    ap.add_argument(
        "--pdb-archive",
        default="",
        help="Directory receiving NolaNative-<guid>-<age>.pdb and manifest.txt (default <out>/symbols)",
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

    pdb_src = os.path.splitext(os.path.abspath(a.dll))[0] + ".pdb"
    if os.path.isfile(pdb_src):
        archive_dir = os.path.abspath(
            a.pdb_archive or os.path.join(out_root, "symbols")
        )
        if _is_inside(archive_dir, st_root):
            die("--pdb-archive must not be inside Stalker2/")
        print(
            "pdb    "
            + _display_path(archive_pdb(pdb_src, dll_bytes, archive_dir), out_root)
        )
    else:
        print(f"NOTE: no {os.path.basename(pdb_src)} beside --dll; PDB archive skipped")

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
            if fn.lower().endswith(".pdb"):
                die("PDB must never ship in Stalker2/: " + fn)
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
