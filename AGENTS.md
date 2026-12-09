# NOLA Co-op — Agent & Contributor Guide

NOLA (*No One Left Alone*) is a native RE-UE4SS C++ co-op mod (`main.dll`) for **S.T.A.L.K.E.R. 2: Heart of Chornobyl** (host-authoritative world, up to 5 players, per-player characters).

## Repository Architecture Map

| Path | Responsibility |
|---|---|
| `src/nola_*.h` | Header-only micro-foundations shared across modules (`nola_diag.h`, `nola_loglevel.h`, `nola_perf.h`, `nola_seh.h` POD-only SEH helpers, `nola_utf.h`, `nola_time.h`, `nola_math.h`, `nola_hash.h`, `nola_watchdog.h`, `nola_strmap.h` heterogeneous `nola::StrMap`/`StrSet`/`WStrMap`/`WStrSet`, `nola_parse.h` non-throwing `<charconv>` `parse_i64`/`parse_i32`/`parse_f64`) plus cross-TU `src/*_api.h` headers (`*_api.h` / `*_logic.h` must remain free of `<Unreal/...>` and `bchk::table()`). |
| `src/s2n_*` | Native EXE hooks, direct memory readers/writers, A-Life NPC mirroring (`s2n_nat.cpp`), aggro-target hook data (`s2n_ag.cpp`), save/join package pipeline (`s2n_join.cpp`, `s2n_save.cpp`), AI/gait/look/weapon/b164 helpers (`s2n_ai.cpp`, `s2n_wpn.inc`, `s2n_b164.inc`). (`s2u_vendor.tsv` and `s2u_b164.tsv` are loaded as runtime TSV tables rather than compiled `.inc` arrays.) |
| `src/s2x_*` | Core runtime & UE4SS glue: safe UObject/reflection wrapper & `perfcvar` / `Stalker2PerfFix` coexistence (`s2x_ref.cpp`, `s2x_ue.cpp`), canonical flags (`s2x_flags.cpp`), tick/hook scheduler (`s2x_sched.cpp`), bridge/4-layer TSV overlay engine & SAL `_Printf_format_string_` + `/w14477`-checked `x0::logf`/`log_everyf` logging (`s2x_io.cpp`, `s2x_overlay_logic.h`, `s2x_bridge.cpp`), ZoneKit `UModWorldSubsystem` Vault V1 isolation (`s2x_modsub.cpp`), native inventory state (`s2x_istate*.cpp`), UI (`s2x_ui*.cpp`), hot-reload detours (`s2x_hot.cpp`), EXE build-signature verifier (`s2x_buildchk.cpp`, `s2x_buildchk_tab.inc`), embedded RCDATA manifest (`s2x_data.rc`, 37 resources). |
| `src/s2m_*` | Feature modules (split into focused TUs): items/loot/artifacts (`s2m_items*`), host inventory vault & shared stash (`s2m_vault.cpp`), doors/destructibles/anomalies/breakables (`s2m_world*`), player puppets/poses (`s2m_bodies*`), Wwise detector/guitar audio sync (`s2m_audio.cpp`), A-Life null-pointer crash guards (`s2m_alifenull.cpp`), combat/ballistics/revive (`s2m_damage.cpp`), population/traders/A-Life keep (`s2m_pop*`), quest/branch/objective sync (`s2m_quest.cpp`, `s2m_quest_x0.cpp`, `s2m_qbranch.cpp`, `s2m_qobj.cpp`), story/vendor/dialog locks (`s2m_lock.cpp`, `s2m_lockbehind.cpp`), save orchestration & splice/strip (`s2m_save*`, `s2m_csave.cpp`, `s2m_wpkg.cpp`, `s2m_wsplice.cpp`, `s2m_strip.cpp`), session/weather/emission/mod parity (`s2m_session*`), localization (`s2m_text.*`), travel/cinematics (`s2m_travel*`), weapon shots & throwables (`s2m_wshot.cpp`, `s2m_throw.cpp`), compass markers (`s2m_pcompass.cpp`), solo/role guards (`s2m_solo.cpp`), menu/loadscreen/console (`s2m_menu.cpp`, `s2m_loadscreen.cpp`, `s2m_lshold.cpp`, `s2m_console.cpp`). |
| `src/s2r_*` | Transport layer: UDP relay & fragmentation (`MTU_SAFE=1150`, `s2r_net.cpp`, `s2r_x0.cpp`, `s2r_budget_logic.h`) and Steam SDR shim (`s2r_steam*.cpp`, tuned `SendRateMax` 4 MB/s & `SendBufferSize` 2 MB). |
| `data/` | 37 embedded RCDATA TSV/TXT tables compiled into `main.dll` via `src/s2x_data.rc` (including unified `flags.tsv`, `s2u_vendor.tsv`, `s2u_b164.tsv`, `mc_tags.tsv`, `nola_runtime.tsv`), plus `buildchk.tsv`, `hooks.tsv` (94 hook/patch manifest rows), and 17-language localization (`nola_texts.tsv`, 91 string IDs). |
| `tools/` | Unified build CLI (`build.py`), zero-compiler modpack sync (`sync_modpack.py`), shared `.cfg` parser (`s2cfg.py`), `.cfg` table generators (`gen_*.py`), RC/buildchk/text/order generators (`gen_x0_data.py`, `gen_buildchk.py`, `gen_texts.py`, `gen_x0_order.py`), CI & logfmt validators (`check_ci_data.py`, `log_audit.py`, `verify_expect_diff.py`), staging/pak tools (`gen_pak.py`, `stage_dist.py`, `refresh_gamedata.py`, `mod_overlay.py`), worktree helper (`wt.ps1`), and offline test runner (`run_tests.ps1`). |
| `tests/` | Offline C++ and Python test suites driven by `tests/suites.tsv` and compared against `tests/baseline.tsv`, using portable `tests/_vsenv.cmd` (`vswhere` discovery) and `tests/_cl_test.cmd` (shared `/utf-8 /std:c++latest` compile/run helper for single-TU `.bat` wrappers). |
| `cppbuild/` | CMake/Ninja build configuration (`CMakeLists.txt`) invoked via `python tools/build.py`. |
| `modwork/` | Pak verification (`check_pak_nodes.py`) and offline simulation/dev tools (legacy dead Lua/shims removed). |
| `re/` | Ghidra scripts and local symbol-name indexers (never commit game files, `.cfg` dumps, or decompiler output). |

