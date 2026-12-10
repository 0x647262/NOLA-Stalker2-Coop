#!/usr/bin/env python3
r"""Migrate solo Stalker 2 saves into NOLA's isolated Host co-op save store.

Zero-dependency CLI that copies:
    <Saved[_<suffix>]>\<STEAM|NULL>\SaveGames\*
into:
    <Saved[_<suffix>]>\<STEAM|NULL>\<coopsavedir>\Host\*

Safety invariants:
- Refuses to run while Stalker2*.exe is running unless --force is given.
- Non-destructive by default: refuses if Host\CampaignsSave.sav exists unless --overwrite.
- Optional --backup (with --overwrite) copies existing Host\ content (excluding NolaMeta\)
  to a timestamped folder outside the <coopsavedir> root before overwriting.
- Always preserves Host\NolaMeta\, never modifies SaveGames\ or <coopsavedir>\Client\.
- Copies subdirectories (Data\, Thumbnails\, TempCampaigns\, ...) first, top-level files
  second, and CampaignsSave.sav LAST via atomic temp-file + os.replace() + os.utime().
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes
import datetime
import os
from pathlib import Path
import sys
from typing import Callable


CHUNK_BYTES = 64 * 1024
SKIP_DIR_NAMES = {"host", "client", "nolameta"}
PLATFORMS = ("STEAM", "NULL")


class MigrationError(RuntimeError):
    """Raised on validation or operational errors."""


def valid_segment(seg: str, max_len: int = 48) -> bool:
    """Validate a single Windows folder segment matching csx::valid_segment()."""
    if not seg or len(seg) > max_len or seg in (".", ".."):
        return False
    for ch in seg:
        code = ord(ch)
        if code < 0x20 or code >= 0x7F or ch in '\\/:*?"<>|':
            return False
    if seg[0] == " " or seg[-1] in (" ", "."):
        return False
    if seg.lower() == "savegames":
        return False
    return True


def _strip_inline_comment(line: str) -> str:
    in_quote: str | None = None
    escaped = False
    for idx, ch in enumerate(line):
        if escaped:
            escaped = False
            continue
        if in_quote:
            if ch == "\\":
                escaped = True
            elif ch == in_quote:
                in_quote = None
            continue
        if ch in ('"', "'"):
            in_quote = ch
        elif ch == "#":
            return line[:idx]
    return line


def _is_valid_flag_token(val: str) -> bool:
    """Match C++ parse_flags_text() accepted token characters ([A-Za-z0-9._,-:])."""
    return bool(val) and all(c.isalnum() or c in "._,-:" for c in val)


def read_coopsavedir_from_flags(saved_dir: Path) -> str:
    """Read coopsavedir= from <Saved>\\NOLA\\flags.txt (or base Saved\\NOLA\\flags.txt), defaulting to SaveGamesNOLA."""
    flags_path = saved_dir / "NOLA" / "flags.txt"
    if not flags_path.is_file() and saved_dir.name != "Saved":
        base_flags = saved_dir.parent / "Saved" / "NOLA" / "flags.txt"
        if base_flags.is_file():
            flags_path = base_flags
    if not flags_path.is_file():
        return "SaveGamesNOLA"
    raw = flags_path.read_text(encoding="utf-8", errors="replace")
    if raw.startswith("\ufeff"):
        raw = raw[1:]
    found: str | None = None
    for line in raw.splitlines():
        cleaned = _strip_inline_comment(line).strip()
        if not cleaned or "=" not in cleaned:
            continue
        key, val = cleaned.split("=", 1)
        if key.strip() != "coopsavedir":
            continue
        val = val.strip()
        if not _is_valid_flag_token(val):
            continue
        found = val
    if not found:
        return "SaveGamesNOLA"
    if not valid_segment(found):
        raise MigrationError(f"Invalid coopsavedir={found!r} in {flags_path}")
    return found


def find_running_stalker2_processes() -> list[str]:
    """Return matching Stalker2*.exe process names currently running on Windows."""
    if os.name != "nt":
        return []

    TH32CS_SNAPPROCESS = 0x00000002
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
    MAX_PATH = 260

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", ctypes.wintypes.DWORD),
            ("cntUsage", ctypes.wintypes.DWORD),
            ("th32ProcessID", ctypes.wintypes.DWORD),
            ("th32DefaultHeapID", ctypes.POINTER(ctypes.c_ulong)),
            ("th32ModuleID", ctypes.wintypes.DWORD),
            ("cntThreads", ctypes.wintypes.DWORD),
            ("th32ParentProcessID", ctypes.wintypes.DWORD),
            ("pcPriClassBase", ctypes.c_long),
            ("dwFlags", ctypes.wintypes.DWORD),
            ("szExeFile", ctypes.c_wchar * MAX_PATH),
        ]

    kernel32 = ctypes.windll.kernel32
    kernel32.CreateToolhelp32Snapshot.restype = ctypes.wintypes.HANDLE
    kernel32.CreateToolhelp32Snapshot.argtypes = [
        ctypes.wintypes.DWORD,
        ctypes.wintypes.DWORD,
    ]
    kernel32.Process32FirstW.restype = ctypes.wintypes.BOOL
    kernel32.Process32FirstW.argtypes = [
        ctypes.wintypes.HANDLE,
        ctypes.POINTER(PROCESSENTRY32W),
    ]
    kernel32.Process32NextW.restype = ctypes.wintypes.BOOL
    kernel32.Process32NextW.argtypes = [
        ctypes.wintypes.HANDLE,
        ctypes.POINTER(PROCESSENTRY32W),
    ]
    kernel32.CloseHandle.argtypes = [ctypes.wintypes.HANDLE]

    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == INVALID_HANDLE_VALUE:
        return []

    hits: list[str] = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = kernel32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            exe_name = entry.szExeFile
            low = exe_name.lower()
            if low.startswith("stalker2") and low.endswith(".exe"):
                hits.append(exe_name)
            ok = kernel32.Process32NextW(snap, ctypes.byref(entry))
    finally:
        kernel32.CloseHandle(snap)
    return hits


def resolve_saved_dir(
    saved_dir_arg: str | None,
    suffix: str | None,
    local_appdata: Path | None = None,
) -> Path:
    """Resolve the Stalker2 Saved[_<suffix>] directory."""
    if saved_dir_arg:
        p = Path(saved_dir_arg).expanduser()
        if not p.is_dir():
            raise MigrationError(f"Saved directory does not exist: {p}")
        return p

    if local_appdata is None:
        env_val = os.environ.get("LOCALAPPDATA")
        if env_val:
            local_appdata = Path(env_val)
        else:
            local_appdata = Path.home() / "AppData" / "Local"

    base = local_appdata / "Stalker2"
    if suffix is not None:
        clean_suffix = suffix.lstrip("_")
        name = f"Saved_{clean_suffix}" if clean_suffix else "Saved"
        p = base / name
        if not p.is_dir():
            raise MigrationError(f"Saved directory does not exist: {p}")
        return p

    default_saved = base / "Saved"
    if default_saved.is_dir():
        return default_saved

    if base.is_dir():
        suffixed = sorted(
            d for d in base.iterdir() if d.is_dir() and d.name.startswith("Saved_")
        )
        if len(suffixed) == 1:
            return suffixed[0]
        if len(suffixed) > 1:
            names = ", ".join(d.name for d in suffixed)
            raise MigrationError(
                f"Multiple suffixed Saved folders found ({names}) and default Saved/ is missing; "
                "specify --suffix or --saved-dir"
            )

    raise MigrationError(f"Could not find Stalker2 Saved directory under {base}")


def discover_platforms(saved_dir: Path, platform_arg: str | None) -> list[str]:
    """Return platform folder names (STEAM, NULL) to migrate."""
    if platform_arg and platform_arg.lower() != "all":
        plat = platform_arg.upper()
        if plat not in PLATFORMS:
            raise MigrationError(
                f"Unsupported platform {platform_arg!r}; expected STEAM, NULL, or all"
            )
        idx = saved_dir / plat / "SaveGames" / "CampaignsSave.sav"
        if not idx.is_file():
            raise MigrationError(f"No solo CampaignsSave.sav found at {idx}")
        return [plat]

    found = [
        p
        for p in PLATFORMS
        if (saved_dir / p / "SaveGames" / "CampaignsSave.sav").is_file()
    ]
    if not found:
        raise MigrationError(
            f"No solo SaveGames\\CampaignsSave.sav found under {saved_dir} (STEAM or NULL)"
        )
    return found


def _is_tmp_file(name: str) -> bool:
    return name.lower().endswith(".tmp")


def _collect_source_files(
    src_dir: Path,
) -> tuple[list[tuple[Path, Path]], list[tuple[Path, Path]], list[tuple[Path, Path]]]:
    """Return (sub_files, top_files, idx_files) relative pairs inside src_dir."""
    sub_files: list[tuple[Path, Path]] = []
    top_files: list[tuple[Path, Path]] = []
    idx_files: list[tuple[Path, Path]] = []

    entries = sorted(src_dir.iterdir(), key=lambda p: p.name.lower())
    for entry in entries:
        low = entry.name.lower()
        if entry.is_symlink():
            continue
        if entry.is_dir():
            if low in SKIP_DIR_NAMES:
                continue
            for root, dirs, files in os.walk(entry):
                dirs[:] = sorted(d for d in dirs if d.lower() not in SKIP_DIR_NAMES)
                root_path = Path(root)
                for fn in sorted(files):
                    if _is_tmp_file(fn):
                        continue
                    src_file = root_path / fn
                    if src_file.is_symlink() or not src_file.is_file():
                        continue
                    rel = src_file.relative_to(src_dir)
                    sub_files.append((src_file, rel))
        elif entry.is_file():
            if _is_tmp_file(entry.name):
                continue
            rel = Path(entry.name)
            if low == "campaignssave.sav":
                idx_files.append((entry, rel))
            else:
                top_files.append((entry, rel))

    return sub_files, top_files, idx_files


def _collect_backup_files(host_dir: Path) -> list[tuple[Path, Path]]:
    """Collect existing Host\\ files for backup, excluding NolaMeta\\ and *.tmp."""
    out: list[tuple[Path, Path]] = []
    if not host_dir.is_dir():
        return out
    for entry in sorted(host_dir.iterdir(), key=lambda p: p.name.lower()):
        low = entry.name.lower()
        if entry.is_symlink():
            continue
        if entry.is_dir():
            if low == "nolameta":
                continue
            for root, dirs, files in os.walk(entry):
                dirs[:] = sorted(d for d in dirs if d.lower() != "nolameta")
                root_path = Path(root)
                for fn in sorted(files):
                    if _is_tmp_file(fn):
                        continue
                    src_file = root_path / fn
                    if src_file.is_symlink() or not src_file.is_file():
                        continue
                    out.append((src_file, src_file.relative_to(host_dir)))
        elif entry.is_file() and not _is_tmp_file(entry.name):
            out.append((entry, Path(entry.name)))
    return out


def copy_file_atomic(src: Path, dst: Path, overwrite: bool = True) -> bool:
    """Copy src to dst via temp file + os.replace() + os.utime(). Returns True if copied."""
    if dst.exists() and not overwrite:
        return False
    dst.parent.mkdir(parents=True, exist_ok=True)
    st = src.stat()
    tmp = dst.with_name(f".{dst.name}.{os.getpid()}.tmp")
    try:
        with src.open("rb") as fin, tmp.open("wb") as fout:
            while True:
                buf = fin.read(CHUNK_BYTES)
                if not buf:
                    break
                fout.write(buf)
            fout.flush()
            os.fsync(fout.fileno())
        os.replace(tmp, dst)
        os.utime(dst, ns=(st.st_atime_ns, st.st_mtime_ns))
        return True
    finally:
        if tmp.exists():
            try:
                tmp.unlink()
            except OSError:
                pass


def _unique_backup_dir(
    plat_dir: Path, coopsavedir: str, now: datetime.datetime | None = None
) -> Path:
    stamp = (now or datetime.datetime.now()).strftime("%Y%m%d_%H%M%S")
    base = plat_dir / f"{coopsavedir}_backup_{stamp}"
    if not base.exists():
        return base
    idx = 1
    while True:
        cand = plat_dir / f"{coopsavedir}_backup_{stamp}_{idx}"
        if not cand.exists():
            return cand
        idx += 1


def migrate_platform(
    plat_dir: Path,
    coopsavedir: str,
    *,
    dry_run: bool = False,
    overwrite: bool = False,
    backup: bool = False,
    now: datetime.datetime | None = None,
    log: Callable[[str], None] = print,
) -> dict[str, object]:
    """Migrate a single platform (e.g. STEAM or NULL) from SaveGames\\ to <coopsavedir>\\Host\\."""
    src_dir = plat_dir / "SaveGames"
    src_idx = src_dir / "CampaignsSave.sav"
    if not src_idx.is_file():
        raise MigrationError(f"Source CampaignsSave.sav missing: {src_idx}")

    coop_root = plat_dir / coopsavedir
    host_dir = coop_root / "Host"
    host_idx = host_dir / "CampaignsSave.sav"

    has_existing_host = host_idx.exists() or (
        host_dir.is_dir() and bool(_collect_backup_files(host_dir))
    )
    if has_existing_host and not overwrite:
        raise MigrationError(
            f"Target {host_dir} already has save files; re-run with --overwrite (and optionally --backup) to replace them"
        )

    sub_files, top_files, idx_files = _collect_source_files(src_dir)
    if not idx_files:
        raise MigrationError(f"Source CampaignsSave.sav missing: {src_idx}")

    backup_dir: Path | None = None
    backup_files: list[tuple[Path, Path]] = []
    if backup and overwrite and host_dir.is_dir():
        backup_files = _collect_backup_files(host_dir)
        if backup_files:
            backup_dir = _unique_backup_dir(plat_dir, coopsavedir, now=now)

    total_files = len(sub_files) + len(top_files) + len(idx_files)
    log(
        f"[migrate] platform={plat_dir.name} src={src_dir} dst={host_dir} files={total_files} dry_run={int(dry_run)}"
    )

    if dry_run:
        if backup_dir is not None:
            log(
                f"[dry-run] would backup {len(backup_files)} Host\\ files (excluding NolaMeta\\) -> {backup_dir}"
            )
        for _, rel in sub_files + top_files + idx_files:
            log(f"[dry-run] copy {rel}")
        return {
            "platform": plat_dir.name,
            "src": src_dir,
            "dst": host_dir,
            "backup_dir": backup_dir,
            "backup_count": len(backup_files),
            "copied": 0,
            "planned": total_files,
            "dry_run": True,
        }

    backed_up = 0
    if backup_dir is not None:
        log(
            f"[backup] copying {len(backup_files)} existing Host\\ files -> {backup_dir}"
        )
        for bsrc, brel in backup_files:
            if copy_file_atomic(bsrc, backup_dir / brel, overwrite=True):
                backed_up += 1

    (host_dir / "Data").mkdir(parents=True, exist_ok=True)
    copied = 0
    for src_file, rel in sub_files:
        if copy_file_atomic(src_file, host_dir / rel, overwrite=overwrite):
            copied += 1
    for src_file, rel in top_files:
        if copy_file_atomic(src_file, host_dir / rel, overwrite=overwrite):
            copied += 1
    for src_file, rel in idx_files:
        if copy_file_atomic(src_file, host_dir / rel, overwrite=overwrite):
            copied += 1

    log(
        f"[done] platform={plat_dir.name} copied={copied}/{total_files} backed_up={backed_up}"
    )
    return {
        "platform": plat_dir.name,
        "src": src_dir,
        "dst": host_dir,
        "backup_dir": backup_dir,
        "backup_count": backed_up,
        "copied": copied,
        "planned": total_files,
        "dry_run": False,
    }


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Copy solo Stalker 2 SaveGames into NOLA's isolated Host co-op save store."
    )
    parser.add_argument(
        "--suffix", default=None, help="Saved folder suffix (e.g. foo -> Saved_foo)"
    )
    parser.add_argument(
        "--platform",
        default="all",
        choices=["STEAM", "NULL", "all", "steam", "null"],
        help="Platform folder under Saved (default: all present with SaveGames\\CampaignsSave.sav)",
    )
    parser.add_argument(
        "--saved-dir",
        default=None,
        help="Explicit Stalker2 Saved[_suffix] directory path",
    )
    parser.add_argument(
        "--coopsavedir",
        default=None,
        help="Co-op save root folder name (default: coopsavedir= in <Saved>\\NOLA\\flags.txt or SaveGamesNOLA)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Show planned actions without modifying any files",
    )
    parser.add_argument(
        "--overwrite",
        action="store_true",
        help="Allow overwriting existing Host\\ saves",
    )
    parser.add_argument(
        "--backup",
        action="store_true",
        help="With --overwrite, back up existing Host\\ saves (excluding NolaMeta\\) outside <coopsavedir>",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Proceed even if Stalker2*.exe is currently running",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        if not args.force:
            running = find_running_stalker2_processes()
            if running:
                procs = ", ".join(sorted(set(running)))
                raise MigrationError(
                    f"Refusing to migrate while Stalker 2 is running ({procs}); close the game or pass --force"
                )

        saved_dir = resolve_saved_dir(args.saved_dir, args.suffix)
        if args.coopsavedir is not None:
            coopsavedir = args.coopsavedir.strip()
            if not valid_segment(coopsavedir):
                raise MigrationError(
                    f"Invalid --coopsavedir value: {args.coopsavedir!r}"
                )
        else:
            coopsavedir = read_coopsavedir_from_flags(saved_dir)

        platforms = discover_platforms(saved_dir, args.platform)
        for plat in platforms:
            migrate_platform(
                saved_dir / plat,
                coopsavedir,
                dry_run=args.dry_run,
                overwrite=args.overwrite,
                backup=args.backup,
            )
    except MigrationError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"ERROR: filesystem operation failed: {exc}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
