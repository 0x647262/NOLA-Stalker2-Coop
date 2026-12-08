# NOLA Co-op — Agent & Contributor Guide

NOLA (*No One Left Alone*) is a native RE-UE4SS C++ co-op mod (`main.dll`) for **S.T.A.L.K.E.R. 2: Heart of Chornobyl** (host-authoritative world, up to 5 players, per-player characters).

## Repository Architecture Map

| Path | Responsibility |
|---|---|
| `src/s2n_*` | Native EXE hooks, direct memory readers/writers, A-Life NPC mirroring (`s2n_nat.cpp`), save/join package pipeline (`s2n_join.cpp`, `s2n_save.cpp`), AI/gait/look/vendor/weapon helpers (`s2n_ai.cpp`, `s2n_vend.inc`, `s2n_wpn.inc`, `s2n_b164.inc`). |
| `src/s2x_*` | Core runtime & UE4SS glue: safe UObject/reflection wrapper (`s2x_ref.cpp`, `s2x_ue.cpp`), flags (`s2x_flags.cpp`), tick/hook scheduler (`s2x_sched.cpp`), bridge/table IO (`s2x_io.cpp`, `s2x_bridge.cpp`), native inventory state (`s2x_istate*.cpp`), UI (`s2x_ui*.cpp`), hot-reload detours (`s2x_hot.cpp`), EXE build-signature verifier (`s2x_buildchk.cpp`, `s2x_buildchk_tab.inc`), embedded RCDATA manifest (`s2x_data.rc`). |
| `src/s2m_*` | Feature modules: items/loot/artifacts (`s2m_items*`), host inventory vault & shared stash (`s2m_vault.cpp`), doors/destructibles/anomalies/breakables (`s2m_world*`), player puppets/poses/Wwise audio (`s2m_bodies*`), combat/ballistics/revive (`s2m_damage.cpp`), population/traders/A-Life keep (`s2m_pop*`), quest/branch/objective sync (`s2m_quest.cpp`, `s2m_qbranch.cpp`, `s2m_qobj.cpp`), story/vendor/dialog locks (`s2m_lock.cpp`, `s2m_lockbehind.cpp`), save orchestration & splice/strip (`s2m_save*`, `s2m_csave.cpp`, `s2m_wpkg.cpp`, `s2m_wsplice.cpp`, `s2m_strip.cpp`), session/weather/emission (`s2m_session*`), travel/cinematics (`s2m_travel*`), weapon shots & throwables (`s2m_wshot.cpp`, `s2m_throw.cpp`), compass markers (`s2m_pcompass.cpp`), solo/role guards (`s2m_solo.cpp`), menu/loadscreen/console (`s2m_menu.cpp`, `s2m_loadscreen.cpp`, `s2m_lshold.cpp`, `s2m_console.cpp`). |
| `src/s2r_*` | Transport layer: UDP relay & fragmentation (`s2r_net.cpp`, `s2r_x0.cpp`, `s2r_budget_logic.h`) and Steam SDR shim (`s2r_steam*.cpp`). |
| `data/` | Embedded RCDATA TSV/TXT tables compiled into `main.dll` via `src/s2x_data.rc`, plus `buildchk.tsv`, `mc_tags.tsv`, `nola_runtime.tsv`, `hooks.tsv`, and localization (`nola_texts.tsv`). |
| `tools/` | Shared `.cfg` parser (`s2cfg.py`), 22 `.cfg` table generators (`gen_*.py`), RC/buildchk/order generators (`gen_x0_data.py`, `gen_buildchk.py`, `gen_x0_order.py`), build scripts (`nola_build_*.bat`, `build_rel.ps1`, `wt.ps1`), and offline test runner (`run_tests.ps1`). |
| `tests/` | Offline C++ and Python test suites driven by `tests/suites.tsv` and compared against `tests/baseline.tsv` (run in CI on every PR). |
| `cppbuild/` | CMake/Ninja build configuration (`CMakeLists.txt`, `build.bat`) producing `main.dll`. |
| `modwork/` | Pak builders, release packager (`build_release_cpp.py`, `check_release_tables.py`), installer, and dev tools. |
| `re/` | Ghidra scripts and local symbol-name indexers (never commit game files, `.cfg` dumps, or decompiler output). |

## Critical Invariants & Sharp Edges

### Data, Flags, Tags & Hooks
1. **D1 TSV flag naming vs `flags.txt`**: All D1-format flag TSVs (`data/flags_*.tsv`) prefix string keys with `s` (e.g. `snatlegs`, `sdoorrot`, `sartsync`). Runtime `C:\nola_bridge\flags.txt`, `nola config`, and C++ `x0::Flag("natlegs")` / `x0::fi("natlegs")` use **no** leading `s` (`natlegs=1`).
2. **Wire `#TAG` registration**: Every new `#TAG` message sent over the relay **must** be registered in `data/mc_tags.tsv` (with module, sender direction, scope, hub-relay flag, and rule) so 3–5 player hub forwarding handles it correctly.
3. **Native EXE RVA registration**: Every new or updated `Stalker2-Win64-Shipping.exe` RVA hook or memory-pattern anchor **must** be registered in `data/buildchk.tsv` and regenerated into `src/s2x_buildchk_tab.inc` via `tools/gen_buildchk.py`. Always verify PE timestamp / byte prologues before detouring.
4. **Embedded table manifest**: Adding or removing an embedded table in `data/` requires updating `data/nola_runtime.tsv` (class `a` = embedded, `b` = runtime state, `c` = dev-only) and regenerating `src/s2x_data.rc` via `uv run --no-project python -I tools/gen_x0_data.py --rc`. Read tables through bridge-first / embedded-backed readers (`x0::table`, `x0::data`, `x0::data_tsv`), never plain bridge paths.
   - *Open deferred cleanup*: Flag TSV consolidation across the 8 `data/flags_*.tsv` files and pruning the 4 stale class `a` rows in `data/nola_runtime.tsv` (`s2u_basekit.txt`, `s2u_dlg_header.tsv`, `s2u_lockbrk.tsv`, `s2u_qpick.tsv`) that were removed from `data/` and `src/s2x_data.rc` in commit `b820cd4`.