## Critical Invariants & Sharp Edges

### Data, Flags, Tags, Hooks & Logging
1. **Single canonical `data/flags.tsv` & `flags.txt` syntax**: All flags live in one strictly ASCII-sorted 7-column TSV (`key, type, default, role_host, role_client, scope, hc` — 1,068 rows, validated by `tools/check_ci_data.py`), where `hc=1` directly drives `FlagEnt::hc` (host-controlled flag propagation via `Session::outHc()` / `cleanHcVal()` in `src/s2m_session.cpp`, preserving `,` and `:`). Runtime overrides live at `%LOCALAPPDATA%\Stalker2\Saved\NOLA\flags.txt` (overridable via `S2_BRIDGE`). Both `flags.txt` and `nola config set` accept only `[A-Za-z0-9._-,:]` (no `/`, `;`, or spaces — important for comma-separated string flags like `vaultmodsub_deny` and `reviveextra`). Empty `role_host`/`role_client` cells inherit `default`.
2. **Wire `#TAG` registration & hub routing**: Every new `#TAG` message sent over the relay **must** be registered in `data/mc_tags.tsv` (380 EAV rows: module, sender direction, scope, hub-relay flag, and rule). Use `x0::own_tag` + `PARTV(tag, raw, v)` for symmetric peer broadcasts (`srelay=1`); `x0::own_tag_hub` is strictly for Host-only per-view unicast (`srelay=0`).
3. **Native EXE RVA & hook registration**: Every new or updated `Stalker2-Win64-Shipping.exe` RVA hook or memory-pattern anchor **must** be registered in `data/hooks.tsv` (94 manifest rows), regenerated into `data/buildchk.tsv` + `src/s2x_buildchk_tab.inc` via `tools/gen_buildchk.py` (never hand-edit generated files), and reflected in `tests/buildchk/run.py` (`g["manifest"] == 94`). Detour function prologues only (never mid-function 5-byte `CALL` sites) and verify PE timestamp / byte prologues before detouring.
4. **Embedded table manifest & 4-layer overlays**: `data/nola_runtime.tsv` has **37 class-`a`** embedded tables matching `src/s2x_data.rc` 1-to-1 (enforced by `tools/check_ci_data.py` → `gen_x0_data.py --check`). Adding or removing an embedded table requires updating `data/nola_runtime.tsv`, regenerating `src/s2x_data.rc` via `uv run --no-project python -I tools/gen_x0_data.py --rc`, and checking `schema_for()` in `src/s2x_overlay_logic.h` so Layer 2/3 runtime overlays merge it with the right mode (`d1_eav`, `keyed_tsv`, `line_set`, `append_indexed`, or `full_replace`; `flags.tsv`, `mc_tags.tsv`, and `nola_runtime.tsv` stay deny-listed). Read tables through `x0::table`, `x0::data`, or `x0::data_tsv`, never raw bridge paths. After `nola_dist` builds, verify output logs `37 embedded tables verified` (`NOLA_MODS_SIG` in `src/CMakeLists.txt` hashes both `~mods/*.pak` and repo `data/*.tsv`/`*.txt`).
5. **Automatic transport selection (no `net` flag)**: The `net` flag is removed. NOLA auto-detects Steam (`steam_api64.dll`) or EOS (`EOSSDK-Win64-Shipping.dll`) by DLL presence and falls back to IP/LAN while keeping direct IP (`nola join <ip[:port]>`, `nola scan`, `netpeer`) available alongside. Drop-in hosting defaults to `hostdefault=1`, `hostcoopsave=0`, `steaminvite=0`.
6. **Global `<mod>.<event>` logfmt & 4-tier logging**: Every NOLA log line must follow canonical `[NOLA:<role>] [<DBG|WARN|ERR>] <mod>.<event> [k=v ...]` logfmt with unique keys and proper quoting. Use `x0::LogLevel` (`Debug`, `Info`, `Warn`, `Error`; controlled by `nloglvl` / `nola logging <mode>`). Lint logs and `.expect` files with `tools/log_audit.py --lint` and verify `.expect` baseline updates have zero non-LOG behavioral diffs via `tools/verify_expect_diff.py`.
7. **Localization (`data/nola_texts.tsv`)**: All user-facing UI strings belong in `data/nola_texts.tsv` (91 IDs × 17 built-in languages; regenerated into `src/s2m_text_tab.inc` via `tools/gen_texts.py`, verified by `tools/check_ci_data.py`). Use single-pass `{named}` placeholders via `nola_text::fmt()`.

