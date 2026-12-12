"""Zero-compiler STALKER 2 modpack + quest-mod sync CLI for NOLA Coop.

Pure Python + repak (no Visual Studio, CMake, or C++ compiler required):
  1. Computes canonical <pak_sig> (XXH64 seed=0) over non-NOLA .pak files in ~mods.
     Exits 0 cleanly if no non-NOLA mod paks are present ("vanilla").
  2. Runs tools/refresh_gamedata.py --mods-dir <mods_dir> --overlay-out <mod_dir>/pack_data/<pak_sig> --diff-only
     and writes <mod_dir>/pack_data/<pak_sig>/pack_manifest.txt.
  3. Checks whether any mod .pak overrides QuestNodePrototypes OR any
     <mod_dir>/mod_data/*/mod_quests.txt exists.
  4. Maintains the mod delta pak <mods_dir>/zzzzzz_Nola_zMod_P.pak. The stock
     zzzzzz_Nola_P.pak is vanilla and is never rewritten. The delta is rebuilt only
     when its input digest (quest_input_sha16) changes, and removed when no longer needed.
     A quest/faction delta that is empty writes no pak; the manifest records delta_empty=1 so it is
     not re-evaluated until its inputs change.
"""

from __future__ import annotations

import argparse
import hashlib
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
DELTA_PAK_NAME = "zzzzzz_Nola_zMod_P.pak"
# Kept in pack_data/ next to the <pak_sig> folders, so a new pak set whose quest inputs did not change (any
# non-quest mod edit) still knows the quest delta is empty without regenerating it.
DELTA_EMPTY_NAME = "delta_empty.txt"
DEFAULT_VANILLA_GD = os.path.join(
    REPO, ".tools", "gamedata", "cfg", "Stalker2", "Content", "GameLite", "GameData"
)
MOD_META_ENTRY = gen_pak.MOD_META_REL.replace(os.sep, "/")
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


def _as_text(data: bytes | str | None) -> str:
    """Metadata text: UTF-8 (BOM stripped, invalid bytes replaced) with newlines normalized."""
    if data is None:
        return ""
    if isinstance(data, bytes):
        return data.decode("utf-8-sig", errors="replace").replace("\r\n", "\n")
    return data


def _as_bytes(data: bytes | str | None) -> bytes:
    """Raw entry bytes for hashing: injected text is UTF-8 encoded; a missing entry hashes as empty."""
    if data is None:
        return b""
    if isinstance(data, str):
        return data.encode("utf-8", errors="replace")
    return data


def _default_read_pak_bytes(repak_exe: str):
    def _read(pak_path: str, entry_path: str) -> bytes | None:
        r = subprocess.run(
            [repak_exe, "get", pak_path, entry_path],
            capture_output=True,
            check=False,
        )
        return r.stdout if r.returncode == 0 else None

    return _read


def _default_read_pak(repak_exe: str):
    read_bytes = _default_read_pak_bytes(repak_exe)

    def _read(pak_path: str, entry_path: str) -> str:
        return _as_text(read_bytes(pak_path, entry_path))

    return _read


def _pak_readers(list_pak_fn=None, read_pak_file_fn=None):
    """Return (list_fn, text_read_fn, bytes_read_fn, using_default_repak); missing callables default to repak."""
    if list_pak_fn is not None and read_pak_file_fn is not None:
        return list_pak_fn, read_pak_file_fn, read_pak_file_fn, False
    import repak_bootstrap

    repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
    return (
        list_pak_fn or _default_list_pak(repak),
        read_pak_file_fn or _default_read_pak(repak),
        read_pak_file_fn or _default_read_pak_bytes(repak),
        list_pak_fn is None,
    )


def _entry_in_subtable(entry_path: str, subtable: str) -> bool:
    p = entry_path.replace("\\", "/").strip()
    low = p.lower()
    if "gamelite/" not in low:
        return False
    if not (
        mod_overlay.is_cfg_filename(os.path.basename(low)) or low.endswith(".cfg.bin")
    ):
        return False
    return mod_overlay.classify_subtable(p) == subtable or subtable.lower() in low


def _entry_is_delta_input(entry_path: str) -> bool:
    """Quest-node or relation cfg inside a gamelite tree: these feed the mod delta pak."""
    low = entry_path.replace("\\", "/").strip().lower()
    if "gamelite/" not in low:
        return False
    if not (
        mod_overlay.is_cfg_filename(os.path.basename(low)) or low.endswith(".cfg.bin")
    ):
        return False
    return "questnodeprototypes" in low or "relationprototypes" in low


