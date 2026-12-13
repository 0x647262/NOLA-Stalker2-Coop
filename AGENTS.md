# NOLA Co-op — Agent Guide

NOLA (*No One Left Alone*) is a native RE-UE4SS C++23 co-op mod (`main.dll`) for **S.T.A.L.K.E.R. 2: Heart of Chornobyl** (host-authoritative world, up to 5 players, per-player characters).

This file holds durable architectural boundaries, invariants, and verification gates. Implementation details live in the subsystem docs:
- Build, environment & test tiers: [DEVELOPING.md](DEVELOPING.md), [tests/README.md](tests/README.md)
- Runtime sync protocols, save vault & wire formats: [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md), [docs/SAVE_FORMAT.md](docs/SAVE_FORMAT.md), [docs/STEAM_DESIGN.md](docs/STEAM_DESIGN.md), [docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md)
- UE5 reflection, ProcessEvent hooks, Lua/hot-reload seams & MSVC pitfalls: [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md)
- Static tables vs. reflection & overlay/mod SDK rules: [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md), [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md), [docs/RELEASE.md](docs/RELEASE.md)

## Module Map & Link Boundaries

| Path | Boundary & Rules |
|---|---|
| `src/nola_*.h`, `src/*_logic.h`, `src/*_api.h` | Pure C++/STL helpers and cross-TU contracts. **Must stay free of `<Unreal/...>` and `bchk::table()`** so offline test binaries compile standalone. |
| `src/s2r_*` | Transport layer (UDP relay, Steam SDR, EOS P2P, quantized binary codec). **Keep `<Unreal/...>` out of `s2r_*`** — only `*_x0.cpp` glues to `x0`. |
| `src/s2x_*` | Runtime core (reflection, UE helpers, flags, scheduler, overlay I/O, logging, mod bus, hot-reload, buildchk, RCDATA). |
| `src/s2n_*` | Native EXE detours, direct memory access, A-Life NPC replication, and join/save worker pipelines. |
| `src/s2m_*` | Feature modules (`s2m_<domain>.cpp` + `*_x0.cpp` split; large domains split by role). **Invariant: a `*_internal.h` holds no non-constexpr `static` state** — define mutable state once in an owning `.cpp` and `extern`-declare it in `*_internal.h`. |
| `data/` | Canonical sorted TSVs embedded as RCDATA via `src/s2x_data.rc` plus `hooks.tsv` / `buildchk.tsv`. Inspect files directly rather than assuming row counts. |
| `include/`, `tools/`, `tests/` | Public C mod ABI (`include/nola_mod_api.h`), build/patch/overlay CLIs (`tools/`), and offline suites (`tests/suites.tsv`, `tests/baseline.tsv`). Keep `tools/pe_util.py` **100% Python 3.11+ stdlib**; use `uv run tools/s2_re.py` for static EXE introspection instead of throwaway PE/Capstone scripts. |

## Core Data, Wire & Hook Invariants

