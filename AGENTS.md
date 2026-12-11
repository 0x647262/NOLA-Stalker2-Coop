# NOLA Co-op — Agent Guide

NOLA (*No One Left Alone*) is a native RE-UE4SS C++23 co-op mod (`main.dll`) for **S.T.A.L.K.E.R. 2: Heart of Chornobyl** (host-authoritative world, up to 5 players, per-player characters).

For full setup, environment variables, mod-author guides, and design notes, see [DEVELOPING.md](DEVELOPING.md), [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md), [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md), [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md), and [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md).

## Module Map & Link Boundaries

| Path | Boundary & Rules |
|---|---|
| `src/nola_*.h`, `src/*_logic.h`, `src/*_api.h` | Pure C++/STL helpers (`nola_seh.h` POD-only SEH, `nola_strmap.h`, `nola_parse.h`, `nola_tlv.h` NENV envelope codec, `nola_zlib.h` RFC 1950/1951 inflate, `s2m_console_logic.h`) and cross-TU contracts. **Must stay free of `<Unreal/...>` and `bchk::table()`** so offline test binaries compile standalone. |
| `src/s2r_*` | Transport layer (`MTU_SAFE=1150` UDP relay + 3-lane priority framing `P0/P1/P2` via `mc_tags` `slane` `0/1/2` + `T_HELLO`/`WireVersion` via `nola_hash.h`, Steam SDR shim `s2r_steam*`, GameThread `Rate::frame`-pumped EOS P2P/Lobby shim `s2r_eos*` with zero `std::thread`, quantized binary codec `s2r_bin.*`). Keep `<Unreal/...>` out of `s2r_*` (only `*_x0.cpp` glues to `x0`). |
| `src/s2x_*` | Runtime core (`s2x_ref`, `s2x_ue`, `s2x_flags`, `s2x_sched`, `s2x_io`, `s2x_log_sink.h`, `s2x_overlay_logic.h`, `s2x_modsub`, `s2x_modbus`, `s2x_istate*`, `s2x_ui*`, `s2x_hot*` + `HotSessionHandoff`, `s2x_buildchk*`, `s2x_data.rc`, `s2x_extern.h`). |
| `src/s2n_*` | Native EXE detours, direct memory access, A-Life NPC replication (`s2n_nat.cpp`, `s2n_ag.cpp`), AI/gait/weapon/b164 (`s2n_ai.cpp`, `*.inc`), and join/save pipeline (`s2n_join.cpp`, `s2n_save.cpp`). |
| `src/s2m_*` | Feature modules (`s2m_<domain>.cpp` + `*_x0.cpp` split). |
| `data/` | Canonical sorted TSVs embedded as RCDATA via `src/s2x_data.rc` (`flags.tsv`, `mc_tags.tsv`, `mod_meta.tsv`, `nola_runtime.tsv`, `nola_texts.tsv`, `s2u_*.tsv`) plus `hooks.tsv` / `buildchk.tsv`. Inspect files directly rather than assuming row counts. |
| `include/`, `tools/`, `tests/` | Public C mod API (`include/nola_mod_api.h`), build/patch CLIs (`tools/build.py`, `tools/gen_mod_patch.py`), `.cfg` generators (`tools/s2cfg.py`), validators (`tools/check_ci_data.py`, `tools/log_audit.py`), and offline test suites (`tests/suites.tsv`, `tests/baseline.tsv`). `tools/s2cfg.py`, `tools/gen_pak.py`, and `tools/mod_overlay.py` all parse `.cfg` with vanilla parity (`struct.begin`/`struct.end` nesting, `{bpatch}`/`{bskipref}`/`{refkey}`/`{refurl}`, `removenode`, `[*]`) and report a malformed file with `WARN <tool>: <path>:<line>: ...` on stderr (glued or stray `struct.end`, unclosed block at EOF) instead of silently guessing. |

## Critical Data, Wire & Hook Invariants