def inspect_paks_for_delta_inputs(
    mods_dir: str, repak: str | None = None, list_pak_fn=None
) -> tuple[list[str], list[str]]:
    """Non-NOLA mod paks overriding QuestNodePrototypes, and those overriding RelationPrototypes."""
    entries = refresh_gamedata.iter_mod_paks(mods_dir)
    if not entries:
        return [], []
    using_default_repak = list_pak_fn is None
    if list_pak_fn is None:
        if not repak:
            import repak_bootstrap

            repak = repak_bootstrap.ensure_repak(os.path.join(REPO, ".tools", "repak"))
        list_pak_fn = _default_list_pak(repak)

    quest_hits: list[str] = []
    relation_hits: list[str] = []
    for rel_low, full_path, _size in entries:
        if using_default_repak and not mod_overlay.pak_has_entries(full_path):
            continue
        pak_entries = list_pak_fn(full_path)
        if any(_entry_in_subtable(ep, "QuestNodePrototypes") for ep in pak_entries):
            quest_hits.append(rel_low)
        if any(_entry_in_subtable(ep, "RelationPrototypes") for ep in pak_entries):
            relation_hits.append(rel_low)
    return quest_hits, relation_hits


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
    """Decide whether the mod delta pak must be (re)evaluated.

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

    touched = touched_subtables or []
    if quest_vanilla_mutated is True:
        reasons.append("vanilla QuestNodePrototypes mutated in mod overlay")
    elif quest_vanilla_mutated is None and "QuestNodePrototypes" in touched:
        reasons.append("QuestNodePrototypes overridden in mod overlay")
    if "RelationPrototypes" in touched:
        reasons.append("RelationPrototypes overridden in mod overlay")
    if quest_vanilla_mutated is None and (
        touched_subtables is None or list_pak_fn is not None
    ):
        quest_paks, relation_paks = inspect_paks_for_delta_inputs(
            mods_dir, repak=repak, list_pak_fn=list_pak_fn
        )
        if quest_paks:
            reasons.append(
                "QuestNodePrototypes overridden in: " + ", ".join(quest_paks)
            )
        if relation_paks and "RelationPrototypes" not in touched:
            reasons.append(
                "RelationPrototypes overridden in: " + ", ".join(relation_paks)
            )

    if force_pak:
        reasons.append("--force-pak requested")

    return (bool(reasons), reasons, mod_quests_files)


def quest_input_sha16(
    mods_dir: str,
    mod_dir: str,
    list_pak_fn,
    read_pak_bytes_fn,
    skip_tiny: bool = False,
    extra_meta_dirs: list[str] | None = None,
) -> str:
    """16-hex digest of every input the mod delta pak is derived from.

    Covers quest-node and relation cfgs inside non-NOLA paks, in-pak NOLA mod_meta.tsv,
    and loose mod_data mod_quests.txt / mod_meta.tsv. Pak-set churn that leaves these
    untouched keeps the same digest, so the delta pak is not rebuilt for it.
    """
    h = hashlib.sha256()
    h.update(f"pak_schema={gen_pak.PAK_SCHEMA}\n".encode())
    for rel_low, full, _size in refresh_gamedata.iter_mod_paks(mods_dir):
        if skip_tiny and not mod_overlay.pak_has_entries(full):
            continue
        for ep in sorted(list_pak_fn(full)):
            low = ep.replace("\\", "/").lower()
            if not (_entry_is_delta_input(ep) or low.endswith("nola/mod_meta.tsv")):
                continue
            h.update(f"pak:{rel_low}:{ep}\n".encode())
            h.update(_as_bytes(read_pak_bytes_fn(full, ep)))
            h.update(b"\n")

    mod_data_dir = os.path.join(mod_dir, "mod_data")
    loose = gen_pak.discover_mod_quests_files(
        mod_data_dir
    ) + gen_pak.discover_mod_meta_files(mod_data_dir, extra_dirs=extra_meta_dirs)
    for fp in sorted(loose):
        h.update(f"file:{os.path.basename(fp).lower()}\n".encode())
        with open(fp, "rb") as fh:
            h.update(fh.read())
        h.update(b"\n")
    return h.hexdigest()[:16]


def _parse_kv_text(text: str) -> dict[str, str]:
    kv: dict[str, str] = {}
    for ln in text.splitlines():
        k, sep, v = ln.partition("=")
        if sep:
            kv[k.strip()] = v.strip()
    return kv


def read_delta_meta(pak_path: str, read_pak_file_fn) -> dict[str, str]:
    """Key=value pairs from the mod delta pak's mod_pak_meta.txt; empty when no delta pak exists."""
    if not os.path.isfile(pak_path):
        return {}
    return _parse_kv_text(_as_text(read_pak_file_fn(pak_path, MOD_META_ENTRY)))


