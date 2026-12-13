"""Refresh NOLA's .cfg-backed static tables from STALKER 2 (and optional --mods-dir).

Pipeline:
  1. Ensure trumank's repak.exe is available (auto-builds via cargo if missing).
  2. Unpack GameLite/GameData/**/*.cfg.bin (and *.cfg) from <game-dir>/Stalker2/Content/Paks/pakchunk*.pak.
  3. Decode *.cfg.bin -> plain *.cfg using tools/bin2cfg.py (joric/stalker, Unlicense).
  4. If --mods-dir is provided: run tools/mod_overlay.py ({bpatch} AST merger) into a
     merged GameData workdir and seed --out-data from vanilla data/ (never dirtying repo data/).
  5. Run all .cfg-driven tools/gen_*.py scripts in strict dependency order
     (gen_loot_sids BEFORE gen_drop_data; gen_triggers -> gen_lockbehind;
      gen_qitems BEFORE gen_qbranch), then tools/gen_x0_data.py --data-dir --rc-out.
"""

import argparse
import concurrent.futures
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
REPO_DATA = os.path.join(REPO, "data")
REPO_RC = os.path.join(REPO, "src", "s2x_data.rc")
DEFAULT_GAME = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)

# Internal/runtime-config files that MUST NEVER be written into a user modpack overlay.
OVERLAY_DENYLIST = frozenset(
    (
        "flags.tsv",
        "mc_tags.tsv",
        "nola_runtime.tsv",
        "s2x_data.rc",
    )
)
WAVE2_GENERATORS = frozenset(
    (
        "gen_drop_data.py",
        "gen_lockbehind.py",
        "gen_qbranch.py",
    )
)

_MASK64 = (1 << 64) - 1
_XXH_P1 = 11400714785074694791
_XXH_P2 = 14029467366897019727
_XXH_P3 = 1609587929392839161
_XXH_P4 = 9650029242287828579
_XXH_P5 = 2870177450012600261
_ASCII_LOWER = str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz")


def _ascii_lower(s):
    return s.translate(_ASCII_LOWER)


def _rotl64(x, r):
    x &= _MASK64
    return ((x << r) | (x >> (64 - r))) & _MASK64


def _round64(acc, inp):
    acc = (acc + (inp * _XXH_P2)) & _MASK64
    acc = _rotl64(acc, 31)
    return (acc * _XXH_P1) & _MASK64


def _merge64(acc, val):
    acc ^= _round64(0, val)
    return ((acc * _XXH_P1) + _XXH_P4) & _MASK64


def xxh64(data, seed=0):
    """Exact standard XXH64 matching src/nola_hash.h (pure Python, no external deps)."""
    if isinstance(data, str):
        data = data.encode("utf-8")
    n = len(data)
    seed &= _MASK64
    pos = 0
    if n >= 32:
        v1 = (seed + _XXH_P1 + _XXH_P2) & _MASK64
        v2 = (seed + _XXH_P2) & _MASK64
        v3 = seed
        v4 = (seed - _XXH_P1) & _MASK64
        limit = n - 32
        while pos <= limit:
            k1, k2, k3, k4 = struct.unpack_from("<QQQQ", data, pos)
            v1 = _round64(v1, k1)
            v2 = _round64(v2, k2)
            v3 = _round64(v3, k3)
            v4 = _round64(v4, k4)
            pos += 32
        h = (
            _rotl64(v1, 1) + _rotl64(v2, 7) + _rotl64(v3, 12) + _rotl64(v4, 18)
        ) & _MASK64
        h = _merge64(h, v1)
        h = _merge64(h, v2)
        h = _merge64(h, v3)
        h = _merge64(h, v4)
    else:
        h = (seed + _XXH_P5) & _MASK64

    h = (h + n) & _MASK64

    while pos + 8 <= n:
        k1 = struct.unpack_from("<Q", data, pos)[0]
        h ^= _round64(0, k1)
        h = ((_rotl64(h, 27) * _XXH_P1) + _XXH_P4) & _MASK64
        pos += 8

    if pos + 4 <= n:
        k1 = struct.unpack_from("<I", data, pos)[0]
        h ^= (k1 * _XXH_P1) & _MASK64
        h = ((_rotl64(h, 23) * _XXH_P2) + _XXH_P3) & _MASK64
        pos += 4

    while pos < n:
        h ^= (data[pos] * _XXH_P5) & _MASK64
        h = (_rotl64(h, 11) * _XXH_P1) & _MASK64
        pos += 1

    h ^= h >> 33
    h = (h * _XXH_P2) & _MASK64
    h ^= h >> 29
    h = (h * _XXH_P3) & _MASK64
    h ^= h >> 32
    return h