1. **Flags (`data/flags.tsv` & `flags.txt`)**: Single strictly ASCII-sorted 7-column TSV (`key, type, default, role_host, role_client, scope, hc`; empty role cells inherit `default`). `hc=1` drives host-to-client config propagation (`cleanHcVal()`). Both runtime `flags.txt` and `nola config set` accept only `[A-Za-z0-9._-,:]` (no `/`, `;`, or spaces). Transport auto-detects Steam (`steam_api64.dll`) / EOS (`EOSSDK-Win64-Shipping.dll`) with IP fallback — there is no `net` flag.
2. **Wire `#TAG` registration (`data/mc_tags.tsv`)**: Register every new `#TAG` in `data/mc_tags.tsv` (the single source of truth, read directly by `tools/s2fake/s2proto.py`) with `smodule, sfrom, sscope, srelay, srule, slane` (`slane` = `0` urgent control/audio e.g. `H`/`CK`/`CR`/`ND`/`TH`/`RVA`/`Dv`/`DB`, `1` normal gameplay, `2` bulk/vault e.g. `VA`/`VB`/`VS`; validate with `tools/check_ci_data.py`). Use `x0::own_tag` + `PARTV(...)` for symmetric peer broadcasts (`srelay=1`); `x0::own_tag_hub` is strictly for Host-only per-view unicast (`srelay=0`). Arch/spline anomalies travel on host-only `#AA` (`srelay=0`, `slane=1`, families `T`/`Q`/`S`/`L`/`M` keyed by class name), and a popped `ASoapBubbleAnomaly` rides `#AN` as `<seq>;<cls>;<key>;B`.
3. **EXE RVAs & hooks (`data/hooks.tsv`)**: Register every `Stalker2-Win64-Shipping.exe` RVA/pattern anchor in `data/hooks.tsv` (including prologue anchors like `0x6843842` heal handler and `0x2f1fcd2` `SaveLoadManager::EnqueueSaveWrite`) and regenerate `data/buildchk.tsv` + `src/s2x_buildchk_tab.inc` via `tools/gen_buildchk.py` (never hand-edit generated files). Detour function prologues only, and verify build stamp / prologue bytes first. Reflected state changes need no row: anomaly activation wake writes `PrimaryActorTick.TickInterval` through `SetActorTickInterval`, and SoapBubble pops come from Niagara `Explosion`/`Splash` component rising edges.
4. **Embedded RCDATA tables (`data/nola_runtime.tsv`)**: Every class-`a` row must match `src/s2x_data.rc` 1-to-1 (regenerate via `tools/gen_x0_data.py --rc`) and define a merge mode in `schema_for()` (`src/s2x_overlay_logic.h`; `mod_meta.tsv` uses `Mode::KeyedTsv, 2, false`; keep `flags.tsv`, `mc_tags.tsv`, and `nola_runtime.tsv` deny-listed). Read data via `x0::table`, `x0::data`, or `x0::data_tsv` — never raw bridge paths. Co-op host save metadata lives in single-envelope `SaveGamesNOLA\Host\NolaMeta\nola_<hguid>.sav` (atomic write via `0x2f1fcd2`, binary `nola_tlv.h` `NENV` framing). Detector prototypes re-declared as `{bpatch}` blocks inside third-party `~mods/*.pak` are read at runtime in UE5 mount order (`src/s2x_overlay_logic.h`, `src/s2m_items.*`): `ShowArtifactRadius`/`DetectorWorkRadius` from the outermost block win over `data/s2u_detector.tsv`, so a detector mod needs no `sync_modpack.py` pass.
5. **Localization (`data/nola_texts.tsv`)**: Put user-facing UI strings in `data/nola_texts.tsv` (17 languages), regenerate `src/s2m_text_tab.inc` via `tools/gen_texts.py`, and format with single-pass `nola_text::fmt()`.
6. **Logfmt (`<mod>.<event>`)**: Every log line must use canonical `[NOLA:<role>] [<DBG|WARN|ERR>] <mod>.<event> [k=v ...]` with unique keys and proper quoting (`x0::LogLevel`). Lint with `tools/log_audit.py --lint`; verify `.expect` baseline updates have zero unintended non-LOG diffs via `tools/verify_expect_diff.py`.
7. **NEVER re-sort `data/s2u_artspawn.tsv`**: Its 1-based row indices are the `#AL` wire keys and `art_taken.txt` persistence keys — always append new rows at the end.