def read_pack_manifest(path: str) -> dict[str, str]:
    """Key=value pairs from a pack_manifest.txt; empty when missing or unreadable."""
    try:
        with open(path, encoding="utf-8") as fh:
            return _parse_kv_text(fh.read())
    except (OSError, UnicodeDecodeError):
        return {}


def vanilla_quest_stamp(vanilla_gd: str) -> str:
    """16-hex digest of the vanilla quest-node and relation files gen_pak diffs against (paths, sizes, mtimes)."""
    h = hashlib.sha256()
    if os.path.isdir(vanilla_gd):
        roots = [vanilla_gd]
        dlc = gen_pak.dlc_root_of(vanilla_gd)
        if dlc:
            roots += [
                os.path.join(dlc, e)
                for e in sorted(os.listdir(dlc))
                if os.path.isdir(os.path.join(dlc, e))
            ]
        for root in roots:
            for name in ("QuestNodePrototypes", "RelationPrototypes"):
                for p in gen_pak.cfg_paths(
                    os.path.join(root, name + ".cfg"), os.path.join(root, name)
                ):
                    st = os.stat(p)
                    rel = os.path.relpath(p, vanilla_gd).replace("\\", "/")
                    h.update(f"{rel}|{st.st_size}|{st.st_mtime_ns}\n".encode())
    return h.hexdigest()[:16]


def read_delta_empty(pack_data_dir: str) -> dict[str, str]:
    """The last empty-delta record: quest_input_sha16 and vanilla stamp it was computed for (empty if none)."""
    return read_pack_manifest(os.path.join(pack_data_dir, DELTA_EMPTY_NAME))


def write_delta_empty(pack_data_dir: str, quest_sha16: str, vanilla: str) -> None:
    os.makedirs(pack_data_dir, exist_ok=True)
    with open(
        os.path.join(pack_data_dir, DELTA_EMPTY_NAME),
        "w",
        encoding="utf-8",
        newline="\n",
    ) as fh:
        fh.write(
            f"pak_schema={gen_pak.PAK_SCHEMA}\nquest_input_sha16={quest_sha16}\nvanilla={vanilla}\n"
        )


def delta_empty_known(
    manifest: dict[str, str], record: dict[str, str], quest_sha16: str, vanilla: str
) -> bool:
    """The quest delta for these inputs was already found empty: in this pak set's manifest, or in the shared record."""
    if (
        manifest.get("quest_input_sha16") == quest_sha16
        and manifest.get("delta_empty") == "1"
    ):
        return True
    return (
        record.get("pak_schema") == str(gen_pak.PAK_SCHEMA)
        and record.get("quest_input_sha16") == quest_sha16
        and record.get("vanilla") == vanilla
    )


def delta_pak_is_current(meta: dict[str, str], quest_sha16: str) -> bool:
    return (
        meta.get("pak_schema") == str(gen_pak.PAK_SCHEMA)
        and meta.get("mod_delta") == "1"
        and meta.get("quest_input_sha16") == quest_sha16
    )