### UE5 / STALKER 2 Runtime Safety Rules
1. **NEVER call `AkGameplayStatics::StopActor` on actors to mute audio**: On STALKER 2 actors without an existing `UAkComponent`, `StopActor` can lazily attach/register a component or crash inside Wwise. Always enumerate existing `/Script/AkAudio.AkComponent` components via `K2_GetComponentsByClass` and call `SetOutputBusVolume(0.0f)` + `Stop` (see `mute_ak` in `src/s2n_nat.cpp` and `quietAudio` in `src/s2m_pop_x0.cpp`).
2. **NEVER call `BrainComponent::StopLogic` on AI controllers**: It leaves A-Life NPCs permanently brain-dead after handoff or unhide. Pause animation notifies via `Mesh->bPauseAnims = true` instead, and **always** restore `bPauseAnims = false` at every unhide, handoff, and puppet-adopt site.
3. **NEVER use `AActor::GetActorBounds` for anomaly trigger cylinders**: Anomaly Niagara/VFX plumes wildly inflate actor bounding boxes and cause constant false activations. Inspect `USphereComponent`, `UCapsuleComponent`, and `UBoxComponent` (`UShapeComponent` subclasses) via `K2_GetComponentsByClass` (`anom_shape_bounds` in `src/s2m_world_x0.cpp`).
4. **NEVER re-sort `data/s2u_artspawn.tsv`**: Its 1-based row indices (`1..85`) are the wire protocol keys in `#AL:<place>:<count>` and the persistent keys in `art_taken.txt`. Preserve existing row order and append any new spawners at the end.
5. **NEVER dereference raw/untrusted `UObject*` pointers**: Validate through `x0::Ref::of` / `x0::Ref::addr` (SEH-guarded `GetInternalIndex()` + `FUObjectArray` slot/serial/dead-flag verification in `src/s2x_ref.cpp`), and wrap direct native struct reads in `__try`/`__except` SEH helpers.
6. **Respect `Stalker2PerfFix` sibling coexistence**: Never add PerfFix EXE RVAs/hooks; `perfcvar` (`hc=0`, default `1`) applies only Tier-1 safe CVars via `KismetSystemLibrary` and yields automatically when `version.dll` + `Stalker2PerfFix.ini`/`.log` are detected (`src/s2x_ue.cpp`).
7. **Reflection, `FHitResult`, `ProcessEvent` & staleness invariants**:
   - Use `x0::field_off(structDef, ...)` on `UStruct`/`UScriptStruct` definitions (`src/s2x_ref.cpp:1457`); use `x0::prop_off(obj, ...)` on `UObject` instances (`:1448`).
   - Never raw-write `RootComponent->RelativeLocation` (skips Chaos sweep, overlap updates, and attached sockets). When calling `K2_SetActorLocation*` via stack `FastFn` buffers, allocate `>= 0x200` bytes (`FHitResult` output param is `~304–320 B`) and guard `parmsSz <= sizeof(buf)`.
   - Global `RegisterProcessEventPreCallback` hooks fire on worker/async-loading/audio threads: always gate with lock-free `std::atomic<bool>` + `GetCurrentThreadId() == g_gameTid` + `thread_local` reentrancy guard, and set `FCallbackOptions::bReadonly = false` if calling `PreventOriginalFunctionCall()`.
   - Preserve exact `src/s2x_order.inc` scheduler ordering (enforced by `tests/x0`) and cap `s2n_nat.cpp` `CpSnap`/`NwSnap` dirty-skip throttles at `<= 200 ms` (readers drop snapshots when `GetTickCount64() - s.at > 1000`).