## UE5 & STALKER 2 Runtime Safety Rules

1. **Audio muting & `K2_GetComponentsByClass`**: NEVER call `AkGameplayStatics::StopActor` (can lazily attach/crash in Wwise). Enumerate existing `/Script/AkAudio.AkComponent` components via `K2_GetComponentsByClass` and call `SetOutputBusVolume(0.0f)` + `Stop`. Always guard `K2_GetComponentsByClass` with `x0::class_is_a(x0::Ref::of(cls), L"ActorComponent")` before invoking.
2. **AI pausing**: NEVER call `BrainComponent::StopLogic` on AI controllers (leaves A-Life NPCs brain-dead). Use `Mesh->bPauseAnims = true` and **always** restore `bPauseAnims = false` on unhide, handoff, and puppet adopt.
3. **Anomaly bounds**: NEVER use `AActor::GetActorBounds` (VFX plumes inflate bounds). Inspect `UShapeComponent` subclasses (`USphereComponent`, `UCapsuleComponent`, `UBoxComponent`).
4. **Untrusted pointers**: NEVER dereference raw `UObject*` pointers directly — validate through `x0::Ref::of` / `x0::Ref::addr` (`FUObjectArray` slot/serial/dead checks) and read native structs inside SEH helpers.
5. **Property offsets & `FastFn` buffers**: Use `x0::field_off` on `UStruct`/`UScriptStruct` definitions and `x0::prop_off` on `UObject` instances. Never raw-write `RootComponent->RelativeLocation`. Allocate `>= 0x200` bytes for `K2_SetActorLocation*` stack buffers (`FHitResult` is `~304–320 B`) and guard `parmsSz <= sizeof(buf)`.
6. **`ProcessEvent` hooks & scheduler limits**: Global `RegisterProcessEventPreCallback` hooks fire off-thread — gate with lock-free `std::atomic<bool>` + `GetCurrentThreadId() == g_gameTid` + `thread_local` reentrancy guard, and set `bReadonly = false` when calling `PreventOriginalFunctionCall()`. Preserve `src/s2x_order.inc` order (`tests/x0`); `Rate::frame` tasks with `order < 0` (e.g. `worldAnomDrain`) run pre-`io` and can call `x0::io_urgent_p0()` (`drain_io_boundary()`, `slane=0` only) before `order >= 0` tasks. Keep `HotSessionHandoff` within Win32 env-var limits (`save_shadow_blob` writes large `Host.shadow`/`Host.world` TLV blobs to `bridge_dir()/hot_shadow.bin`). Cap `s2n_nat.cpp` `CpSnap`/`NwSnap` dirty-skip throttles at `<= 200 ms` (readers drop snapshots after `1000 ms`).
7. **`Stalker2PerfFix` coexistence**: Never add PerfFix EXE RVAs/hooks; `perfcvar` yields automatically when `version.dll` + `Stalker2PerfFix.ini`/`.log` are present.

## C++, Toolchain, Concurrency & Hot-Reload Boundaries