1. **Flags (`data/flags.tsv`)**: Single ASCII-sorted 8-column TSV (`key, type, default, role_host, role_client, scope, hc, private`); `hc=1` propagates Host → Client. Every `scope=user` setting needs a row in `FLAGS.md` (CI enforces it with `tools/check_ci_data.py`). All string flags in `flags.txt` and `nola config set` accept only `[A-Za-z0-9._-,:]` (no `/`, `;`, or spaces). Transport auto-detects Steam/EOS with IP fallback (no `net` flag).
2. **Wire `#TAG` registry (`data/mc_tags.tsv`)**: Register every new `#TAG` with `smodule, sfrom, sscope, srelay, srule, slane` (`0` urgent control/audio, `1` normal gameplay, `2` bulk/vault). Use `x0::own_tag` + `PARTV(...)` for symmetric peer broadcasts (`srelay=1`); `x0::own_tag_hub` is strictly for Host-only per-view unicast (`srelay=0`).
3. **EXE RVAs & hooks (`data/hooks.tsv`)**: Prefer UE5 reflection over new EXE hooks (see [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md)). Register every RVA/pattern anchor in `data/hooks.tsv`, detour function prologues only, and regenerate `data/buildchk.tsv` + `src/s2x_buildchk_tab.inc` via `tools/gen_buildchk.py` (never hand-edit generated files).
4. **Embedded RCDATA (`data/nola_runtime.tsv`)**: Keep every class-`a` row 1-to-1 with `src/s2x_data.rc` (`tools/gen_x0_data.py --rc`) and define its merge mode in `schema_for()` (`src/s2x_overlay_logic.h`; keep `flags.tsv`, `mc_tags.tsv`, and `nola_runtime.tsv` deny-listed). Read data via `x0::table`/`x0::data`/`x0::data_tsv`, never raw bridge paths.
5. **Localization & logfmt**: Put user-facing strings in `data/nola_texts.tsv` and regenerate `src/s2m_text_tab.inc` via `tools/gen_texts.py`. Use canonical `[NOLA:<role>] [<DBG|WARN|ERR>] <mod>.<event> [k=v ...]` logfmt with unique keys (`tools/log_audit.py --lint`).
6. **Immutable row-indexed tables**: **NEVER re-sort `data/s2u_artspawn.tsv`** — its 1-based row indices are wire/persistence keys; append new rows at the end only.

## Runtime, Toolchain & Testing Rules

1. **UE5 safety & reflection**: Never dereference raw `UObject*` pointers across ticks (validate via `x0::Ref`, read native structs in POD-only SEH leaf helpers in `src/nola_seh.h`). Always guard `K2_GetComponentsByClass` with `ActorComponent` checks, run UE reflection strictly on the game thread, and clear cached `UClass*`/`UStruct*` pointers on world epoch change. See [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md) for engine-specific bans (`StopActor`, `StopLogic`, `GetActorBounds`, `get_string`, buffer sizing, widget/trace rules) and [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md) for vault lock discipline (`CM.mu` guards the mirror queue and is never held during I/O; `CM.ioMu` serializes mirror I/O and is taken only after `CM.mu` is released), non-blocking watchdogs, and scheduler ordering (`src/s2x_order.inc`).
2. **Hot-reload & Lua/Mod SDK compliance**: Register every callback, `UFunction` hook, patch site, detour, and thread for `tests/hot/coverage.py`; never unhook directly inside `x0::hot::on_shutdown`. Follow the hot-reload and Lua/Mod SDK seams documented in [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md) and [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md).
3. **C++23 toolchain & ban list**: Build with `/utf-8 /std:c++latest` — never literal `/std:c++23` (breaks VS 2022 19.4x `windows-2022` CI; details in [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md)). `tools/build.py --fast` uses Ninja + `lld-link` with `-DNOLA_LTO=OFF`; shipping `nola_dist` enables LTO. Always declare every `extern "C"` symbol in a shared `*_api.h` / `s2x_extern.h` included by both defining `.cpp` and callers (no hand-redeclared signatures). Prefer `nola::StrMap`/`StrSet`, `src/nola_parse.h` (`std::from_chars`), `std::span`, `std::clamp`, `std::scoped_lock`. **Do not adopt**: `<format>`/`<print>`, `std::jthread`, C++20/23 Modules, `std::flat_map`/`std::flat_set`, hot-loop `<ranges>`, or runtime `<stacktrace>` (reasons in [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md)).
4. **Offline test isolation**: Keep UE code under `#ifndef S2*_TEST` guards, `#pragma comment(linker, "/alternatename:...")` in `.cpp` files only, and offline stubs in sync when `x0` interfaces change. A new cross-module call from a file that is compiled into offline test targets needs a forward declaration behind that file's test guard and a stub in each target's fake (for example `tests/orphans/fake_or.cpp`). Never let two `group=par` suites in `tests/suites.tsv` compile into the same build target (the PolyHook2 glue builds `steam_glue` and `net_glue` are separate targets in `tests/test_build.py`).
5. **PowerShell 5.1**: No `&&`/`||` chaining (use `;` + `$LASTEXITCODE`). For ad-hoc syntax checks, run `cl` inside one `cmd /c "call <vcvars64.bat> && …"` call (`vcvars64.bat` found via `vswhere`) and write `/Fo`/`/Fe` under `tests/<suite>/out/` or `%TEMP%` (never repo root).