### C++, MSVC, Linker & Hot-Reload Boundaries
1. **C++23 standard alignment**: Both `NolaNative.dll` (`target_compile_features(... cxx_std_23)` + `/utf-8` + `/Zc:__cplusplus` + `/w14477` in `src/CMakeLists.txt` and `tools/build.py --fast`) and all offline test `.bat` scripts (shared via `tests/_cl_test.cmd` and standalone wrappers) compile as **C++23** (`/utf-8 /std:c++latest`). Passing `/std:c++latest` keeps VS 2022 `19.4x` (`windows-2022` CI), VS 18 `19.52`, and `clang-cl` aligned without probe-script hazards.
2. **MSVC `/EHsc` C2712 & SEH isolation**: `__try`/`__except` cannot share a function with C++ destructors. Use `__declspec(noinline)` POD-only helpers in `src/nola_seh.h` (`rd_seh`, `wr_seh`, `rd_val<T>`, `wr_val<T>` with `static_assert(std::is_trivially_copyable_v<T>)`).
3. **Standalone test linkage & namespace guards**: Keep `<Unreal/...>` and `bchk::table()` out of `*_logic.h`, `*_api.h`, and `s2r_*`; keep `#pragma comment(linker, "/alternatename:...")` strictly inside `.cpp` files; keep UE-coupled code below `#ifndef S2M_LOCK_TEST` (and similar pure-logic guards); keep `FlagEnt` copy-assignable (`tests/fuzz` copies `x0::in::Flags`); note `src/s2x_sched.cpp` switches to `namespace x0::in` at line 213 and back to `namespace x0` at line 940.
4. **Hot-reload static audit (`tests/hot/coverage.py`)**: Keep `x0::hot::cb(` within **40 chars** before `Hook::Register*Callback(`, `x0::hot::ufn(` within **60 chars** before `RegisterHook(`, `x0::hot::on_shutdown(` within **15 lines** of `VirtualProtect`/`WriteProcessMemory`, and register background threads cleanly.
5. **Windows PowerShell 5.1 & single-call MSVC checks**: PowerShell 5.1 has no `&&`/`||` (use `;` + `$LASTEXITCODE`). For ad-hoc syntax checks, run `cmd /c "call tests\_vsenv.cmd && cl /nologo /utf-8 /std:c++latest /EHsc /Zs /W3 /Isrc ..."` (if compiling objects, always pass `/Fo` and `/Fe` into `tests/<suite>/out/` or `%TEMP%` — never drop `*.obj`/`*.exe` into repo root).