1. **C++23 toolchain & PCH (`src/CMakeLists.txt`, `src/nola_pch.h`, `tests/_cl_test.cmd`)**: Both `NolaNative.dll` (`cxx_std_23`, `NOLA_PCH`, `WIN32_LEAN_AND_MEAN`, `NOMINMAX`, `/Zc:__cplusplus`, `/w14477`) and offline tests compile with `/utf-8 /std:c++latest`.
   - `tools/build.py --fast` uses Ninja + `lld-link` and forces `-DNOLA_LTO=OFF` (because `lld-link` rejects MSVC `/GL` bitcode); use `--release` / `nola_dist` for LTO shipping builds.
   - In `src/nola_pch.h`, `<winsock2.h>` / `<ws2tcpip.h>` must stay **before** `<Windows.h>`, `#undef AI_ALL` is kept for `s2m_pop.cpp`, and `<Windows.h>` `near`/`far` macros stay intact (`<winsock2.h>` uses `FAR`) — use non-colliding local identifiers like `nearR`/`farR`.
   - **`/Zc:preprocessor` macro parameter hazard**: Never name a macro parameter `d` if the macro body invokes `.d()` (`NAT_FD`, `FL`, etc.).
2. **MSVC `/EHsc` C2712 & SEH isolation**: `__try`/`__except` cannot coexist with C++ destructors. Use `__declspec(noinline)` POD-only helpers in `src/nola_seh.h` (`rd_seh`, `wr_seh`, `rd_val<T>`, `wr_val<T>`).
3. **Standalone test stubs & namespaces**: Keep `#pragma comment(linker, "/alternatename:...")` inside `.cpp` files only, keep UE code under `#ifndef S2*_TEST` guards, keep `FlagEnt` copy-assignable (`tests/fuzz`), and keep offline `x0`/Flag stubs (`tests/common/x0_stub.h`, `tests/damage/test_damage.cpp`, `tests/net/glue_test.cpp`, `tests/steam/glue_steam_test.cpp`) in sync when `x0` interfaces change.
4. **Hot-reload static audit (`tests/hot/coverage.py`) & Lua/SDK v2 seams**: Keep `x0::hot::cb(` within 40 chars before `Hook::Register*Callback(`, `x0::hot::ufn(` within 60 chars before `RegisterHook(`, `x0::hot::on_shutdown(` within 15 lines of `VirtualProtect`/`WriteProcessMemory`, track every `Detour` (`DetourHandle::is_hooked()` must stay non-const for `PLH::IHook::isHooked()`), register all threads / `CreateThreadpool*` sites, and **never call `->unHook()` directly inside `x0::hot::on_shutdown`** (set the atomic shutting-down flag and let `shutdown_all()` → `unhook_safe()` unhook).
   - **RE-UE4SS Lua & `LuaRec` (`src/dllmain.cpp`, `src/s2x_hot.cpp`, `src/s2x_lua.cpp`)**: `on_lua_start`/`on_lua_stop` use the 5-arg signature with `LuaMadeSimple::Lua *hook_lua` (guard `if (hook_lua)` and dedupe/untrack by `get_lua_state()`). NEVER call `LuaMadeSimple::Lua::get_string()` (it invokes `lua_remove` and shifts stack args); read args directly via `lua_State *L = lua.get_lua_state()` + `lua_tolstring` without popping, and keep Lua mod API functions thread-safe (`nola_mod_poll` pull queue instead of `lua_pcall`).
   - **Mod SDK v2 (`src/s2x_modbus.*`, `include/nola_mod_api.h`, `src/s2x_modsub.cpp`)**: `nola_get_mod_api_v1()` returns an immortal process-wide `NolaModApiHub` (`NOLA_MOD_API_PTR` env var) whose `active_impl` swaps atomically across hot-reloads while preserving C callbacks. `#XM` (`srelay=1`, `slane=2`) uses Base64URL payloads, a `~1.5 s` / `<=750 B` sliding TX window, `(sender_pid, seq)` RX dedupe, `4096 B/s` token buckets, and 4-byte `"NKV\x01"` sentinels in `nola_<hguid>.sav`. `s2x_modsub::dispatch_mod_event` marshals to GameThread and checks `GetFunctionByNameInChain(STR("OnNolaModEvent")) != nullptr` across all live `ModWorldSubsystem` instances before `x0::Call`. `src/s2x_overlay_logic.h` accepts ZoneKit `(?:stalker2/)?mods/<plugin>/content/gamelite/modgamedata/<mod>/nola/<file>`.