def is_nola_pak_name(filename):
    """Return True if basename (ASCII-lowercased) starts with 'zzzzzz' and contains '_nola'."""
    low = _ascii_lower(os.path.basename(filename))
    return low.startswith("zzzzzz") and "_nola" in low


def iter_mod_paks(mods_dir):
    """Return sorted list of (relpath_lower, full_path, size) for non-NOLA .pak files under mods_dir."""
    if not mods_dir or not os.path.isdir(mods_dir):
        return []
    entries = []
    for root, _, fs in os.walk(mods_dir):
        for fn in fs:
            if not _ascii_lower(fn).endswith(".pak"):
                continue
            if is_nola_pak_name(fn):
                continue
            full = os.path.join(root, fn)
            if not os.path.isfile(full):
                continue
            rel = os.path.relpath(full, mods_dir).replace("\\", "/")
            entries.append((_ascii_lower(rel), full, os.path.getsize(full)))
    entries.sort(key=lambda e: (e[0], e[2]))
    return entries


_PAK_FULL_HASH_LIMIT = 16 * 1024 * 1024
_PAK_SAMPLE_BYTES = 64 * 1024


def _pak_content_xxh64(path, size):
    """Compute XXH64 seed=0 content hash matching C++ x0::overlay::PakEntry."""
    with open(path, "rb") as fh:
        if size <= _PAK_FULL_HASH_LIMIT:
            return xxh64(fh.read(), 0)
        b0 = fh.read(_PAK_SAMPLE_BYTES)
        mid_off = (size // 2) - (_PAK_SAMPLE_BYTES // 2)
        fh.seek(mid_off)
        b1 = fh.read(_PAK_SAMPLE_BYTES)
        fh.seek(max(0, size - _PAK_SAMPLE_BYTES))
        b2 = fh.read(_PAK_SAMPLE_BYTES)
        return xxh64(b0 + b1 + b2, 0)


def compute_pak_sig(mods_dir):
    """Compute canonical (pak_sig, pak_count) over non-NOLA .pak files in mods_dir."""
    entries = iter_mod_paks(mods_dir)
    if not entries:
        return ("vanilla", 0)
    hashed = [
        (rel, size, _pak_content_xxh64(full, size)) for rel, full, size in entries
    ]
    hashed.sort(key=lambda e: (e[0], e[1], e[2]))
    lines = [f"{rel}|{size}|{content_h:016X}\n" for rel, size, content_h in hashed]
    payload = "".join(lines).encode("utf-8")
    return (f"{xxh64(payload, 0):016X}", len(entries))


def _read_norm_lf(path):
    with open(path, "rb") as fh:
        return fh.read().replace(b"\r\n", b"\n")


# Regenerated d1_eav tables whose rows can become invalid when a modpack changes the game data
# (a summon template a mod places in a lair, a class whose kind changes). The overlay merge for
# d1_eav only upserts, so the whole regenerated table is written with "#replace" on its first
# line: it then replaces the built-in table, while a partial mod_data table still upserts.
REPLACE_TABLES = frozenset(("nat_abilities.tsv", "nat_classes.tsv"))


def write_overlay_diff(
    staged_dir, vanilla_dir, overlay_out, diff_only=True, denylist=OVERLAY_DENYLIST
):
    """Compare staged tables against vanilla_dir (normalized LF) and write overlay files to overlay_out.

    Never writes files listed in `denylist`. When `diff_only` is True, omits files whose normalized LF
    bytes are identical to `vanilla_dir/<name>`. Also removes stale table files in `overlay_out`
    (preserving `pack_manifest.txt`).
    """
    deny_low = {_ascii_lower(x) for x in denylist}
    os.makedirs(overlay_out, exist_ok=True)
    written = []
    unchanged = []
    denied = []

    for fn in sorted(os.listdir(staged_dir)):
        src = os.path.join(staged_dir, fn)
        if not os.path.isfile(src):
            continue
        if _ascii_lower(fn) in deny_low:
            denied.append(fn)
            continue
        staged_bytes = _read_norm_lf(src)
        vanilla_path = os.path.join(vanilla_dir, fn)
        if (
            diff_only
            and os.path.isfile(vanilla_path)
            and staged_bytes == _read_norm_lf(vanilla_path)
        ):
            unchanged.append(fn)
            continue
        if _ascii_lower(fn) in REPLACE_TABLES and not staged_bytes.startswith(
            b"#replace\n"
        ):
            staged_bytes = b"#replace\n" + staged_bytes
        dst = os.path.join(overlay_out, fn)
        with open(dst, "wb") as fh:
            fh.write(staged_bytes)
        written.append(fn)

    written_low = {_ascii_lower(x) for x in written}
    for fn in os.listdir(overlay_out):
        low = _ascii_lower(fn)
        if low == "pack_manifest.txt" or low in written_low:
            continue
        stale = os.path.join(overlay_out, fn)
        if os.path.isfile(stale):
            os.remove(stale)

    return {"written": written, "unchanged": unchanged, "denied": denied}


def run(cmd, cwd=None, check=True):
    r = subprocess.run(cmd, cwd=cwd, check=False)
    if check and r.returncode != 0:
        sys.exit("ERROR: command failed ({}): {}".format(r.returncode, " ".join(cmd)))
    return r.returncode


def _run_generator_captured(cmd):
    return subprocess.run(
        cmd,
        cwd=REPO,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )


def generator_jobs(jobs=None):
    """Worker count for one generator wave.

    An explicit `jobs` wins, then the `NOLA_GEN_JOBS` environment variable (so an outer driver that
    already runs several refreshes in parallel can cap each one), then `min(8, cpu_count)`.
    """
    if jobs is None:
        raw = os.environ.get("NOLA_GEN_JOBS", "").strip()
        if raw:
            try:
                jobs = int(raw)
            except ValueError:
                print(
                    f"WARN: ignoring NOLA_GEN_JOBS={raw!r} (not an integer)",
                    file=sys.stderr,
                )
    if jobs is None:
        return min(8, os.cpu_count() or 4)
    return max(1, jobs)


# The slowest generators on a full modded GameData, slowest first. A wave starts them before the quick ones,
# so the slowest is not left to start last behind a full worker pool.
SLOW_GENERATORS = (
    "gen_qspeaker.py",
    "gen_qitems.py",
    "gen_vendor.py",
    "gen_triggers.py",
    "gen_cont.py",
    "gen_lootsp.py",
    "gen_cine.py",
    "gen_world_data.py",
    "gen_b164.py",
    "gen_qevent.py",
)


def run_generator_wave(wave_cmds, jobs=None):
    failed = []
    if not wave_cmds:
        return failed
    workers = min(generator_jobs(jobs), len(wave_cmds))
    rank = {n: i for i, n in enumerate(SLOW_GENERATORS)}
    start_order = sorted(
        range(len(wave_cmds)),
        key=lambda i: (rank.get(wave_cmds[i][0], len(rank)), i),
    )
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        started = {
            i: ex.submit(_run_generator_captured, wave_cmds[i][1]) for i in start_order
        }
        # Output and failures are reported in the wave's own order.
        futures = [(name, started[i]) for i, (name, _) in enumerate(wave_cmds)]
        for name, fut in futures:
            print(f"Running {name}...")
            r = fut.result()
            if r.stdout:
                sys.stdout.write(r.stdout)
                if not r.stdout.endswith("\n"):
                    sys.stdout.write("\n")
            if r.stderr:
                sys.stderr.write(r.stderr)
                if not r.stderr.endswith("\n"):
                    sys.stderr.write("\n")
            if r.returncode != 0:
                failed.append((name, r.returncode))
    return failed


def unpack_and_decode(repak, game_dir, work_dir):
    paks_dir = os.path.join(game_dir, "Stalker2", "Content", "Paks")
    if not os.path.isdir(paks_dir):
        sys.exit("ERROR: game Paks dir not found: " + paks_dir)
    raw_dir = os.path.join(work_dir, "raw")
    cfg_dir = os.path.join(work_dir, "cfg")
    os.makedirs(raw_dir, exist_ok=True)
    os.makedirs(cfg_dir, exist_ok=True)

    paks = sorted(
        p
        for p in glob.glob(os.path.join(paks_dir, "pakchunk*-Windows.pak"))
        if os.path.getsize(p) > 10000
    )
    if not paks:
        sys.exit("ERROR: no pakchunk*-Windows.pak files found in " + paks_dir)

    print(f"Unpacking {len(paks)} game pak(s) with repak...")
    for pak in paks:
        print("  unpack", os.path.basename(pak))
        run(
            [
                repak,
                "unpack",
                "-q",
                "-f",
                "-o",
                raw_dir,
                "-i",
                "Stalker2/Content/GameLite/GameData",
                "-i",
                "Stalker2/Content/GameLite/DLCGameData",
                pak,
            ]
        )

    gl_raw = os.path.join(raw_dir, "Stalker2", "Content", "GameLite")
    gl_cfg = os.path.join(cfg_dir, "Stalker2", "Content", "GameLite")
    if not os.path.isdir(gl_raw):
        sys.exit("ERROR: unpacked GameLite dir not found under " + raw_dir)

    bin_count = 0
    plain_count = 0
    for root, _, fs in os.walk(gl_raw):
        for fn in fs:
            if fn.lower().endswith(".cfg.bin"):
                bin_count += 1
            elif fn.lower().endswith(".cfg"):
                src = os.path.join(root, fn)
                rel = os.path.relpath(src, gl_raw)
                dst = os.path.join(gl_cfg, rel)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)
                plain_count += 1

    print(
        f"Decoding {bin_count} .cfg.bin files with tools/bin2cfg.py (plus {plain_count} plain .cfg)..."
    )
    if bin_count > 0:
        run(
            [
                sys.executable,
                "-I",
                os.path.join(TOOLS, "bin2cfg.py"),
                gl_raw,
                "-o",
                gl_cfg,
            ]
        )

    gd = os.path.join(gl_cfg, "GameData")
    if not os.path.isdir(gd):
        sys.exit("ERROR: decoded GameData folder missing at " + gd)
    return gd