#### C++23 Touch-As-You-Edit & Do-Not-Adopt Policy
- **Prefer when editing:** `nola::StrMap<V>` / `nola::StrSet` / `nola::WStrMap<V>` / `nola::WStrSet` from `src/nola_strmap.h` (use `find` + `emplace`, never `m[sv]`), `src/nola_parse.h` (`std::from_chars`-based `parse_i64`/`parse_i32`/`parse_f64`, never `std::sto*`), `starts_with`/`ends_with`/`contains`, `std::clamp`, `std::span<const uint8_t>`, `std::scoped_lock`, and `std::to_underlying`/`std::unreachable`/`std::bit_cast` (aligned scalars only).
- **Do-Not-Adopt ban list:**
  1. **`<format>` / `<print>`**: Adds ~30.5k preprocessed lines/TU via `s2x.h`, bloats `.obj` output, and throws exceptions that break MSVC SEH `C2712` isolation — use stack `snprintf` + SAL `_Printf_format_string_` (`/w14477`).
  2. **`std::jthread`**: Bypasses `tests/hot/coverage.py`'s static thread audit and its `~jthread()` destructor deadlocks the Windows Loader Lock during `DLL_PROCESS_DETACH` — keep `std::thread` + explicit `x0::hot::on_shutdown` joins.
  3. **C++20/23 Modules (`import std;`, `.ixx`)**: Incompatible with Ninja/`sccache`, standalone `cl.exe` offline tests, RE-UE4SS/`Windows.h`, and SEH.
  4. **`std::flat_map` / `std::flat_set` & hot-loop `<ranges>`**: `std::flat_*` is absent on VS 2022 `windows-2022` CI; avoid `<ranges>` adaptors in 60 Hz game-thread loops.
  5. **`<stacktrace>` at runtime**: Calls `dbghelp`, stalling game threads; use the Flight Recorder (`src/s2x_fr.cpp`) + `nola_bread.bin` watchdog instead.

