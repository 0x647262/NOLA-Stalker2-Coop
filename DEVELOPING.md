# Developing NOLA

[← Back to the overview](README.md)

For module boundaries, contributor invariants and sharp edges, read [AGENTS.md](AGENTS.md).

## Requirements

- Windows 10/11 x64 and your own copy of S.T.A.L.K.E.R. 2 on Steam (game build 26123434) for live testing or pak/GameData generation (not needed for offline unit tests).
- Visual Studio 2022 or VS 18 (2026) — any edition (Community, Professional, Enterprise, or Build Tools) with *Desktop development with C++* (MSVC x64, Windows SDK, CMake, Ninja; auto-discovered via `vswhere.exe`), plus Rust stable (`x86_64-pc-windows-msvc`, needed by RE-UE4SS `patternsleuth_bind`).
- A [RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) checkout (tested at `5e62799`), placed as sibling `../RE-UE4SS` or pointed to via `NOLA_RE_UE4SS_DIR`.
- Python 3.11+ (or [uv](https://docs.astral.sh/uv/) — **zero third-party pip packages required** for core build/test/modpack scripts). Optional: `repak` (bootstrapped automatically via `tools/repak_bootstrap.py` or `REPAK`), `sccache` / `lld-link` for fast incremental builds. No Node.js is needed: the old `re/` Node scripts were replaced by `tools/s2_re.py`, and the author-local `tools/bench/rec_setup.ps1` benchmark helper calls an external `s2dev.js` only for recording analysis.

## Environment setup

Core DLL builds (`tools/build.py`) and portable offline tests work on a fresh Windows machine without hardcoded drive letters or manual junctions. Configure paths via environment variables or CLI flags:

| Variable | Purpose |
|---|---|
| `NOLA_RE_UE4SS_DIR` | Path to your [RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) checkout (auto-detected if placed at sibling `../RE-UE4SS`; also `--re-ue4ss`). |
| `NOLA_GIT_SSH=1` | Opt out of `tools/build.py`'s default SSH→HTTPS rewrite (`url.https://github.com/.insteadOf=git@github.com:`) used so contributors without GitHub SSH keys can clone RE-UE4SS submodules. |
| `NOLA_SCCACHE`, `NOLA_SCCACHE_DIR`, `NOLA_LINKER`, `NOLA_FAST_LINK` | Optional compiler-cache / linker overrides used by `tools/build.py` (`--fast` / `--cached`). |
| `NOLA_GAMEDATA_DIR` / `S2_GAMEDATA` / `S2_ZONEKIT` | Unpacked vanilla STALKER 2 `GameData` path (resolved in that order by `tools/s2cfg.py` across all `.cfg` generators, automatically folding sibling `../DLCGameData/*/` overlays). |
| `NOLA_PAKSRC` / `S2_PAKSRC` | Optional override for `s2cfg.default_paksrc()` (defaults to `.tools/paksrc`). |
| `S2_GAME_DIR` / `S2_EXE` | STALKER 2 install root for `tools/check_exe_sigs.py`, `tools/gen_pak.py`, `tools/stage_dist.py` and `tools/refresh_gamedata.py`, and an out-of-tree copy of `Stalker2-Win64-Shipping.exe` for `tools/s2_re.py` / `tools/pe_util.py` static introspection (RVAs and VAs are both accepted). |
| `NOLA_OFFLINE_DIR` / `NOLA_OODLE_DLL` | Optional local-fixture root for the save/oracle suites (holding `s1\port\oracle`, `s1\reA`, `testsave\be_*`) and the path to an externally supplied `oo2core_9_win64.dll` (Steam STALKER 2 ships no standalone Oodle DLL — Oodle is statically compiled into `Stalker2-Win64-Shipping.exe` and called live via `src/s2m_oodle.cpp`); a suite whose `needs` placeholder stays unresolved reports `SKIP`. |
| `REPAK` | Optional `repak_cli` executable path (`tools/repak_bootstrap.py` auto-caches into `.tools/repak` if unset). |
| `NOLA_BENCH_DIR` | Optional local `nbot` benchmark/harness workspace directory. |
| `WT_MAIN` / `WT_UE4SS` | Overrides for `tools/wt.ps1` worktree helper (`WT_MAIN` defaults to the current repo root). |

*Note: Baked mod builds (`--mods-dir` / `-DNOLA_MODS_DIR`, `--mod-quests` / `-DNOLA_MOD_QUESTS`, `--game-dir` / `-DNOLA_GAME_DIR`) are CLI / CMake cache options rather than environment variables.*

Verify your local toolchain (MSVC via `vswhere`, CMake, Ninja, Rust, RE-UE4SS) before building:

```powershell
python tools/build.py --check-env
```

## Build the DLL

Use the unified `tools/build.py` CLI (replaces the deleted `cppbuild/build.bat`, `tools/ue4ss_env.bat`, `tools/nola_build_fast.bat`, `tools/nola_build_cached.bat`, `tools/ue4ss_cache_build.bat`, `tools/vc.bat`, and the old local s2fake loop driver, now `tools/s2fake/`). `tools/wt.ps1` also delegates to `python tools/build.py` and auto-discovers Visual Studio via `vswhere.exe`.

```powershell
# Standard build -> cppbuild\Output\NolaNative\Game__Shipping__Win64\NolaNative.dll
python tools/build.py

# Build and cache prebuilt RE-UE4SS static libs once (speeds up incremental builds)
python tools/build.py --cache-ue4ss <cache_dir>

# Fast Ninja + sccache + lld-link dev build (auto-forces -DNOLA_LTO=OFF with lld-link; PCH + split data stamps)
python tools/build.py --fast <cppbuild_dir> <ue4ss_build_dir>

# Cached VS build reusing prebuilt UE4SS Output libs
python tools/build.py --cached <cppbuild_dir> <cache_dir>

# Optional baked mod-integrated build (isolated in build dir so repo data/ stays clean)
python tools/build.py --mods-dir "C:\path\to\~mods" [--mod-quests [QuestA,QuestB]]
```

Useful options: `--re-ue4ss <path>`, `--cppbuild-dir <dir>`, `--build-dir <dir>`, `--target <name>` (e.g. `NolaNative`, `nola_pak`, `nola_dist`), `--release` (enables LTO without `lld-link`), `--reconfigure`, `--check-env`, and `--dry-run`. Note that `--fast` links against cached UE4SS libraries via `lld-link` without MSVC `/GL` bitcode (`-DNOLA_LTO=OFF`) for fast incremental turnaround while keeping full `/O2 /Ob3 /arch:AVX2 /Gw` codegen; shipping `nola_dist` builds keep LTO enabled.

The output is `cppbuild\Output\NolaNative\Game__Shipping__Win64\NolaNative.dll` (or `cppbuild\OutFast\NolaNative\NolaNative.dll` in `--fast` mode, staged as `main.dll` in the drop-in `Stalker2\` layout). All features ship in a single unified GPLv3 build with developer/diagnostic tools safe-off by default (`flightrec=0`, `hotreload=0`, `devinv=0`, `devwh=0`).

## Automated game-patch refresh, modpack sync & drop-in packaging

When S.T.A.L.K.E.R. 2 updates — or when players sync third-party modpacks without a C++ compiler — the Python/CMake tooling handles table generation, EXE verification, pak building, and drop-in staging:

- `tools/sync_modpack.py` — **zero-compiler modpack + quest-mod sync** for players and modders. Computes `<pak_sig>` (XXH64 over non-NOLA `~mods\**\*.pak`), generates diff-only Layer 2 overlays into `ue4ss\Mods\NolaNative\pack_data\<pak_sig>\` via `refresh_gamedata.py --overlay-out ... --diff-only`, and emits, updates, or deletes the optional delta companion `~mods\zzzzzz_Nola_zMod_P.pak` when quest or faction deltas exist. The vanilla `zzzzzz_Nola_P.pak` is never overwritten. See [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md).
- `tools/refresh_gamedata.py` — bootstraps `repak` via `cargo`, unpacks `GameData/**/*.cfg.bin` from `<STALKER2_DIR>\Stalker2\Content\Paks\pakchunk*.pak`, decodes `.cfg.bin` → plain `.cfg` via `tools/bin2cfg.py`, and runs the `.cfg`-driven `tools/gen_*.py` scripts + `gen_x0_data.py --rc`. Pass `--mods-dir <~mods>` with either `--overlay-out <dir> --diff-only` (runtime Layer 2 overlay) or `--out-data <dir>` (baked build) to merge third-party `.pak`s via `tools/mod_overlay.py` without mutating tracked `data/`.
- `tools/check_exe_sigs.py` — statically scans all 6 `UE4SS_Signatures\*.lua` AOB patterns against `Stalker2-Win64-Shipping.exe` before launch.
- `tools/gen_pak.py` — regenerates `zzzzzz_Nola_P.pak` (combining `paksrc\static\` and generated `QuestNodePrototypes\zzzzzz_S2*` `.cfg` files) and packs it with `repak pack --version V3 --compression Zlib`. Brand-new modded quests are skipped by default (`--mod-quests=off`), or included via `--mod-quests`, `--mod-quests-file`, or `--mod-data-dir` (discovering `mod_data\*\mod_quests.txt`).
- `tools/stage_dist.py` — stages the drop-in `Stalker2\` tree (`dwmapi.dll`, `ue4ss\`, `NolaNative\dlls\main.dll`, `assets\nola_title.png`, `~mods\zzzzzz_Nola_P.pak`) and builds a ready-to-extract `.zip`. Pass `--data <dir>` when verifying a modded build.
- `tools/s2cfg.py`, `tools/gen_pak.py`, `tools/mod_overlay.py` — every `.cfg` reader keeps vanilla block nesting (`struct.begin`/`struct.end`, `{bpatch}`/`{bskipref}`/`{refkey}`/`{refurl}`, `removenode`, `[*]`) and prints `WARN <tool>: <path>:<line>: ...` to stderr for a glued or stray `struct.end` or an unclosed block at EOF, so a malformed mod `.cfg` is reported instead of silently mis-merged.

To build a custom baked mod-integrated DLL and pak with CMake (kept isolated in `${CMAKE_BINARY_DIR}/mod_data/` so repo `data/` stays clean):

```powershell
python tools/build.py --mods-dir "C:\path\to\~mods"
# or raw CMake:
cmake -DNOLA_MODS_DIR="C:/path/to/~mods" -DNOLA_MOD_QUESTS=QuestA,QuestB ...
cmake --build <build_dir> --target nola_refresh_data NolaNative nola_pak nola_dist
```

All players (host and clients) must have matching mods and overlays; NOLA's `#HM` / `#MH` handshake verifies parity across `~mods`, `ue4ss\Mods\` (including `pack_data\` and `mod_data\`), and `ue4ss\mods.txt`.

The DLL embeds 44 runtime tables in `data/` via `src/s2x_data.rc` (including `s2u_vendor.tsv` and `s2u_b164.tsv`). Four tables are built from cooked `.uasset` / animation exports rather than `.cfg` files and stay pinned across patches unless regenerated from asset exports: `data/s2u_actions.tsv`, `src/s2m_wsh_tab.inc`, `src/s2m_wrl_tab.inc`, and `src/s2m_bodies_tab.inc`.

How runtime tables are embedded and refreshed for a new game patch is in [docs/RELEASE.md](docs/RELEASE.md) and [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md).

## Formatting and lint gates

CI runs the Python gates first: `uv run --no-project --with ruff==0.17.7 ruff check --isolated tools tests` (stock Ruff defaults) and `uv run --no-project --with ruff==0.17.7 ruff format --isolated --check tools tests`. A separate `cpp-format` job pinned to `clang-format==23.1.5` runs `uv run --no-project --with clang-format==23.1.5 clang-format --dry-run --Werror --style=file` over every tracked `src/` and `tests/` C++ file. `.clang-format-ignore` covers only the 9 generated table fragments — `src/s2x_buildchk_tab.inc`, `src/s2x_fr_tab.inc`, `src/s2x_order.inc`, `src/s2m_text_tab.inc`, `src/s2m_bodies_pose.inc`, `src/s2m_bodies_tab.inc`, `src/s2m_wsh_tab.inc`, `src/s2m_wrl_tab.inc`, `src/s2m_census_inv.inc` — plus the build/test output trees; every tracked `.inc` file is generated, so nothing hand-written escapes the style check. Bulk formatting commits are listed in `.git-blame-ignore-revs`.

For a quick local clang-tidy pass over what you changed, run `uv run --no-project --with clang-tidy==22.1.8 python -I tools/run_clang_tidy.py --ci-offline --changed --jobs 8` (CI uses the same tool with the pull request base: `--changed origin/<base>`; `--all` checks every translation unit).

## Run the tests & diagnostics checks

```powershell
# 1. CI data, localization & logfmt integrity checks (< 2 s, no game install needed)
uv run --no-project python -I tools\check_ci_data.py
uv run --no-project python -I tools\log_audit.py --self-test
uv run --no-project python -I tests\text\check.py

# 2. All 44 clean portable offline C++/Python test suites (no game install or CMake build dir needed)
# NOTE: tests/run_tests.py requires --only <comma-separated-list> (no positional suite names; world suite is `m5`)
uv run --no-project python -I tests\run_tests.py --only strip_unit,steam,savefile_unit,wsplice_unit,net,net_udp_core,x0,modbus,lock,damage,items,lootsp,istate,quest,gather,save,bodies,m5,menu,m11,pop,travel,ui,pid,lshold,loadscreen,title,pcompass,text,nat,flight,census,fuzz,nbot,buildchk_self,hot,orphans,worn,lockbehind,mod_overlay,mod_patch,log,eos,wshot

# 3. Full runner across suites in tests/suites.tsv (missing local `needs` auto-SKIP; optional trailing skips report PARTIAL)
powershell -File tools\run_tests.ps1 --all --jobs 4

# 4. Standalone / PolyHook2 / fixture targets (when invoked directly outside `--all`)
#    steam_glue / net_glue need a build output that contains _deps\polyhook2-src; point NOLA_BUILD_DIR at it if
#    it is not {repo}\cppbuild\Output (for example $env:NOLA_BUILD_DIR = "<cppbuild-dir>\Output")
uv run --no-project python -I tests\test_build.py --build steam_glue net_glue
# A suite whose run log hides its compile error: build just that target (no --no-run; that belongs to --run NAME)
uv run --no-project python -I tests\test_build.py --build <suite>/build_test
uv run --no-project python -I tests\run_tests.py --only steam_glue,net_glue
uv run --no-project python -I tests\net\udp_test.py <udp-out-dir> --only-glue --glue-exe <glue_test.exe built by net_glue> --port 28000
uv run --no-project python -I tests\test_build.py --run wpkg -- <path-to-host-save.sav>
uv run --no-project python -I tests\test_build.py --asan-fuzz
uv run --no-project python -I tests\test_build.py --fuzz-build msvc|clang

# 5. Audit multi-peer NOLA session logs (`nola.log` / `UE4SS.log`), correlate peer IDs, or lint logfmt syntax
uv run --no-project python -I tools\log_audit.py path\to\host\nola.log path\to\client\nola.log
uv run --no-project python -I tools\log_audit.py --match-peers path\to\host\nola.log path\to\client\nola.log
uv run --no-project python -I tools\log_audit.py --lint path\to\nola.log

# 6. Verify modified .expect / _spec.txt baselines have zero non-LOG behavioral diffs
uv run --no-project python -I tools\verify_expect_diff.py
```

The test runner (`tests/run_tests.py`) builds C++ test binaries from one declarative Ninja graph in `tests/.build/`, written by the Python-only `tests/test_build.py` (`vswhere` MSVC discovery with `vcvars64.bat` captured into the build environment), so no Visual Studio paths are hard-coded and `tests/` contains no `.bat`/`.cmd` build scripts. `tests/suites.tsv` spans 3 tiers across **57** rows (**56** non-`full` + `strip_full`): **44** clean portable offline suites (including `lootsp`, `gather`, `steam`, `net`, `net_udp_core`, `strip_unit`, `savefile_unit`, `wsplice_unit`, `lock` runtime checks, `save` with `vault_timeline` + `test_migrate_save`, `buildchk_self` with `test_pe_re`, `hot`, `orphans`, `wshot`, `modbus`, `nat`, `mod_patch`, `log`, `eos`, and `lockbehind`, plus `bodies` and `quest`, which report `PARTIAL` when optional PolyHook2/`S2_GD` trailing steps exit `77`), **3** post-CMake suites (`steam_glue`, `net_glue`, `natlayer`) requiring a configured build directory (`polyhook2`/`Unreal.lib`, with `steam_glue`/`net_glue` building into their own targets), and **10** local-fixture/exe suites (`buildchk`, `strip`, `strip_full`, `strip_be`, `savefile`, `savefile_be`, `wsplice`, `wsplice_be`, `wpkg`, `paknodes`) that auto-`SKIP` offline (`paknodes` needs only `{repo}\.tools\paksrc`, no Steam game-install junction). CI runs `tools/check_ci_data.py` and `tools/run_tests.ps1 --all` on every pull request.

## Paks and the drop-in release package

- `paksrc\static\` tracks the 5 small NOLA-authored `.cfg` prototypes (`NolaPuppet`, `NolaDowned`, `NolaAvatar` incl. `Nola_NpcCopy`/`Nola_LootBody`, `NolaPuppetThreat`, `RelationPrototypes` seed). `Nola_NpcCopy`/`NolaCopy` relations live in the 6-`z` files, never in retired 7-`z` shards.
- `tools\gen_pak.py` generates the single `zzzzzz_Nola_P.pak` from decoded game `.cfg` files + `paksrc\static\` using `repak` (`V3` + `Zlib` — never `Oodle`, which needs a proprietary encoder DLL and breaks built-in `nola_zlib.h` reading; one merged `.cfg` per node family, `--split-files` fallback), stamps `Stalker2/Content/NOLA/pak_meta.txt` (`pak_schema`, `node_count`, `static_sha16`) for the DLL's startup staleness check, and verifies node counts via `tools\check_pak_nodes.py`.
- `tools\stage_dist.py` assembles the drop-in `Stalker2\` directory and `.zip` ready to extract onto any S.T.A.L.K.E.R. 2 install root.

## Install a dev build

Extract the staged `Stalker2\` folder onto your game root, or copy `NolaNative.dll` directly to `Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\dlls\main.dll`. In-process hot reload is opt-in; see [Manual hot reload](#manual-hot-reload) below.

For live debugging, [Game Crawler](https://github.com/Joaovitor404silva/Game-Crawler) (an in-process debugger with an MCP server) and its [Anomaly Scanner](https://github.com/Joaovitor404silva/Anomaly-Scanner) plugin work with NOLA.

### Manual hot reload

With `hotreload=1` in `%LOCALAPPDATA%\Stalker2\Saved\NOLA\flags.txt`, the in-process stub (`src/s2x_hot.cpp`) polls `%LOCALAPPDATA%\Stalker2\Saved\NOLA\hot\` every 500 ms. To reload a new build:

1. Copy the new DLL to `hot\next.dll`.
2. Write a new non-empty token to `hot\go` (for example, a counter or timestamp). The stub reloads only when the token differs from the previous one; writing the same token again does nothing.

The stub copies `next.dll` to a per-generation file and loads it. The reload boundary is:

- `hotreload=1` reloads `main.dll` and the TSV overlays live.
- Any change under `~mods\` (`*.pak`, `*.utoc`, `*.ucas`) requires a full game restart.

### Live-test shortcuts

- **UE4SS console quick-check:** `XApplyEffectOnPlayer <EffectSID>` applies a status effect to the local player, and `XCreateItemInInventoryByID <SID> 0 <Count> 1` adds an item to the inventory. Use them to confirm an effect or item before a full flow test.
- **Mid-session client disconnect checklist:** before a client quits mid-session, confirm `vault.upload ok=1` and `modsub.capture ok=1` in the client's NOLA log, then press `F5` on the host.

## Reverse engineering

The repo has no decompile and no game symbols. Build them from your own copy of the game:

1. Copy `Stalker2\Binaries\Win64\Stalker2-Win64-Shipping.exe` somewhere else. Never work on the Steam file.
2. Quick static inspection needs no Ghidra: `uv run tools/s2_re.py` (PEP 723, installs `capstone` on first run) exposes `pdata`, `disasm`, `pro` (unique prologue AOB for `data/hooks.tsv`), `ufunc`, `rtti`, `xref`, `writes`, `strings`, `qwords`, `aob`, `port-hooks` (migrate every `hooks.tsv`/`buildchk.tsv` pattern to a new game build) and `export-names`. Point `--exe` at your copy or set `S2_EXE`; RVAs and VAs are both accepted. `tools/pe_util.py` is the stdlib-only PE32+ reader behind it and behind `tools/gen_buildchk.py` / `tools/check_exe_sigs.py`.
3. For native C pseudocode, import the copy into Ghidra 12.2+ (**JDK 25+**, about 32 GB RAM) headless with `tools\re\ghidra_scripts\FastOpts.java` as a pre-script. Analysis takes hours.
4. Apply engine types from a live reflection dump with `ApplySdk.java`.
5. `uv run tools/s2_re.py export-names --out names.tsv` converts `data/hooks.tsv` into the `rva<TAB>kind<TAB>name<TAB>source` TSV; apply it with `tools\re\ghidra_scripts\apply_names.ps1 -ProjectDir <project> -NamesTsv names.tsv` (Ghidra is auto-discovered from `-GhidraHome`, `$env:GHIDRA_HOME`, or `~/Documents/ghidra_*`). Keep `names.tsv` local.
6. `DecompDump.java` dumps the decompile; index it with `uv run tools/s2_re.py index-decomp --root <dumpdir> --names names.tsv`, and emit debugger symbols with `export-symbols --names names.tsv --exe <copy> --out-dir <dir>` (`s2dev.x64dbg.txt` + `s2dev.map`). Keep all of it local.

Use what you learn to write your own code. Don't commit decompiler output (see [CONTRIBUTING.md](CONTRIBUTING.md)).

## Design notes

- [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md): player and mod-author guide to zero-rebuild 5-layer overlays (`pack_data\`, `mod_data\`, in-pak `NOLA/`), `sync_modpack.py`, ZoneKit `UModWorldSubsystem` isolation, and peer parity.
- [docs/RELEASE.md](docs/RELEASE.md): what a release contains, how runtime tables are embedded, and how to regenerate tables for a new game patch.
- [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md): static table architecture, `.cfg` vs `.uasset` sources, and runtime UE reflection boundaries.
- [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md): `x0` UE5 reflection playbook, dynamic `UClass`/`UFunction` scanning, GC/SEH rules, and MSVC `vcvars64` build/test workflows.
- [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md): multiplayer synchronization architecture across subsystems.
- [docs/SAVE_FORMAT.md](docs/SAVE_FORMAT.md): `.sav` layout, what NOLA parses, the player-field coverage table, `tools/savediff.py` and the real-save corpus suite.
- [docs/STEAM_DESIGN.md](docs/STEAM_DESIGN.md): how the Steam P2P connection and loopback shim work.
- [docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md): Epic Online Services (EOS) cross-store P2P, 6-char Join Code lobby routing, and GameThread pump architecture.
- [docs/WORLD_PARTITION_STREAMING_SOURCE.md](docs/WORLD_PARTITION_STREAMING_SOURCE.md): distant-player World Partition streaming design and client-side LOS mitigation (`ndlos`).

---

[← Back to the overview](README.md)