def _remove_delta_pak(path: str, dry_run: bool) -> bool:
    if not os.path.isfile(path):
        return False
    if dry_run:
        print(f"sync_modpack [dry-run]: would delete {path}")
    else:
        os.remove(path)
        print(f"sync_modpack: deleted {path}")
    return True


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
    quest_input_sha16: str = "",
    delta_empty: bool = False,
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
    if quest_input_sha16:
        lines.append(f"quest_input_sha16={quest_input_sha16}")
    if delta_empty:
        lines.append("delta_empty=1")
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
    no_pak: bool = False,
    read_pak_file_fn=None,
) -> dict:
    """Execute the zero-compiler modpack + quest-mod sync pipeline."""
    if no_pak and force_pak:
        raise ValueError("--no-pak and --force-pak are mutually exclusive")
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
    delta_pak = os.path.join(mods_dir, DELTA_PAK_NAME)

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
        mod_pak_removed = False if no_pak else _remove_delta_pak(delta_pak, dry_run)
        return {
            "pak_sig": "vanilla",
            "pak_count": 0,
            "overlay_out": "",
            "changed_tables": [],
            "quest_pak_rebuilt": False,
            "quest_pak_reasons": [],
            "mod_pak_removed": mod_pak_removed,
            "delta_pak": delta_pak,
            "quest_input_sha16": "",
            "delta_empty": False,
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
            "--pak-sig",
            pak_sig,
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
        read_pak_file_fn=read_pak_file_fn,
    )

    legacy_pak = os.path.join(mods_dir, "zzzzzzz_NolaNpcCopy_P.pak")
    if os.path.isfile(legacy_pak):
        if dry_run:
            print(f"sync_modpack [dry-run]: would delete legacy shadow {legacy_pak}")
        else:
            os.remove(legacy_pak)
            print(f"sync_modpack: deleted legacy shadow {legacy_pak}")

    quest_pak_rebuilt = False
    quest_sha16 = ""
    mod_pak_removed = False
    delta_empty = False
    delta_exists = os.path.isfile(delta_pak)
    if need_pak or (no_pak and delta_exists):
        list_fn, read_text_fn, read_bytes_fn, using_default = _pak_readers(
            list_pak_fn, read_pak_file_fn
        )
        quest_sha16 = quest_input_sha16(
            mods_dir,
            mod_dir,
            list_fn,
            read_bytes_fn,
            skip_tiny=using_default,
            extra_meta_dirs=[overlay_out],
        )
    if no_pak:
        print(f"sync_modpack: --no-pak: {DELTA_PAK_NAME} left as is.")
    elif not need_pak:
        print(
            "sync_modpack: no QuestNodePrototypes overrides or mod_quests.txt — "
            f"stock zzzzzz_Nola_P.pak untouched; {DELTA_PAK_NAME} not needed."
        )
        mod_pak_removed = _remove_delta_pak(delta_pak, dry_run)
    else:
        meta = read_delta_meta(delta_pak, read_text_fn)
        manifest = read_pack_manifest(os.path.join(overlay_out, "pack_manifest.txt"))
        vanilla_stamp = vanilla_quest_stamp(
            os.path.abspath(gamedata) if gamedata else DEFAULT_VANILLA_GD
        )
        reason_str = "; ".join(reasons)
        if not force_pak and delta_pak_is_current(meta, quest_sha16):
            print(
                f"sync_modpack: {DELTA_PAK_NAME} current (quest_input_sha16={quest_sha16}) — not rebuilt."
            )
        elif (
            not force_pak
            and not delta_exists
            and delta_empty_known(
                manifest, read_delta_empty(pack_data_dir), quest_sha16, vanilla_stamp
            )
        ):
            print(
                f"sync_modpack: quest delta still empty (quest_input_sha16={quest_sha16}) — gen_pak skipped."
            )
            delta_empty = True
        elif dry_run:
            print(
                f"sync_modpack [dry-run]: would rebuild {delta_pak} ({reason_str}; quest_input_sha16={quest_sha16})"
            )
        else:
            print(f"sync_modpack: rebuilding {delta_pak} ({reason_str})")
            pak_cmd = py + [
                os.path.join(TOOLS, "gen_pak.py"),
                "--game-dir",
                game_root,
                "--mods-dir",
                mods_dir,
                "--data",
                overlay_out,
                "--delta-out",
                delta_pak,
                "--pak-sig",
                pak_sig,
                "--quest-input-sha16",
                quest_sha16,
            ]
            merged_gd = os.path.join(REPO, ".tools", "gamedata", "merged", "GameData")
            if os.path.isdir(merged_gd):
                pak_cmd += ["--gamedata", merged_gd]
            if gamedata:
                pak_cmd += ["--vanilla-gamedata", os.path.abspath(gamedata)]
            mod_data_dir = os.path.join(mod_dir, "mod_data")
            if os.path.isdir(mod_data_dir):
                pak_cmd += ["--mod-data-dir", mod_data_dir]
            if skip_bad_bin:
                pak_cmd += ["--skip-bad-bin"]
            had_delta_before = os.path.isfile(delta_pak)
            rc, _ = run_fn(pak_cmd, REPO)
            if rc != 0:
                raise SystemExit(f"ERROR: gen_pak.py failed ({rc})")
            has_delta_after = os.path.isfile(delta_pak)
            quest_pak_rebuilt = has_delta_after
            mod_pak_removed = had_delta_before and not has_delta_after
            delta_empty = not has_delta_after
            if delta_empty:
                write_delta_empty(pack_data_dir, quest_sha16, vanilla_stamp)
                print(
                    f"sync_modpack: gen_pak wrote no {DELTA_PAK_NAME} (no effective quest/faction delta)."
                )

    if not dry_run:
        manifest_path = write_pack_manifest(
            overlay_out=overlay_out,
            pak_sig=pak_sig,
            pak_count=pak_count,
            changed_tables=changed_tables,
            quest_pak_rebuilt=quest_pak_rebuilt,
            quest_input_sha16=quest_sha16,
            delta_empty=delta_empty,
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
        "quest_input_sha16": quest_sha16,
        "mod_pak_removed": mod_pak_removed,
        "delta_empty": delta_empty,
        "delta_pak": delta_pak,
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
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument(
        "--force-pak",
        action="store_true",
        help="Force rebuild of the mod delta pak even if its inputs are unchanged",
    )
    mode.add_argument(
        "--no-pak",
        action="store_true",
        help="Refresh the overlay only; do not build or delete the mod delta pak",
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
        no_pak=a.no_pak,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