### Git Hygiene & Cherry-Pickable Commits
1. **Squash into logical, self-contained commits**: Group related changes (code + its offline test + regenerated `data/` tables) into cohesive, atomic commits (`feat(scope):`, `fix(scope):`, `refactor(scope):`, `docs:`, `chore:`) so upstream maintainers can cherry-pick individual features or fixes cleanly out of a larger branch.
2. **Isolate refactors, formatting, and docs**: Never mix mechanical cleanups, formatting passes, or unrelated refactors into a bug-fix or feature commit — keep each concern in its own commit so it can be cherry-picked, reviewed, or dropped independently.
3. **Keep `main` aligned with upstream**: Work on topic/integration branches (e.g. `dev`), and keep every commit building and passing `tools/check_ci_data.py` + affected offline suites on its own.
4. **Write freestanding, comprehensive commit messages**: Use Conventional Commits with a clear multi-line body explaining what changed, why, and key files/flags/tests affected — never reference external scratch docs, agent plans, local machine paths/hostnames, or internal session labels.
5. **Formatting & linting**: C/C++ uses `.clang-format` (`BasedOnStyle: Microsoft`, `SortIncludes: Never`) + `.clang-format-ignore` (`src/*.inc` excluded; verify with `clang-format --dry-run --Werror`). Python uses stock `uvx ruff` defaults (`uvx ruff check --isolated` / `uvx ruff format --isolated --check`, no custom `ruff.toml`; CI runs `UV_PYTHON=3.15`, keeping stdlib `3.11+` compatibility). Bulk formatting commits are listed in `.git-blame-ignore-revs` (`git config blame.ignoreRevsFile .git-blame-ignore-revs`).

## Build, Test & Generator Commands

### Portable Environment Variables & CMake Flags
- `NOLA_RE_UE4SS_DIR` — path to your RE-UE4SS checkout (env var, `--re-ue4ss`, or sibling `../RE-UE4SS`)
- `NOLA_GIT_SSH=1` — opt out of `tools/build.py`'s default SSH→HTTPS GitHub submodule rewrite (`url.https://github.com/.insteadOf=git@github.com:`)
- `NOLA_SCCACHE`, `NOLA_SCCACHE_DIR`, `NOLA_LINKER`, `NOLA_FAST_LINK`, `NOLA_CMAKE_ARGS` — optional compiler-cache / linker / CMake overrides for `tools/build.py`
- `NOLA_GAMEDATA_DIR` / `S2_GAMEDATA` / `S2_ZONEKIT` — vanilla GameData path (checked in that order by `tools/s2cfg.py` across all `.cfg` generators, with automatic sibling `../DLCGameData/*/` folding); `NOLA_PAKSRC` / `S2_PAKSRC` — paksrc root override (`s2cfg.default_paksrc()`, defaulting to `modwork/s2coop/paksrc`); `REPAK` — optional `repak_cli` binary override (`tools/repak_bootstrap.py` caches into `.tools/repak`)
- `NOLA_BENCH_DIR` — local `nbot` benchmark workspace; `WT_MAIN` / `WT_UE4SS` — overrides for `tools/wt.ps1` (`WT_MAIN` defaults to repo root)
- **CMake / CLI options (not env vars):** `-DNOLA_MODS_DIR=<~mods>` (`tools/build.py --mods-dir`), `-DNOLA_MOD_QUESTS=off|<QuestSIDs>` (`--mod-quests`), `-DNOLA_GAME_DIR=<Stalker2>` (`--game-dir`), `-DNOLA_LTO=ON|OFF`

### Build the DLL (Windows / MSVC + CMake + Ninja)
```powershell
# Check local toolchain & paths (or preview commands with --dry-run)
python tools/build.py --check-env

# Standard build -> cppbuild\Output\NolaNative\Game__Shipping__Win64\NolaNative.dll
python tools/build.py

# Prebuild/cache RE-UE4SS static libs once, then run fast incremental builds
python tools/build.py --cache-ue4ss <cache_dir>
python tools/build.py --fast <cppbuild_dir> <ue4ss_build_dir>
python tools/build.py --cached <cppbuild_dir> <cache_dir>

# Optional baked mod-integrated build (--re-ue4ss, --build-dir, --target, --cppbuild-dir, --mod-quests also supported)
python tools/build.py --mods-dir "C:\path\to\~mods"

# Worktree helper (calls python tools/build.py; auto-discovers VS via vswhere.exe)
powershell -File tools\wt.ps1 build <name> -Release
```

