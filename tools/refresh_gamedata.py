"""Refresh NOLA's .cfg-backed static tables straight from an installed S.T.A.L.K.E.R. 2 copy.

Pipeline:
  1. Ensure trumank's repak.exe is available (auto-builds via cargo if missing).
  2. Unpack GameLite/GameData/**/*.cfg.bin (and *.cfg) from <game-dir>/Stalker2/Content/Paks/pakchunk*.pak.
  3. Decode *.cfg.bin -> plain *.cfg using tools/bin2cfg.py (joric/stalker, Unlicense).
  4. Run the .cfg-driven tools/gen_*.py generators + tools/gen_x0_data.py --rc.

Pinned / special tables skipped by default unless --include-pinned is passed:
  - s2u_artspawn.tsv (wire indices 1..85 are order-sensitive across clients)
  - s2u_choice.tsv   (full-depth quest-graph table)
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
DEFAULT_GAME = r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"

# .cfg-driven generators supporting --gamedata <path> (and --check)
CFG_GENERATORS = [
    "gen_b164.py",
    "gen_cine.py",
    "gen_cont.py",
    "gen_drop_data.py",
    "gen_equip.py",
    "gen_lockbehind.py",
    "gen_loot_sids.py",
    "gen_qbranch.py",
    "gen_qcatch.py",
    "gen_qcopy.py",
    "gen_qdist.py",
    "gen_qevent.py",
    "gen_qitems.py",
    "gen_qmute.py",
    "gen_qobj.py",
    "gen_qshare.py",
    "gen_revive_heal.py",
    "gen_triggers.py",
    "gen_vendor.py",
    "gen_weapons_main.py",
]
PINNED_GENERATORS = [
    "gen_choice.py",
    "gen_world_data.py",
]


def run(cmd, cwd=None, check=True):
    r = subprocess.run(cmd, cwd=cwd)
    if check and r.returncode != 0:
        sys.exit("ERROR: command failed (%d): %s" % (r.returncode, " ".join(cmd)))
    return r.returncode


def unpack_and_decode(repak, game_dir, work_dir):
    paks_dir = os.path.join(game_dir, "Stalker2", "Content", "Paks")
    if not os.path.isdir(paks_dir):
        sys.exit("ERROR: game Paks dir not found: " + paks_dir)
    raw_dir = os.path.join(work_dir, "raw")
    cfg_dir = os.path.join(work_dir, "cfg")
    os.makedirs(raw_dir, exist_ok=True)
    os.makedirs(cfg_dir, exist_ok=True)

    # Unpack non-trivial base/DLC pakchunk*.pak files (> 10 KB so we skip 339-byte IoStore stubs)
    paks = sorted(
        p for p in glob.glob(os.path.join(paks_dir, "pakchunk*-Windows.pak"))
        if os.path.getsize(p) > 10000
    )
    if not paks:
        sys.exit("ERROR: no pakchunk*-Windows.pak files found in " + paks_dir)

    print("Unpacking %d game pak(s) with repak..." % len(paks))
    for pak in paks:
        print("  unpack", os.path.basename(pak))
        run([repak, "unpack", "-q", "-f", "-o", raw_dir, "-i", "Stalker2/Content/GameLite/GameData", "-i", "Stalker2/Content/GameLite/DLCGameData", pak])

    # Copy any already-plain .cfg files and convert .cfg.bin -> .cfg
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

    print("Decoding %d .cfg.bin files with tools/bin2cfg.py (plus %d plain .cfg)..." % (bin_count, plain_count))
    if bin_count > 0:
        run([sys.executable, "-I", os.path.join(TOOLS, "bin2cfg.py"), gl_raw, "-o", gl_cfg])

    gd = os.path.join(gl_cfg, "GameData")
    if not os.path.isdir(gd):
        sys.exit("ERROR: decoded GameData folder missing at " + gd)
    return gd


def main():
    ap = argparse.ArgumentParser(description="Unpack STALKER 2 configs via repak+bin2cfg and refresh NOLA static tables.")
    ap.add_argument("--game-dir", default=os.environ.get("S2_GAME_DIR", DEFAULT_GAME))
    ap.add_argument("--work-dir", default=os.path.join(REPO, ".tools", "gamedata"))
    ap.add_argument("--gamedata", default="", help="Use an already-decoded GameData directory (skips unpack+decode)")
    ap.add_argument("--reuse-work", action="store_true", help="Reuse decoded GameData in --work-dir if already present")
    ap.add_argument("--extract-only", action="store_true", help="Only unpack + decode .cfg files (do not run generators)")
    ap.add_argument("--check", action="store_true", help="Run generators in --check mode (no writes)")
    ap.add_argument("--include-pinned", action="store_true", help="Also run pinned generators (gen_choice, gen_world_data)")
    a = ap.parse_args()

    gd = a.gamedata
    if not gd:
        cached = os.path.join(a.work_dir, "cfg", "Stalker2", "Content", "GameLite", "GameData")
        if a.reuse_work and os.path.isdir(cached):
            gd = cached
            print("Reusing decoded GameData:", gd)
        else:
            sys.path.insert(0, TOOLS)
            import repak_bootstrap
            repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
            gd = unpack_and_decode(repak, a.game_dir, os.path.abspath(a.work_dir))

    print("GameData ready:", gd)
    if a.extract_only:
        return

    gens = list(CFG_GENERATORS) + (list(PINNED_GENERATORS) if a.include_pinned else [])
    failed = []
    for g in gens:
        gp = os.path.join(TOOLS, g)
        if not os.path.isfile(gp):
            continue
        cmd = [sys.executable, "-I", gp, "--gamedata", gd]
        if a.check:
            cmd.append("--check")
        print("Running %s..." % g)
        rc = run(cmd, cwd=REPO, check=False)
        if rc != 0:
            failed.append((g, rc))

    if not a.check:
        print("Updating src/s2x_data.rc...")
        run([sys.executable, "-I", os.path.join(TOOLS, "gen_x0_data.py"), "--rc"], cwd=REPO)

    if failed:
        sys.exit("FAILED generators: " + ", ".join("%s(%d)" % x for x in failed))
    print("PASS: refreshed %d generators from %s" % (len(gens), gd))


if __name__ == "__main__":
    main()
