# RELEASE IS SELF-CONTAINED

NOLA ships as a single unified GPLv3 build in a drop-in `Stalker2\` zip (`dwmapi.dll`, `ue4ss\`, `NolaNative\dlls\main.dll`, `assets\nola_title.png`, and `Content\Paks\~mods\zzzzzz_Nola_P.pak`). Extract directly onto the S.T.A.L.K.E.R. 2 install root — no installer script and no files outside the game folder. Runtime state and optional `flags.txt` overrides live per Windows user at `%LOCALAPPDATA%\Stalker2\Saved\NOLA\` (overridable via `S2_BRIDGE`; legacy `C:\nola_bridge\` files are migrated once on first launch).

Every table the DLL reads at runtime must be embedded inside `main.dll` as RCDATA (`src/s2x_data.rc`) so a fresh install with an empty NOLA state folder works out of the box.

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
3. Run `uv run --no-project python -I tools/gen_x0_data.py --rc` to validate `data/nola_runtime.tsv` and regenerate `src/s2x_data.rc`.
4. Read it with `x0::data`, `x0::data_tsv`, or `x0::table` (optional loose override in `%LOCALAPPDATA%\Stalker2\Saved\NOLA\s2x_data\`, falling back to the embedded RCDATA copy).
5. Rebuild and run `tests\x0` (`test_x0.exe`).

## Developer & diagnostic features (unified GPLv3 build)

There is no separate `S2X_RELEASE` lockout build. All developer and diagnostic tools (`flightrec`, `hotreload`, `devinv`, `devwh`, `devstate`, `s2x_data\` loose overrides, console commands) are compiled into the single DLL and **safe-off by default** in `data/flags.tsv`.

## Regenerating tables & pak for a new game patch

1. Run `uv run --no-project python -I tools/refresh_gamedata.py` (or the CMake `nola_refresh_data` target):
   - Bootstraps `repak.exe` via `cargo` if not cached.
   - Unpacks `GameData/**/*.cfg.bin` from `<STALKER2_DIR>\Stalker2\Content\Paks\pakchunk*.pak`.
   - Decodes `.cfg.bin` → plain `.cfg` via `tools/bin2cfg.py`.
   - Runs all `.cfg`-driven `tools/gen_*.py` generators + `tools/gen_x0_data.py --rc`.
2. Run `uv run --no-project python -I tools/check_exe_sigs.py` (CMake `nola_check_exe` target) to statically verify all 6 `UE4SS_Signatures/*.lua` AOB patterns against the updated `Stalker2-Win64-Shipping.exe`.
3. Run `uv run --no-project python -I tools/gen_pak.py` (CMake `nola_pak` target) to regenerate `zzzzzz_Nola_P.pak` from decoded `.cfg`s + `paksrc/static/` and verify with `modwork/s2coop/tools/check_pak_nodes.py`.
4. Build `NolaNative` (+ `UE4SS` + `proxy`) and run `uv run --no-project python -I tools/stage_dist.py` (CMake `nola_dist` target) to emit the drop-in `Stalker2\` folder and `.zip`.

## Building a mod-integrated package (`-DNOLA_MODS_DIR`)

To integrate a user's `~mods` folder (e.g. item/weapon/stash/balance overhauls) without modifying tracked `data/`:

- Configure CMake with `-DNOLA_MODS_DIR="<path-to-~mods>"` (and optional `-DNOLA_MOD_QUESTS=off|<QuestSID1,QuestSID2>`).
- `tools/mod_overlay.py` unpacks non-NOLA `.pak`s in UE5 `_P` precedence order, overlays `{bpatch}`/`{bskipref}`/`{refkey}`/`removenode`/`[*]` patches onto a build-dir merged `GameData`, and writes regenerated tables, `s2n_vend.inc`, `s2x_data.rc`, and `mod_build_manifest.txt` into `${CMAKE_BINARY_DIR}/mod_data/`.
- `NolaNative` compiles with `-DNOLA_VEND_INC` and the staged `s2x_data.rc`, and `stage_dist.py --data "${CMAKE_BINARY_DIR}/mod_data"` verifies all 36 embedded tables against the modded outputs and copies `mod_build_manifest.txt` alongside `SHA256SUMS.txt`.

- **`.uasset`-only tables (4):** `data/s2u_actions.tsv`, `src/s2m_wsh_tab.inc`, `src/s2m_wrl_tab.inc`, and `src/s2m_bodies_tab.inc` are derived from cooked `.uasset` / animation exports rather than `.cfg` dumps and remain pinned unless regenerated from asset exports.

See [DATA_DESIGN.md](DATA_DESIGN.md) for the full table inventory and data architecture.