5. **Lock orders & non-blocking watchdogs**:
   - In `src/s2m_vault.cpp`, lock order is strictly `CM.ioMu -> CM.mu` (including `!CM.accepting` post-shutdown direct I/O fallbacks).
   - Watchdog callbacks (`src/s2x_lua.cpp`) must use non-blocking `in::try_flush_ue4ss_log_sink("watchdog")` (`try_to_lock`) rather than taking `sendMu_` directly.
6. **PowerShell 5.1 & ad-hoc checks**: PowerShell 5.1 has no `&&`/`||` (use `;` + `$LASTEXITCODE`). For ad-hoc syntax checks use `cmd /c "call tests\_vsenv.cmd && cl /nologo /utf-8 /std:c++latest /EHsc /Zs /W3 /Isrc ..."`, and always pass `/Fo`/`/Fe` under `tests/<suite>/out/` or `%TEMP%` (never repo root).

#### C++23 Touch-As-You-Edit & Do-Not-Adopt Policy
- **Prefer when editing:** `nola::StrMap<V>` / `StrSet` / `WStrMap<V>` / `WStrSet` (`src/nola_strmap.h`, `find` + `emplace`, never `m[sv]`), `src/nola_parse.h` (`std::from_chars`-based `parse_i64`/`parse_i32`/`parse_f64`, never `std::sto*`), `starts_with`/`ends_with`/`contains`, `std::clamp`, `std::span<const uint8_t>`, `std::scoped_lock`, `std::to_underlying`/`std::unreachable`/`std::bit_cast` (aligned scalars only).
- **Do-Not-Adopt ban list:**
  1. `<format>` / `<print>` (header/preproc bloat + exception codegen breaks `/EHsc` SEH `C2712`; use `snprintf` + `/w14477`).
  2. `std::jthread` (bypasses `tests/hot/coverage.py` + deadlocks Windows Loader Lock during `DLL_PROCESS_DETACH`).
  3. C++20/23 Modules (`import std;`, `.ixx`).
  4. `std::flat_map` / `std::flat_set` (absent on `windows-2022` CI) & hot-loop `<ranges>`.
  5. `<stacktrace>` at runtime (`dbghelp` game-thread stalls; use Flight Recorder `src/s2x_fr.cpp`).

## Git, Formatting & Verification Commands

- **Git hygiene:** Squash into logical commits (`feat:`, `fix:`, `refactor:`, `docs:`, `chore:`); isolate bulk formatting (`.git-blame-ignore-revs`) and pure refactors from functional fixes.
- **Freestanding repo text (all tracked text):** Code comments, docs, test assertion labels, and commit messages must read on their own inside the shipped repo. Forbid references to local, unshipped planning state (hidden assistant/tool state folders, session scratch or model-note directories), machine hostnames, and ephemeral round/review/guardrail tags; describe the invariant, engine behavior, or symptom directly in plain technical terms.
- **Format & lint:** C/C++ uses `.clang-format` (`clang-format --dry-run --Werror`; `.clang-format-ignore` skips the 9 generated table `.inc` files, so hand-written `.inc` shards are formatted like any other source); Python uses stock Ruff (`uvx ruff check --isolated`, `uvx ruff format --isolated --check`, Python 3.11+ stdlib compatible).

```powershell
# Static data, localization, hot-reload & logfmt checks
uv run --no-project python -I tools\check_ci_data.py
uv run --no-project python -I tools\log_audit.py --self-test
uv run --no-project python -I tests\hot\coverage.py

# Fast dev build (Ninja + lld-link + NOLA_LTO=OFF) and offline test runner
python tools/build.py --re-ue4ss <re_ue4ss_dir> --fast
powershell -NoProfile -ExecutionPolicy Bypass -File tools\run_tests.ps1 --all --jobs 8
```
