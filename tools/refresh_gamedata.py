"""Refresh NOLA's .cfg-backed static tables from STALKER 2 (and optional --mods-dir).

Pipeline:
  1. Ensure trumank's repak.exe is available (auto-builds via cargo if missing).
  2. Unpack GameLite/GameData/**/*.cfg.bin (and *.cfg) from <game-dir>/Stalker2/Content/Paks/pakchunk*.pak.
  3. Decode *.cfg.bin -> plain *.cfg using tools/bin2cfg.py (joric/stalker, Unlicense).
  4. If --mods-dir is provided: run tools/mod_overlay.py ({bpatch} AST merger) into a
     merged GameData workdir and seed --out-data from vanilla data/ (never dirtying repo data/).
  5. Run all .cfg-driven tools/gen_*.py scripts in strict dependency order
     (gen_loot_sids BEFORE gen_drop_data; gen_triggers -> gen_qdist -> gen_lockbehind;
      gen_qitems BEFORE gen_qbranch), then tools/gen_x0_data.py --data-dir --rc-out.
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
REPO_DATA = os.path.join(REPO, "data")
REPO_RC = os.path.join(REPO, "src", "s2x_data.rc")
DEFAULT_GAME = r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"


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


def build_generator_commands(gd, out_data, is_custom_out, check_mode, include_pinned):
    """Build ordered (name, argv) list matching each generator's exact --out (dir vs file) CLI."""
    py = [sys.executable, "-I"]

    def gpath(name):
        return os.path.join(TOOLS, name)

    cmds = [
        # 1. Items & Weapons (strict order: gen_loot_sids BEFORE gen_drop_data!)
        ("gen_loot_sids.py", py + [gpath("gen_loot_sids.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_drop_data.py", py + [gpath("gen_drop_data.py"), "--gamedata", gd, "--loot", os.path.join(out_data, "loot_sids.tsv"), "--out", os.path.join(out_data, "s2u_drop.tsv")]),
        ("gen_equip.py", py + [gpath("gen_equip.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_weapons_main.py", py + [gpath("gen_weapons_main.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_revive_heal.py", py + [gpath("gen_revive_heal.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_cont.py", py + [gpath("gen_cont.py"), "--gamedata", gd, "--out", out_data]),
        # 2. Vendors (emit s2n_vend.inc into out_data when custom out, else default src/s2n_vend.inc)
        ("gen_vendor.py", py + [gpath("gen_vendor.py"), "--gamedata", gd, "--out", out_data] + (
            ["--inc-out", os.path.join(out_data, "s2n_vend.inc")] if is_custom_out else []
        )),
        # 3. Cinematics, Triggers -> QDist -> LockBehind
        ("gen_cine.py", py + [gpath("gen_cine.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_triggers.py", py + [gpath("gen_triggers.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_qdist.py", py + [gpath("gen_qdist.py"), "--gamedata", gd, "--in", os.path.join(out_data, "s2u_triggers.tsv"), "--out", os.path.join(out_data, "s2u_triggers.tsv")]),
        ("gen_lockbehind.py", py + [gpath("gen_lockbehind.py"), "--gamedata", gd, "--trig", os.path.join(out_data, "s2u_triggers.tsv"), "--out", os.path.join(out_data, "s2u_lockbehind.tsv")]),
        # 4. Quests (strict order: gen_qitems BEFORE gen_qbranch)
        ("gen_qitems.py", py + [gpath("gen_qitems.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_qevent.py", py + [gpath("gen_qevent.py"), "--gamedata", gd, "--out", out_data]),
        ("gen_qbranch.py", py + [gpath("gen_qbranch.py"), "--gamedata", gd, "--qitems", os.path.join(out_data, "s2u_qitems.tsv"), "--out", os.path.join(out_data, "s2u_qbranch.tsv")]),
        ("gen_qcatch.py", py + [gpath("gen_qcatch.py"), "--gamedata", gd, "--out", os.path.join(out_data, "s2u_qcatch.tsv")]),
        ("gen_qobj.py", py + [gpath("gen_qobj.py"), "--gamedata", gd, "--out", os.path.join(out_data, "s2u_qobj.tsv")]),
        ("gen_qmute.py", py + [gpath("gen_qmute.py"), "--gamedata", gd, "--out", os.path.join(out_data, "qmute_client.txt")]),
    ]

    if not is_custom_out:
        cmds.append(("gen_b164.py", py + [gpath("gen_b164.py"), "--gamedata", gd]))

    if include_pinned:
        cmds.append(("gen_choice.py", py + [gpath("gen_choice.py"), "--gamedata", gd, "--out", out_data]))
        cmds.append(("gen_world_data.py", py + [gpath("gen_world_data.py"), "--gamedata", gd, "--out", out_data]))

    if check_mode:
        # Only append --check to generators that support it
        no_check = {"gen_qdist.py", "gen_lockbehind.py"}
        cmds = [(n, c + ([] if n in no_check else ["--check"])) for n, c in cmds]
    return cmds


def main():
    ap = argparse.ArgumentParser(description="Unpack STALKER 2 configs via repak+bin2cfg (plus optional --mods-dir overlay) and refresh NOLA static tables.")
    ap.add_argument("--game-dir", default=os.environ.get("S2_GAME_DIR", DEFAULT_GAME))
    ap.add_argument("--work-dir", default=os.path.join(REPO, ".tools", "gamedata"))
    ap.add_argument("--gamedata", default="", help="Use an already-decoded GameData directory (skips unpack+decode)")
    ap.add_argument("--mods-dir", default="", help="Optional third-party ~mods directory to overlay via tools/mod_overlay.py")
    ap.add_argument("--out-data", default="", help="Output data directory (defaults to repo data/; required/recommended with --mods-dir)")
    ap.add_argument("--rc-out", default="", help="Output path for s2x_data.rc (defaults to <out-data>/s2x_data.rc for custom out, else src/s2x_data.rc)")
    ap.add_argument("--reuse-work", action="store_true", help="Reuse decoded base GameData in --work-dir if already present")
    ap.add_argument("--extract-only", action="store_true", help="Only unpack + decode (+ overlay if --mods-dir) .cfg files")
    ap.add_argument("--check", action="store_true", help="Run generators in --check mode (no writes)")
    ap.add_argument("--include-pinned", action="store_true", help="Also run pinned generators (gen_choice, gen_world_data)")
    ap.add_argument("--skip-bad-bin", action="store_true", help="Warn instead of failing if a mod .cfg.bin fails decode")
    a = ap.parse_args()

    work_dir = os.path.abspath(a.work_dir)
    gd = a.gamedata
    if not gd:
        cached = os.path.join(work_dir, "cfg", "Stalker2", "Content", "GameLite", "GameData")
        if a.reuse_work and os.path.isdir(cached):
            gd = cached
            print("Reusing decoded base GameData:", gd)
        else:
            sys.path.insert(0, TOOLS)
            import repak_bootstrap
            repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
            gd = unpack_and_decode(repak, a.game_dir, work_dir)

    out_data = os.path.abspath(a.out_data) if a.out_data else REPO_DATA
    is_custom_out = os.path.normcase(out_data) != os.path.normcase(REPO_DATA)
    rc_out = os.path.abspath(a.rc_out) if a.rc_out else (os.path.join(out_data, "s2x_data.rc") if is_custom_out else REPO_RC)

    merged_meta_dir = ""
    if a.mods_dir:
        if not os.path.isdir(a.mods_dir):
            sys.exit("ERROR: --mods-dir not found: " + a.mods_dir)
        sys.path.insert(0, TOOLS)
        import mod_overlay
        merged_gd = os.path.join(work_dir, "merged", "GameData")
        rep = mod_overlay.merge_mods_into_gamedata(gd, a.mods_dir, out_gamedata=merged_gd, dry_run=False, skip_bad_bin=a.skip_bad_bin)
        mod_overlay.print_report(rep)
        gd = merged_gd
        merged_meta_dir = os.path.dirname(merged_gd)

    print("Effective GameData:", gd)
    if a.extract_only:
        return

    if is_custom_out and not a.check:
        os.makedirs(out_data, exist_ok=True)
        # Seed custom out_data from vanilla data/ so pinned/uasset/flag tables are present
        for fn in os.listdir(REPO_DATA):
            src_f = os.path.join(REPO_DATA, fn)
            if os.path.isfile(src_f):
                shutil.copy2(src_f, os.path.join(out_data, fn))
        if merged_meta_dir:
            for meta_fn in ("vanilla_quest_sids.txt", "mod_build_manifest.txt"):
                mp = os.path.join(merged_meta_dir, meta_fn)
                if os.path.isfile(mp):
                    shutil.copy2(mp, os.path.join(out_data, meta_fn))

    cmds = build_generator_commands(gd, out_data, is_custom_out, a.check, a.include_pinned)
    failed = []
    for name, cmd in cmds:
        if not os.path.isfile(os.path.join(TOOLS, name)):
            continue
        print("Running %s..." % name)
        rc = run(cmd, cwd=REPO, check=False)
        if rc != 0:
            failed.append((name, rc))

    if failed:
        sys.exit("FAILED generators: " + ", ".join("%s(%d)" % x for x in failed))

    if not a.check:
        print("Updating %s..." % rc_out)
        run([sys.executable, "-I", os.path.join(TOOLS, "gen_x0_data.py"), "--data-dir", out_data, "--rc-out", rc_out], cwd=REPO)

    print("PASS: refreshed %d generators into %s" % (len(cmds), out_data))


if __name__ == "__main__":
    main()