def build_generator_commands(gd, out_data, is_custom_out, check_mode, include_pinned):
    """Build ordered (name, argv) list matching each generator's exact --out (dir vs file) CLI."""
    py = [sys.executable, "-I"]

    def gpath(name):
        return os.path.join(TOOLS, name)

    cmds = [
        # 1. Items & Weapons (strict order: gen_loot_sids BEFORE gen_drop_data!)
        (
            "gen_loot_sids.py",
            py + [gpath("gen_loot_sids.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_drop_data.py",
            py
            + [
                gpath("gen_drop_data.py"),
                "--gamedata",
                gd,
                "--loot",
                os.path.join(out_data, "loot_sids.tsv"),
                "--out",
                os.path.join(out_data, "s2u_drop.tsv"),
            ],
        ),
        (
            "gen_detector.py",
            py
            + [
                gpath("gen_detector.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "s2u_detector.tsv"),
            ],
        ),
        (
            "gen_equip.py",
            py + [gpath("gen_equip.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_weapons_main.py",
            py + [gpath("gen_weapons_main.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_revive_heal.py",
            py + [gpath("gen_revive_heal.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_cont.py",
            py + [gpath("gen_cont.py"), "--gamedata", gd, "--out", out_data],
        ),
        # 2. Vendors (s2u_vendor.tsv + s2u_trade.tsv; s2n_vend.inc retired)
        (
            "gen_vendor.py",
            py + [gpath("gen_vendor.py"), "--gamedata", gd, "--out", out_data],
        ),
        # 3. Cinematics, Triggers -> LockBehind
        (
            "gen_cine.py",
            py + [gpath("gen_cine.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_triggers.py",
            py + [gpath("gen_triggers.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_lockbehind.py",
            py
            + [
                gpath("gen_lockbehind.py"),
                "--gamedata",
                gd,
                "--trig",
                os.path.join(out_data, "s2u_triggers.tsv"),
                "--out",
                os.path.join(out_data, "s2u_lockbehind.tsv"),
            ],
        ),
        # 4. Quests (strict order: gen_qitems BEFORE gen_qbranch)
        (
            "gen_qitems.py",
            py + [gpath("gen_qitems.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_qevent.py",
            py + [gpath("gen_qevent.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_qbranch.py",
            py
            + [
                gpath("gen_qbranch.py"),
                "--gamedata",
                gd,
                "--qitems",
                os.path.join(out_data, "s2u_qitems.tsv"),
                "--out",
                os.path.join(out_data, "s2u_qbranch.tsv"),
            ],
        ),
        (
            "gen_qcatch.py",
            py
            + [
                gpath("gen_qcatch.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "s2u_qcatch.tsv"),
            ],
        ),
        (
            "gen_qobj.py",
            py
            + [
                gpath("gen_qobj.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "s2u_qobj.tsv"),
            ],
        ),
        (
            "gen_lootsp.py",
            py + [gpath("gen_lootsp.py"), "--gamedata", gd, "--out", out_data],
        ),
        (
            "gen_qspeaker.py",
            py
            + [
                gpath("gen_qspeaker.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "s2u_qspeaker.tsv"),
            ],
        ),
        (
            "gen_qmute.py",
            py
            + [
                gpath("gen_qmute.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "qmute_client.txt"),
            ],
        ),
        (
            "gen_b164.py",
            py
            + [
                gpath("gen_b164.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "s2u_b164.tsv"),
            ],
        ),
        (
            "gen_nat_classes.py",
            py
            + [
                gpath("gen_nat_classes.py"),
                "--gamedata",
                gd,
                "--out",
                os.path.join(out_data, "nat_classes.tsv"),
                "--no-mont",
            ],
        ),
        (
            "gen_world_data.py",
            py + [gpath("gen_world_data.py"), "--gamedata", gd, "--out", out_data],
        ),
    ]

    if include_pinned:
        cmds.append(
            (
                "gen_choice.py",
                py + [gpath("gen_choice.py"), "--gamedata", gd, "--out", out_data],
            )
        )

    if check_mode:
        cmds = [(n, c + ["--check"]) for n, c in cmds]
    return cmds


def main():
    ap = argparse.ArgumentParser(
        description="Unpack STALKER 2 configs via repak+bin2cfg (plus optional --mods-dir overlay) and refresh NOLA static tables."
    )
    ap.add_argument("--game-dir", default=os.environ.get("S2_GAME_DIR", DEFAULT_GAME))
    ap.add_argument("--work-dir", default=os.path.join(REPO, ".tools", "gamedata"))
    ap.add_argument(
        "--gamedata",
        "--game-data",
        dest="gamedata",
        default="",
        help="Use an already-decoded GameData directory (skips unpack+decode)",
    )
    ap.add_argument(
        "--mods-dir",
        default="",
        help="Optional third-party ~mods directory to overlay via tools/mod_overlay.py",
    )
    ap.add_argument(
        "--out-data",
        default="",
        help="Output data directory (defaults to repo data/; required/recommended with --mods-dir)",
    )
    ap.add_argument(
        "--overlay-out",
        default="",
        help="Zero-compiler runtime overlay output directory (e.g. pack_data/<pak_sig>)",
    )
    ap.add_argument(
        "--diff-only",
        action="store_true",
        help="With --overlay-out, write only tables that differ from vanilla data/ (excluding deny-listed internal tables)",
    )
    ap.add_argument(
        "--emit-rc",
        action="store_true",
        help="Also emit s2x_data.rc when using --overlay-out",
    )
    ap.add_argument(
        "--rc-out",
        default="",
        help="Output path for s2x_data.rc (defaults to <out-data>/s2x_data.rc for custom out, else src/s2x_data.rc)",
    )
    ap.add_argument(
        "--reuse-work",
        action="store_true",
        help="Reuse decoded base GameData in --work-dir if already present",
    )
    ap.add_argument(
        "--extract-only",
        action="store_true",
        help="Only unpack + decode (+ overlay if --mods-dir) .cfg files",
    )
    ap.add_argument(
        "--check",
        action="store_true",
        help="Run generators in --check mode (no writes)",
    )
    ap.add_argument(
        "--include-pinned",
        action="store_true",
        help="Also run pinned generators (gen_choice, gen_world_data)",
    )
    ap.add_argument(
        "--skip-bad-bin",
        action="store_true",
        help="Warn instead of failing if a mod .cfg.bin fails decode",
    )
    ap.add_argument(
        "--jobs",
        type=int,
        default=None,
        help="Generators to run at once (default: NOLA_GEN_JOBS, else min(8, CPUs))",
    )
    ap.add_argument(
        "--pak-sig",
        default="",
        help="pak_sig of --mods-dir already computed by the caller (skips hashing the paks again)",
    )
    a = ap.parse_args()
    if a.pak_sig and not re.fullmatch(r"[0-9A-F]{16}|vanilla", a.pak_sig):
        sys.exit("ERROR: --pak-sig must be 16 upper-case hex digits or 'vanilla'")

    work_dir = os.path.abspath(a.work_dir)
    gd = a.gamedata
    if not gd:
        cached = os.path.join(
            work_dir, "cfg", "Stalker2", "Content", "GameLite", "GameData"
        )
        if a.reuse_work and os.path.isdir(cached):
            gd = cached
            print("Reusing decoded base GameData:", gd)
        else:
            sys.path.insert(0, TOOLS)
            import repak_bootstrap

            repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
            gd = unpack_and_decode(repak, a.game_dir, work_dir)

    overlay_out = os.path.abspath(a.overlay_out) if a.overlay_out else ""
    out_data = os.path.abspath(a.out_data) if a.out_data else REPO_DATA
    is_custom_out = bool(overlay_out) or (
        os.path.normcase(out_data) != os.path.normcase(REPO_DATA)
    )
    rc_out = (
        os.path.abspath(a.rc_out)
        if a.rc_out
        else (
            os.path.join(overlay_out or out_data, "s2x_data.rc")
            if is_custom_out
            else REPO_RC
        )
    )

    if a.pak_sig and a.mods_dir:
        pak_sig = a.pak_sig
        print(f"pak_sig={pak_sig} (from caller)")
    else:
        pak_sig, pak_count = (
            compute_pak_sig(a.mods_dir) if a.mods_dir else ("vanilla", 0)
        )
        if a.mods_dir or overlay_out:
            print(f"pak_sig={pak_sig} (paks={pak_count})")

    merged_meta_dir = ""
    touched_subtables = []
    quest_vanilla_mutated = False
    if a.mods_dir:
        if not os.path.isdir(a.mods_dir):
            sys.exit("ERROR: --mods-dir not found: " + a.mods_dir)
        sys.path.insert(0, TOOLS)
        import mod_overlay

        merged_gd = os.path.join(work_dir, "merged", "GameData")
        rep = mod_overlay.merge_mods_into_gamedata(
            gd,
            a.mods_dir,
            out_gamedata=merged_gd,
            dry_run=False,
            skip_bad_bin=a.skip_bad_bin,
            cache_dir=os.path.join(work_dir, "modcache"),
        )
        mod_overlay.print_report(rep)
        touched_subtables = list(rep.get("subtables_touched") or [])
        quest_vanilla_mutated = bool(rep.get("quest_vanilla_mutated"))
        gd = merged_gd
        merged_meta_dir = os.path.dirname(merged_gd)

    print("Effective GameData:", gd)
    if a.extract_only:
        return

    stage_tmp = ""
    try:
        gen_target = out_data
        if overlay_out:
            stage_tmp = tempfile.mkdtemp(prefix="nola_overlay_stage_")
            gen_target = stage_tmp

        if is_custom_out and not a.check:
            os.makedirs(gen_target, exist_ok=True)
            # Seed custom target from vanilla data/ so pinned/uasset/flag tables are present
            for fn in os.listdir(REPO_DATA):
                src_f = os.path.join(REPO_DATA, fn)
                if os.path.isfile(src_f):
                    shutil.copy2(src_f, os.path.join(gen_target, fn))
            if merged_meta_dir and not overlay_out:
                for meta_fn in ("vanilla_quest_sids.txt", "mod_build_manifest.txt"):
                    mp = os.path.join(merged_meta_dir, meta_fn)
                    if os.path.isfile(mp):
                        shutil.copy2(mp, os.path.join(gen_target, meta_fn))

        cmds = [
            (name, cmd)
            for name, cmd in build_generator_commands(
                gd, gen_target, is_custom_out, a.check, a.include_pinned
            )
            if os.path.isfile(os.path.join(TOOLS, name))
        ]
        wave1 = [(n, c) for n, c in cmds if n not in WAVE2_GENERATORS]
        wave2 = [(n, c) for n, c in cmds if n in WAVE2_GENERATORS]
        failed = run_generator_wave(wave1, a.jobs)
        if not failed:
            failed.extend(run_generator_wave(wave2, a.jobs))

        if failed:
            sys.exit(
                "FAILED generators: " + ", ".join("{}({})".format(*x) for x in failed)
            )

        if overlay_out and not a.check:
            diff_res = write_overlay_diff(
                gen_target,
                REPO_DATA,
                overlay_out,
                diff_only=a.diff_only,
                denylist=OVERLAY_DENYLIST,
            )
            if a.emit_rc:
                print(f"Updating {rc_out}...")
                run(
                    [
                        sys.executable,
                        "-I",
                        os.path.join(TOOLS, "gen_x0_data.py"),
                        "--data-dir",
                        gen_target,
                        "--rc-out",
                        rc_out,
                    ],
                    cwd=REPO,
                )
            print("subtables_touched={}".format(",".join(touched_subtables)))
            print(f"quest_vanilla_mutated={1 if quest_vanilla_mutated else 0}")
            print("changed_tables={}".format(",".join(diff_res["written"])))
            print(
                "PASS: overlay pak_sig={} wrote {} changed table(s) into {} (unchanged={}, denied={})".format(
                    pak_sig,
                    len(diff_res["written"]),
                    overlay_out,
                    len(diff_res["unchanged"]),
                    len(diff_res["denied"]),
                )
            )
            return

        if not a.check:
            print(f"Updating {rc_out}...")
            run(
                [
                    sys.executable,
                    "-I",
                    os.path.join(TOOLS, "gen_x0_data.py"),
                    "--data-dir",
                    out_data,
                    "--rc-out",
                    rc_out,
                ],
                cwd=REPO,
            )

        print(f"PASS: refreshed {len(cmds)} generators into {out_data}")
    finally:
        if stage_tmp and os.path.isdir(stage_tmp):
            shutil.rmtree(stage_tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