### Run Offline Test Suites & CI Data Checks
```powershell
uv run --no-project python -I tools\check_ci_data.py
uv run --no-project python -I tools\log_audit.py --self-test
uv run --no-project python -I tests\text\check.py

# Run portable offline suites (NOTE: --only takes a comma-separated list, no positional args; world suite is `m5`)
uv run --no-project python -I tests\run_tests.py --only x0,lock,damage,items,istate,save,bodies,m5,menu,m11,pop,travel,ui,pid,lshold,loadscreen,title,pcompass,text,flight,census,fuzz,nbot,buildchk_self,worn,mod_overlay

# Full runner (reads tests/suites.tsv, skips suites whose local `needs` are absent)
powershell -File tools\run_tests.ps1 --all --jobs 4
uv run --no-project python -I tools\verify_expect_diff.py
```
`tests/suites.tsv` has 44 suites in 3 tiers: **26** clean portable offline suites above (including `bodies` with `test_avbones.exe`, plus `quest`, which self-skips `qbranch_cov.py` when `S2_GD` GameData is absent), **4** post-CMake suites requiring a configured build dir (`steam`, `net`, `net_udp`, `natlayer`), and **10** local-fixture/exe suites that auto-`SKIP` offline (`buildchk`, `strip*`, `savefile*`, `wsplice*`, `wpkg`, `paknodes`, where `paknodes` needs only `{repo}\modwork\s2coop\paksrc` and no Steam `ModWork` junction). *(3 suites currently carry pre-existing offline failures unrelated to fresh changes: `nat`, `hot`, `lockbehind`.)*

### Regenerate Data Tables & Modpack Overlays
All `.cfg` generators share `tools/s2cfg.py` (`--gamedata`, `--check`, `NOLA_GAMEDATA_DIR` → `S2_GAMEDATA` → `S2_ZONEKIT`, `default_paksrc()`, `quest_paths()`, `load_quest_item_meta()`, `write_or_check()`); the 6 `QuestNodePrototypes` generators intentionally retain custom streaming scanners (preserving duplicate keys and avoiding ~25–30 s `parse_block()` overhead):
```powershell
# Zero-compiler player modpack + quest-mod sync
uv run --no-project python -I tools\sync_modpack.py --dry-run

# Single generator drift check + RC / texts / buildchk regen
uv run --no-project python -I tools\gen_weapons_main.py --gamedata $env:S2_GAMEDATA --check
uv run --no-project python -I tools\gen_x0_data.py --rc
uv run --no-project python -I tools\gen_texts.py
uv run --no-project python -I tools\gen_buildchk.py
```

## Design Documentation

- [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md) — Zero-rebuild 4-layer runtime TSV overlays (`pack_data\`, `mod_data\`), `sync_modpack.py`, ZoneKit `UModWorldSubsystem` isolation, and peer parity.
- [docs/RELEASE.md](docs/RELEASE.md) — Self-contained release layout, `data/nola_runtime.tsv` classes, and release verification checks.
- [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md) — Static embedded TSVs vs. dynamic UE5 reflection, 4-layer overlays, and `.cfg` regeneration guide.
- [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md) — How-to playbook for `x0` UE5 reflection, dynamic `UClass`/`UFunction` scanning, GC/SEH rules, and MSVC `vcvars64` workflows.
- [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md) — Deep dive into shared stash locking, count-based artifacts, Wwise audio sync, async host saves, ZoneKit isolation, join `overridePos`, and world/AI sync hardening.
- [docs/STEAM_DESIGN.md](docs/STEAM_DESIGN.md) — Steam Networking Sockets / SDR multiplayer transport design and save-transfer tuning.
- [docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md) — Epic Online Services (EOS) multiplayer route design note.
- [docs/WORLD_PARTITION_STREAMING_SOURCE.md](docs/WORLD_PARTITION_STREAMING_SOURCE.md) — Host-side `UWorldPartitionStreamingSourceComponent` design for remote players.
