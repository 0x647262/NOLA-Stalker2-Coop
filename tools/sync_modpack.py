"""Zero-compiler STALKER 2 modpack + quest-mod sync CLI for NOLA Coop.

Pure Python + repak (no Visual Studio, CMake, or C++ compiler required):
  1. Computes canonical <pak_sig> (XXH64 seed=0) over non-NOLA .pak files in ~mods.
     Exits 0 cleanly if no non-NOLA mod paks are present ("vanilla").
  2. Runs tools/refresh_gamedata.py --mods-dir <mods_dir> --overlay-out <mod_dir>/pack_data/<pak_sig> --diff-only
     and writes <mod_dir>/pack_data/<pak_sig>/pack_manifest.txt.
  3. Checks whether any mod .pak overrides QuestNodePrototypes OR any
     <mod_dir>/mod_data/*/mod_quests.txt exists.
  4. Only if quest prototypes changed, mod_quests.txt exists, or --force-pak is set:
     invokes tools/gen_pak.py to regenerate <mods_dir>/zzzzzz_Nola_P.pak;
     otherwise leaves stock vanilla zzzzzz_Nola_P.pak untouched.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import gen_pak
import mod_overlay
import refresh_gamedata

DEFAULT_GAME_ROOT = refresh_gamedata.DEFAULT_GAME
_SIG_DIR_RE = re.compile(r"^[0-9A-Fa-f]{16}$")


def resolve_game_dirs(game_dir_arg: str = "") -> tuple[str, str]:
    """Return (game_root, stalker2_dir) whether caller passed install root or <install_root>/Stalker2."""
    raw = os.path.abspath(
        game_dir_arg or os.environ.get("S2_GAME_DIR", "") or DEFAULT_GAME_ROOT
    )
    if os.path.basename(raw).lower() == "stalker2" or (
        os.path.isdir(os.path.join(raw, "Content", "Paks"))
        and not os.path.isdir(os.path.join(raw, "Stalker2"))
    ):
        return os.path.dirname(raw), raw
    return raw, os.path.join(raw, "Stalker2")


def _default_list_pak(repak_exe: str):
    def _list(pak_path: str) -> list[str]:
        r = subprocess.run(
            [repak_exe, "list", pak_path],
            capture_output=True,
            text=True,
            check=False,
        )
        if r.returncode != 0:
            raise RuntimeError(
                f"repak list failed on {os.path.basename(pak_path)}: {(r.stderr or r.stdout).strip()[:200]}"
            )
        return [ln.strip() for ln in r.stdout.splitlines() if ln.strip()]

    return _list


def _entry_is_quest_node_proto(entry_path: str) -> bool:
    p = entry_path.replace("\\", "/").strip()
    low = p.lower()
    if "gamelite/" not in low:
        return False
    if not (
        mod_overlay.is_cfg_filename(os.path.basename(low)) or low.endswith(".cfg.bin")
    ):
        return False
    return (
        mod_overlay.classify_subtable(p) == "QuestNodePrototypes"
        or "questnodeprototypes" in low
    )


def inspect_paks_for_quest_overrides(
    mods_dir: str, repak: str | None = None, list_pak_fn=None
) -> list[str]:
    """Return list of non-NOLA mod pak relative paths that override QuestNodePrototypes."""
    entries = refresh_gamedata.iter_mod_paks(mods_dir)
    if not entries:
        return []
    using_default_repak = list_pak_fn is None
    if list_pak_fn is None:
        if not repak:
            import repak_bootstrap

            repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
        list_pak_fn = _default_list_pak(repak)

    hits: list[str] = []
    for rel_low, full_path, size in entries:
        if using_default_repak and size <= 500:
            continue
        pak_entries = list_pak_fn(full_path)
        if any(_entry_is_quest_node_proto(ep) for ep in pak_entries):
            hits.append(rel_low)
    return hits


def decide_quest_pak_rebuild(
    mods_dir: str,
    mod_dir: str,
    force_pak: bool = False,
    repak: str | None = None,
    list_pak_fn=None,
    touched_subtables: list[str] | None = None,
    quest_vanilla_mutated: bool | None = None,
    extra_meta_dirs: list[str] | None = None,
    read_pak_file_fn=None,
) -> tuple[bool, list[str], list[str]]:
    """Decide whether zzzzzz_Nola_P.pak must be rebuilt.

    Returns (should_rebuild, reasons, mod_quests_files).
    """
    reasons: list[str] = []
    mod_data_dir = os.path.join(mod_dir, "mod_data")
    mod_quests_files = gen_pak.discover_mod_quests_files(mod_data_dir)
    if mod_quests_files:
        reasons.append(f"mod_quests.txt found ({len(mod_quests_files)} file(s))")

    meta_mirror, _ = gen_pak.resolve_mod_meta_quests(
        mod_data_dir=mod_data_dir,
        extra_meta_dirs=extra_meta_dirs,
        mods_dir=mods_dir,
        repak=repak,
        list_pak_fn=list_pak_fn,
        read_pak_file_fn=read_pak_file_fn,
    )
    if meta_mirror:
        reasons.append(f"mod_meta.tsv quest mirror ({len(meta_mirror)} quest(s))")

    if quest_vanilla_mutated is True:
        reasons.append("vanilla QuestNodePrototypes mutated in mod overlay")
    elif quest_vanilla_mutated is None:
        quest_paks: list[str] = []
        if touched_subtables is not None and "QuestNodePrototypes" in touched_subtables:
            reasons.append("QuestNodePrototypes overridden in mod overlay")
        if touched_subtables is None or list_pak_fn is not None:
            quest_paks = inspect_paks_for_quest_overrides(
                mods_dir, repak=repak, list_pak_fn=list_pak_fn
            )
            if quest_paks:
                reasons.append(
                    "QuestNodePrototypes overridden in: " + ", ".join(quest_paks)
                )

    if force_pak:
        reasons.append("--force-pak requested")

    return (bool(reasons), reasons, mod_quests_files)


def clean_stale_overlays(
    pack_data_dir: str, keep_sig: str, dry_run: bool = False
) -> list[str]:
    """Remove stale <pak_sig> subdirectories under pack_data_dir (keeping keep_sig)."""
    removed: list[str] = []
    if not os.path.isdir(pack_data_dir):
        return removed
    for entry in sorted(os.listdir(pack_data_dir)):
        if entry == keep_sig:
            continue
        sub = os.path.join(pack_data_dir, entry)
        if not os.path.isdir(sub):
            continue
        if not (
            _SIG_DIR_RE.match(entry)
            or os.path.isfile(os.path.join(sub, "pack_manifest.txt"))
        ):
            continue
        if not dry_run:
            shutil.rmtree(sub)
        removed.append(entry)
    return removed


def write_pack_manifest(
    overlay_out: str,
    pak_sig: str,
    pak_count: int,
    changed_tables: list[str],
    quest_pak_rebuilt: bool,
) -> str:
    """Write <overlay_out>/pack_manifest.txt summarizing the synced modpack overlay."""
    os.makedirs(overlay_out, exist_ok=True)
    path = os.path.join(overlay_out, "pack_manifest.txt")
    lines = [
        f"pak_sig={pak_sig}",
        f"pak_count={pak_count}",
        f"changed_tables={','.join(sorted(changed_tables))}",
        f"quest_pak_rebuilt={1 if quest_pak_rebuilt else 0}",
    ]
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    return path


def _default_runner(cmd: list[str], cwd: str) -> tuple[int, str]:
    r = subprocess.run(
        cmd,
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    if r.stdout:
        sys.stdout.write(r.stdout)
        sys.stdout.flush()
    return r.returncode, r.stdout or ""


def _parse_kv_line(output: str, key: str) -> list[str] | None:
    prefix = key + "="
    for ln in reversed(output.splitlines()):
        s = ln.strip()
        if s.startswith(prefix):
            val = s[len(prefix) :].strip()
            return [x for x in val.split(",") if x]
    return None


def sync_modpack(
    game_dir: str = "",
    mods_dir: str = "",
    mod_dir: str = "",
    gamedata: str = "",
    dry_run: bool = False,
    force_pak: bool = False,
    clean_stale: bool = False,
    skip_bad_bin: bool = False,
    runner=None,
    list_pak_fn=None,
) -> dict:
    """Execute the zero-compiler modpack + quest-mod sync pipeline."""
    game_root, stalker2_dir = resolve_game_dirs(game_dir)
    mods_dir = (
        os.path.abspath(mods_dir)
        if mods_dir
        else os.path.join(stalker2_dir, "Content", "Paks", "~mods")
    )
    mod_dir = (
        os.path.abspath(mod_dir)
        if mod_dir
        else os.path.join(
            stalker2_dir, "Binaries", "Win64", "ue4ss", "Mods", "NolaNative"
        )
    )
    pack_data_dir = os.path.join(mod_dir, "pack_data")

    pak_sig, pak_count = refresh_gamedata.compute_pak_sig(mods_dir)
    print(f"sync_modpack: mods_dir={mods_dir}")
    print(f"sync_modpack: pak_sig={pak_sig} (paks={pak_count})")

    stale_removed: list[str] = []
    if clean_stale:
        stale_removed = clean_stale_overlays(pack_data_dir, pak_sig, dry_run=dry_run)
        for sd in stale_removed:
            verb = "would remove" if dry_run else "removed"
            print(
                f"sync_modpack: {verb} stale overlay {os.path.join(pack_data_dir, sd)}"
            )

    if pak_sig == "vanilla":
        print(
            "sync_modpack: vanilla (no third-party .pak files found) — nothing to overlay."
        )
        return {
            "pak_sig": "vanilla",
            "pak_count": 0,
            "overlay_out": "",
            "changed_tables": [],
            "quest_pak_rebuilt": False,
            "quest_pak_reasons": [],
            "stale_removed": stale_removed,
            "dry_run": dry_run,
        }

    overlay_out = os.path.join(pack_data_dir, pak_sig)
    run_fn = runner or _default_runner
    py = [sys.executable, "-I"]

    touched_subtables: list[str] | None = None
    quest_vanilla_mutated: bool | None = None
    changed_tables: list[str] = []

    if dry_run:
        print(
            f"sync_modpack [dry-run]: would generate diff-only overlay into {overlay_out}"
        )
    else:
        refresh_cmd = py + [
            os.path.join(TOOLS, "refresh_gamedata.py"),
            "--reuse-work",
            "--game-dir",
            game_root,
            "--mods-dir",
            mods_dir,
            "--overlay-out",
            overlay_out,
            "--diff-only",
        ]
        if gamedata:
            refresh_cmd += ["--game-data", os.path.abspath(gamedata)]
        if skip_bad_bin:
            refresh_cmd += ["--skip-bad-bin"]
        rc, out = run_fn(refresh_cmd, REPO)
        if rc != 0:
            raise SystemExit(f"ERROR: refresh_gamedata.py failed ({rc})")
        touched_subtables = _parse_kv_line(out, "subtables_touched")
        qvm_vals = _parse_kv_line(out, "quest_vanilla_mutated")
        if qvm_vals:
            quest_vanilla_mutated = qvm_vals[0] == "1"
        parsed_changed = _parse_kv_line(out, "changed_tables")
        if parsed_changed is not None:
            changed_tables = sorted(parsed_changed)
        elif os.path.isdir(overlay_out):
            changed_tables = sorted(
                fn
                for fn in os.listdir(overlay_out)
                if os.path.isfile(os.path.join(overlay_out, fn))
                and fn.lower() != "pack_manifest.txt"
            )

    need_pak, reasons, _mod_quests_files = decide_quest_pak_rebuild(
        mods_dir=mods_dir,
        mod_dir=mod_dir,
        force_pak=force_pak,
        list_pak_fn=list_pak_fn,
        touched_subtables=touched_subtables,
        quest_vanilla_mutated=quest_vanilla_mutated,
        extra_meta_dirs=[overlay_out],
    )

    pak_out = os.path.join(mods_dir, "zzzzzz_Nola_P.pak")
    legacy_pak = os.path.join(mods_dir, "zzzzzzz_NolaNpcCopy_P.pak")
    if os.path.isfile(legacy_pak):
        if dry_run:
            print(f"sync_modpack [dry-run]: would delete legacy shadow {legacy_pak}")
        else:
            os.remove(legacy_pak)
            print(f"sync_modpack: deleted legacy shadow {legacy_pak}")
    quest_pak_rebuilt = False
    if need_pak:
        reason_str = "; ".join(reasons)
        if dry_run:
            print(f"sync_modpack [dry-run]: would rebuild {pak_out} ({reason_str})")
        else:
            print(f"sync_modpack: rebuilding {pak_out} ({reason_str})")
            pak_cmd = py + [
                os.path.join(TOOLS, "gen_pak.py"),
                "--game-dir",
                game_root,
                "--mods-dir",
                mods_dir,
                "--data",
                overlay_out,
                "--out",
                pak_out,
            ]
            merged_gd = os.path.join(REPO, ".tools", "gamedata", "merged", "GameData")
            if os.path.isdir(merged_gd):
                pak_cmd += ["--gamedata", merged_gd]
            elif gamedata:
                pak_cmd += ["--gamedata", os.path.abspath(gamedata)]
            mod_data_dir = os.path.join(mod_dir, "mod_data")
            if os.path.isdir(mod_data_dir):
                pak_cmd += ["--mod-data-dir", mod_data_dir]
            if skip_bad_bin:
                pak_cmd += ["--skip-bad-bin"]
            rc, _ = run_fn(pak_cmd, REPO)
            if rc != 0:
                raise SystemExit(f"ERROR: gen_pak.py failed ({rc})")
            quest_pak_rebuilt = True
    else:
        print(
            f"sync_modpack: no QuestNodePrototypes overrides or mod_quests.txt — leaving stock {os.path.basename(pak_out)} untouched."
        )

    if not dry_run:
        manifest_path = write_pack_manifest(
            overlay_out=overlay_out,
            pak_sig=pak_sig,
            pak_count=pak_count,
            changed_tables=changed_tables,
            quest_pak_rebuilt=quest_pak_rebuilt,
        )
        print(
            f"sync_modpack: wrote {manifest_path} ({len(changed_tables)} changed table(s), quest_pak_rebuilt={quest_pak_rebuilt})"
        )

    return {
        "pak_sig": pak_sig,
        "pak_count": pak_count,
        "overlay_out": overlay_out,
        "changed_tables": changed_tables,
        "quest_pak_rebuilt": quest_pak_rebuilt,
        "quest_pak_needed": need_pak,
        "quest_pak_reasons": reasons,
        "stale_removed": stale_removed,
        "dry_run": dry_run,
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="Zero-compiler NOLA modpack + quest-mod sync (pure Python + repak; no C++ compiler required)."
    )
    ap.add_argument(
        "--game-dir",
        default="",
        help="STALKER 2 install root or Stalker2/ dir (auto-detects Steam default if omitted)",
    )
    ap.add_argument(
        "--mods-dir",
        default="",
        help="Mod .pak directory (defaults to <game-dir>/Content/Paks/~mods)",
    )
    ap.add_argument(
        "--mod-dir",
        default="",
        help="NolaNative UE4SS mod directory (defaults to <game-dir>/Binaries/Win64/ue4ss/Mods/NolaNative)",
    )
    ap.add_argument(
        "--game-data",
        "--gamedata",
        dest="gamedata",
        default="",
        help="Optional pre-decoded GameData directory",
    )
    ap.add_argument(
        "--dry-run",
        action="store_true",
        help="Inspect modpack and print planned actions without writing files",
    )
    ap.add_argument(
        "--force-pak",
        action="store_true",
        help="Force regeneration of zzzzzz_Nola_P.pak even if no quest overrides were detected",
    )
    ap.add_argument(
        "--clean-stale",
        action="store_true",
        help="Remove stale <mod_dir>/pack_data/<old_sig> directories",
    )
    ap.add_argument(
        "--skip-bad-bin",
        action="store_true",
        help="Warn instead of failing if a mod .cfg.bin fails decode",
    )
    a = ap.parse_args(argv)

    sync_modpack(
        game_dir=a.game_dir,
        mods_dir=a.mods_dir,
        mod_dir=a.mod_dir,
        gamedata=a.gamedata,
        dry_run=a.dry_run,
        force_pak=a.force_pak,
        clean_stale=a.clean_stale,
        skip_bad_bin=a.skip_bad_bin,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