5. **Unified connection mode (`net=auto`)**: Default `net=auto` smart-selects Steam (`steam_api64.dll`) / EOS (`EOSSDK-Win64-Shipping.dll`) / IP by shipped SDK DLL while keeping direct LAN/IP (`nola join` / `nola scan`, plus optional `netpeer`) active simultaneously.

### UE5 / STALKER 2 Runtime Safety Rules
1. **NEVER call `AkGameplayStatics::StopActor` on actors to mute audio**: On STALKER 2 actors without an existing `UAkComponent`, `StopActor` can lazily attach/register a component or crash inside Wwise. Always enumerate existing `/Script/AkAudio.AkComponent` components via `K2_GetComponentsByClass` and call `SetOutputBusVolume(0.0f)` + `Stop` (see `mute_ak` in `src/s2n_nat.cpp` and `quietAudio` in `src/s2m_pop_x0.cpp`).
2. **NEVER call `BrainComponent::StopLogic` on AI controllers**: It leaves A-Life NPCs permanently brain-dead after handoff or unhide. Pause animation notifies via `Mesh->bPauseAnims = true` instead, and **always** restore `bPauseAnims = false` at every unhide, handoff, and puppet-adopt site.
3. **NEVER use `AActor::GetActorBounds` for anomaly trigger cylinders**: Anomaly Niagara/VFX plumes wildly inflate actor bounding boxes and cause constant false activations. Inspect `USphereComponent`, `UCapsuleComponent`, and `UBoxComponent` (`UShapeComponent` subclasses) via `K2_GetComponentsByClass` (`anom_shape_bounds` in `src/s2m_world_x0.cpp`).
4. **NEVER re-sort `data/s2u_artspawn.tsv`**: Its 1-based row indices (`1..85`) are the wire protocol keys in `#AL:<place>:<count>` and the persistent keys in `art_taken.txt`. Preserve existing row order and append any new spawners at the end.
5. **NEVER dereference raw/untrusted `UObject*` pointers**: Validate through `x0::Ref::of` / `x0::Ref::addr` (SEH-guarded `GetInternalIndex()` + `FUObjectArray` slot/serial/dead-flag verification in `src/s2x_ref.cpp`), and wrap direct native struct reads in `__try`/`__except` SEH helpers.

## Build, Test & Generator Commands

### Build the DLL (Windows / MSVC + CMake + Ninja)
```powershell
# Full dev build -> cppbuild\Output\...\Game__Shipping__Win64\main.dll
cppbuild\build.bat

# Incremental dev builds
tools\nola_build_fast.bat
tools\nola_build_cached.bat

# Release build (copies DLL to cppbuild\Release\; dev/diag tools are safe-off by default in data/flags.tsv)
powershell -File tools\build_rel.ps1
# or worktree release helper:
powershell -File tools\wt.ps1 build <name> -Release
```

### Run Offline Test Suites
```powershell
powershell -File tools\run_tests.ps1 --all --jobs 4
```
Reads `tests/suites.tsv` and validates against `tests/baseline.tsv`. Suites whose local-only `needs` files (game exe, saves, unpacked paks) are absent automatically print `SKIP`.

### Regenerate Data Tables from GameData
All 22 `.cfg` generators share `tools/s2cfg.py` and accept `--gamedata <GameData>` (plus `--check` for drift detection). They automatically support both monolithic `.cfg` dumps (`S2_GAMEDATA`) and split ZoneKit directories (`S2_ZONEKIT`):
```powershell
# Point at either a monolithic GameData dump or a split ZoneKit root
$env:S2_GAMEDATA = "C:\path\to\Stalker2\Content\GameLite\GameData"
# or: $env:S2_ZONEKIT = "D:\modding\zk_keep"

uv run --no-project python -I tools\gen_weapons_main.py --gamedata $env:S2_GAMEDATA --check
uv run --no-project python -I tools\gen_x0_data.py --rc
uv run --no-project python -I tools\gen_buildchk.py
```

## Design Documentation

- [docs/RELEASE.md](docs/RELEASE.md) — Self-contained release layout, `data/nola_runtime.tsv` classes, and release verification checks.
- [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md) — Static embedded TSVs vs. dynamic UE5 reflection, refuted rewrites, and `.cfg` regeneration guide.
- [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md) — How-to playbook for `x0` UE5 reflection, dynamic `UClass`/`UFunction` scanning, GC/SEH rules, and MSVC `vcvars64` workflows.
- [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md) — Deep dive into shared stash locking, count-based artifacts, Wwise audio sync, async host saves, and world/AI sync hardening.
- [docs/STEAM_DESIGN.md](docs/STEAM_DESIGN.md) — Steam Networking Sockets / SDR multiplayer transport design.
- [docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md) — Epic Online Services (EOS) multiplayer route design note.
- [docs/WORLD_PARTITION_STREAMING_SOURCE.md](docs/WORLD_PARTITION_STREAMING_SOURCE.md) — Host-side `UWorldPartitionStreamingSourceComponent` design for remote players.
