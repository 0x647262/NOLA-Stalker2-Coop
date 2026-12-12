# RELEASE IS SELF-CONTAINED

NOLA ships as a single unified GPLv3 build in a drop-in `Stalker2\` zip (`dwmapi.dll`, `ue4ss\`, `NolaNative\dlls\main.dll`, `assets\nola_title.png`, and `Content\Paks\~mods\zzzzzz_Nola_P.pak`). Extract directly onto the S.T.A.L.K.E.R. 2 install root — no installer script and no files outside the game folder. Runtime state and optional `flags.txt` overrides live per Windows user at `%LOCALAPPDATA%\Stalker2\Saved\NOLA\` (overridable via `S2_BRIDGE`; legacy `C:\nola_bridge\` files are migrated once on first launch).

Every table the DLL reads at runtime (39 class-`a` tables, including `s2u_vendor.tsv`, `s2u_b164.tsv`, and `flags.tsv`) must be embedded inside `main.dll` as RCDATA (`src/s2x_data.rc`) so a fresh install with an empty NOLA state folder works out of the box. At runtime, `x0::data()` overlays optional Layer 1 (`s2x_data\`), Layer 2 (`pack_data\<pak_sig>\`), and Layer 3 (`mod_data\<ModName>\`) tables on top of these embedded vanilla tables — see [MOD_SUPPORT.md](MOD_SUPPORT.md).

## The manifest: `data/nola_runtime.tsv`

One row for every file the DLL reads or writes:

| column | meaning |
|---|---|
| kind | `file` |
| name | file name (`*` allowed for generated names) |
| class | `a` table embedded in the DLL, `b` runtime state/config written or read from the NOLA data dir, `c` optional developer override/diagnostic file |
| where | reader (file and function) |
| rows | always empty |
| marker | optional note/marker |
| note | what breaks without it |

## Adding a runtime-read table

1. Put the file in `data/`.
2. Add a `file <name> a <reader>` row to `data/nola_runtime.tsv`.
3. Run `uv run --no-project python -I tools/gen_x0_data.py --rc` to validate `data/nola_runtime.tsv` and regenerate `src/s2x_data.rc`, and verify `schema_for()` in `src/s2x_overlay_logic.h`.
4. Read it with `x0::data`, `x0::data_tsv`, or `x0::table` (supports 5-layer runtime overlays and embedded RCDATA fallback).
5. Rebuild (`python tools/build.py` or `python tools/build.py --fast <cppbuild_dir> <ue4ss_build_dir>`) and run `uv run --no-project python -I tools/check_ci_data.py` + `tests\x0` (`test_x0.exe`).

## Developer & diagnostic features (unified GPLv3 build)

There is no separate `S2X_RELEASE` lockout build. All developer and diagnostic tools (`flightrec`, `hotreload`, `devinv`, `devwh`, `devstate`, `s2x_data\` loose overrides, console commands) are compiled into the single DLL and **safe-off by default** in `data/flags.tsv` (while runtime performance helpers like `logasync=1` stay enabled cleanly). Shipping `nola_dist` builds enable LTO; `--fast` dev builds auto-disable LTO when linking via `lld-link`.

## Regenerating tables & pak for a new game patch

1. Run `uv run --no-project python -I tools/refresh_gamedata.py` (or the CMake `nola_refresh_data` target):
   - Bootstraps `repak.exe` via `cargo` if not cached.
   - Unpacks `GameData/**/*.cfg.bin` from `<STALKER2_DIR>\Stalker2\Content\Paks\pakchunk*.pak`.
   - Decodes `.cfg.bin` → plain `.cfg` via `tools/bin2cfg.py`.
   - Runs all `.cfg`-driven `tools/gen_*.py` generators + `tools/gen_x0_data.py --rc`.
2. Run `uv run --no-project python -I tools/check_exe_sigs.py` (CMake `nola_check_exe` target) to statically verify all 6 `UE4SS_Signatures/*.lua` AOB patterns against the updated `Stalker2-Win64-Shipping.exe`.
3. Run `uv run --no-project python -I tools/gen_pak.py` (CMake `nola_pak` target) to regenerate `zzzzzz_Nola_P.pak` from decoded `.cfg`s + `paksrc/static/` using `repak pack --version V3 --compression Zlib` (never `--compression Oodle`: Oodle packing needs an external proprietary encoder DLL absent on clean/CI boxes, and NOLA's in-DLL pak reader in `src/s2x_io.cpp` decodes `Zlib` via built-in `nola_zlib.h` with zero Oodle init-order dependency) and verify with `tools/check_pak_nodes.py`.
4. Build `NolaNative` (+ `UE4SS` + `proxy`) via `python tools/build.py` and run `uv run --no-project python -I tools/stage_dist.py` (CMake `nola_dist` target) to emit the drop-in `Stalker2\` folder and `.zip`.

## Modpacks: zero-rebuild overlays vs. baked builds (`-DNOLA_MODS_DIR`)

- **Recommended (zero compiler):** Players and modpack maintainers run `python tools/sync_modpack.py` to generate a diff-only Layer 2 overlay in `ue4ss\Mods\NolaNative\pack_data\<pak_sig>\`, and to emit, update, or delete the optional delta companion `~mods\zzzzzz_Nola_zMod_P.pak` when quest or faction deltas exist (for example `QuestNodePrototypes` overrides or `mod_data\<ModName>\mod_quests.txt`). The stock `zzzzzz_Nola_P.pak` is never overwritten, and the stock `main.dll` stays untouched. See [MOD_SUPPORT.md](MOD_SUPPORT.md).
- **Optional baked CMake build (`-DNOLA_MODS_DIR`):** To bake a modpack's tables directly into a custom `main.dll` and `zzzzzz_Nola_P.pak` without modifying tracked `data/`:
  - Run `python tools/build.py --mods-dir "<path-to-~mods>"` (or configure CMake with `-DNOLA_MODS_DIR="<path-to-~mods>"` and optional `-DNOLA_MOD_QUESTS=off|<QuestSID1,QuestSID2>`).
  - `tools/mod_overlay.py` unpacks non-NOLA `.pak`s in UE5 `_P` precedence order, overlays `{bpatch}`/`{bskipref}`/`{refkey}`/`removenode`/`[*]` patches onto a build-dir merged `GameData`, and writes regenerated runtime tables (including `s2u_vendor.tsv` and `s2u_b164.tsv`), `s2x_data.rc`, and `mod_build_manifest.txt` into `${CMAKE_BINARY_DIR}/mod_data/`.
  - `stage_dist.py --data "${CMAKE_BINARY_DIR}/mod_data"` verifies all 39 embedded tables against the modded outputs and copies `mod_build_manifest.txt` alongside `SHA256SUMS.txt`.

- **`.uasset`-only tables (4):** `data/s2u_actions.tsv`, `src/s2m_wsh_tab.inc`, `src/s2m_wrl_tab.inc`, and `src/s2m_bodies_tab.inc` are derived from cooked `.uasset` / animation exports rather than `.cfg` dumps and remain pinned unless regenerated from asset exports.

See [DATA_DESIGN.md](DATA_DESIGN.md) for the full table inventory and [MOD_SUPPORT.md](MOD_SUPPORT.md) for the 5-layer runtime overlay architecture.

## PDB archive, symbolization and support bundles

- `stage_dist.py` copies `NolaNative.pdb` beside the staged DLL into `--pdb-archive` (default `<out>\symbols`), never into `Stalker2\`. Its `manifest.txt` records `dll_sha256`, `pdb_sha256`, `rsds_guid`, `rsds_age`, `pdb_file` and `self_build_id`, the XXH64 of the staged `main.dll` that the running mod reports. Keys already in the file are kept; keys this run sets are updated. A cross-drive archive path is reported as an absolute path instead of failing.
- Map a log address to a symbol: `python -I tools/symbolize.py --symbols-dir <archive> --dll NolaNative.dll --log nola.log`. `llvm-symbolizer` (`NOLA_LLVM`, PATH or a VS LLVM install) reads the PE image, so it needs the `NolaNative.dll` whose RSDS matches the PDB. Without one, Windows `dbghelp.dll` loads the PDB directly; under `--backend auto` an llvm failure also falls back to dbghelp.
- Collect a redacted support bundle: `python -I tools/bundle_support.py --out nola_support.zip`. It includes `UE4SS.log`, `nola*.log`, `*.frd` flight dumps, `nola_bread.bin`/`.ring` and the flag and manifest files. `--include-saves` adds save metadata only (size, mtime, SHA-256, redacted name), never save bodies. Every bundle ends with `sha256.txt` listing the SHA-256 and size of each member.