## Engineering & Design Standards

1. **Fix root causes, not symptoms**: Never hardcode per-item, per-bone, per-quest, per-widget, or per-NPC allowlists/patches when a generic structural property (reflection, component/class traits, full-set enumeration, or engine state) solves the whole class of failures.
2. **Single source of truth**: Pure decision/matching logic lives once in `*_logic.h` / `nola_*.h` and is shared by runtime code, diagnostics, and offline unit tests — never duplicate scan or predicate logic in diagnostic or test wrappers.
3. **Design for modded & future game states**: Assume third-party `.pak`/IoStore mods, arbitrary item/quest/widget SIDs, and multi-player scale (`<= 5` peers). Validate contracts by behavior/schema rather than hardcoded vanilla names.
4. **Temporary game-state changes are undone before every save**: anything NOLA changes in the live game on a temporary basis (relations, hidden actors, overrides) is restored before every save is written and has a crash-recovery path (restored on the next load or startup), so a temporary change can never reach a save.
5. **Structured, low-noise observability**: Diagnostic probes must measure the full invariant (e.g., all bones/candidates/pipeline stages), fire on state change or failure rather than hot loops, and carry enough identity context to correlate Host and Client logs directly.
6. **Counterfactual self-review before done**: Before concluding any change, challenge edge cases (world-epoch reload, hot-reload teardown, missing/empty remote state, parallel CI builds, non-vanilla mod overlays) and add a targeted offline unit test for every non-trivial invariant.

## Git, Formatting & Verification

- **Git hygiene**: Logical Conventional Commits (`feat:`, `fix:`, `refactor:`, `docs:`, `chore:`); keep bulk formatting (`.git-blame-ignore-revs`) separate from functional changes. Leave release-facing root docs (`CHANGELOG.md`, `FEATURES.md`, `KNOWN_ISSUES.md`, `ROADMAP.md`) untouched during internal or mechanical changes unless explicitly requested.
- **Credit ported work**: A change brought over from another NOLA line or a contributor's pull request names its source in the commit body (`Ported-from: <owner>/<repo>@<commit>`, plus the issue or PR number and its author) and gets a credit in `CHANGELOG.md` (and `CREDITS.md` for a new contributor).
- **Line endings**: a file keeps its existing endings (`.gitattributes` is `* -text`). In a CRLF file every `\n` follows a `\r`; in an LF file there is no `\r`; no file has a lone `\r` or a `\r\r`. Never normalize endings with `perl` or `sed`; check the bytes (Python binary I/O) before committing.
- **Freestanding repo text**: Code comments, docs, test labels, and commit messages must read cleanly on their own inside the shipped repo — no references to local planning/assistant directories, machine hostnames, or ephemeral round/review tags.
- **Format & lint**: C/C++ pinned at `clang-format==23.1.5` (`--dry-run --Werror --style=file`; `.clang-format-ignore` excludes only generated `.inc` tables and build/test output trees). Python pinned at `ruff==0.17.7` (`--isolated` over `tools` and `tests`, stdlib-compatible with Python 3.11+).

```powershell
# Static data, localization, hot-reload & logfmt checks
uv run --no-project python -I tools\check_ci_data.py
uv run --no-project python -I tools\log_audit.py --self-test
uv run --no-project python -I tests\hot\coverage.py

# Fast dev build and offline test runner
python tools/build.py --re-ue4ss <re_ue4ss_dir> --fast
powershell -NoProfile -ExecutionPolicy Bypass -File tools\run_tests.ps1 --all --jobs 8
```
