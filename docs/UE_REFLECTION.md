# UE5 Reflection & MSVC (`vcvars64`) Contributor Guide

[← Back to DEVELOPING.md](../DEVELOPING.md) · [AGENTS.md](../AGENTS.md) · [DATA_DESIGN.md](DATA_DESIGN.md)

This guide documents two core engineering workflows used throughout NOLA:
1. **UE5 Reflection via `x0` / RE-UE4SS** — how to inspect and drive S.T.A.L.K.E.R. 2 actors, components, properties, and UFunctions safely with zero EXE offsets.
2. **MSVC / `vcvars64.bat` Tooling** — how to invoke `cl.exe`, `rc.exe`, `dumpbin.exe`, CMake, and standalone offline test binaries cleanly from Windows shells without hard-coding Visual Studio paths.

---

## Part 1: UE5 Reflection Methodology

### 1.1 The 3-Tier Access Ladder

Always pick the lowest-fragility mechanism that can actually read the data you need:

| Tier | Mechanism | Patch Resilience | Use When |
|---|---|---|---|
| **1 (Preferred)** | Pure `x0::*` UE reflection (`src/s2x_ref.cpp`) | **Highest** (0 EXE RVAs) | Target is a live `UObject` / `AActor` / `UActorComponent` exposing reflected `UPROPERTY` fields, `UFunction`s, or `UClass` metadata (e.g. `find_brk_event`, `anom_shape_bounds`, `K2_GetComponentsByClass`, `DoorView`). |
| **2** | `.cfg`-generated static TSVs (`tools/s2cfg.py` → `data/*.tsv`) | **High** (0 EXE RVAs; regenerated in seconds) | Data is offline/unloaded (World Partition streamed-out triggers, pre-dialog vendor checks, raw `.sav` splicing, multi-hop quest graphs) or lives only in non-reflected GSC prototype `.cfg`s. See [DATA_DESIGN.md](DATA_DESIGN.md). |
| **3 (Last resort)** | Native EXE hooks / struct offsets (`src/s2n_*`, `s2x_istate_nat.cpp`) | **Fragile** (breaks on `.exe` updates) | Runtime state lives strictly inside non-reflected GSC C++ managers (`ScenarioManager`, `TriggerManager`, item pool `0xa74b120`, `UAISwarmComponent::SimulatePart2`). **Every RVA must be registered in `data/buildchk.tsv`** and regenerated into `src/s2x_buildchk_tab.inc`. Locate and verify anchors with `uv run tools/s2_re.py`: `pdata <rva>` (`.pdata` bounds), `disasm <rva>`, `pro <rva>` (unique prologue AOB for `data/hooks.tsv`), `ufunc <Name>` (which pointer is the `exec` thunk vs `Z_Construct_UFunction_*`), `rtti <ClassRegex>`, `xref <rva>`, `writes <disp[,disp...]> [--callee <rva>]` (disp8 and disp32 store sites in `.pdata` functions and leaf functions, scanned in parallel; `--callee` needs Capstone), and `port-hooks --new-exe <new> [--old-exe <old>]` after a game patch (dry run; `--old-exe` is optional and adds the old-build uniqueness check; `--write` updates `data/hooks.tsv` and `data/buildchk.tsv`). Ghidra 12.2+ (JDK 25+) is only for native C pseudocode (`DecompDump.java`) and SDK struct propagation (`ApplySdk.java`). |

#### Static RE & Engine Introspection Traps
- **UE5 `/GR-` RTTI limit**: `Stalker2-Win64-Shipping.exe` builds `UObject`/`AActor` with `/GR-` (~776 `.?AV`/`.?AU` entries total: GSC `U*Manager` singletons + STL/third-party only). Do not expect `s2_re.py rtti` to find `AActor` or `UAnimInstance` vtables.
- **Zero PE base relocs in `.text` & immediate RIP-rel addressing**: Every `??` wildcard in `data/hooks.tsv` `.text` patterns is an x64 RIP-relative `disp32` or relative branch/call `imm8`/`imm32`, never a PE `.reloc`. For immediate-operand RIP-relative instructions (e.g. `cmp [rip+disp32], imm8`), `RIP_next = disp_end + imm_size`, not `disp_end`.
- **Modded UE 5.5 != stock Epic UE 5.5**: Use Epic 5.5 source for architectural orientation only — GSC heavily customized `SaveLoadManager`, `FText`, A-Life/`GSCNavigation`, and prototype `.cfg` loaders (bypassing `UDataTable`). Always verify offsets and signatures against live reflection or the shipping EXE.
- **`writes` also scans leaf functions**: x64 leaves have no `.pdata` row, so `s2_re.py writes` decodes each `.pdata` function linearly and also every non-padding island between `.pdata` functions. A run of four or more `0xCC` bytes ends an island, and `0xCC`/`0x90`/`0x00` bytes at an island's edges are trimmed. On `Stalker2-Win64-Shipping.exe`, `writes 0x44` gains 324 store sites (for example `0xe88c6`, `0x1d372f`, `0x49e12`) and loses none; the span build takes about 0.4 s and the scan about 5 s with `--jobs 8`. Gap islands also decode non-code bytes, so the undecodable count is high (about 56k bytes for `0x44`) and that is expected. A hit in a `.pdata` function prints `in 0x<begin>`; a leaf hit prints `in leaf`. The default scan uses the stdlib decoder and runs under `python -I`; only `--callee` imports Capstone.

---

### 1.2 Core `x0` Reflection API (`src/s2x.h`, `src/s2x_ref.cpp`)

Never store or dereference raw `UObject*` pointers across ticks. Always go through `x0::Ref`:

```cpp
// Safe handles (verified via SEH GetInternalIndex + FUObjectArray slot/serial/dead-flags)
x0::Ref r = x0::Ref::of(rawUObjectPtr);   // or x0::Ref::addr(uint64Address)
if (!r.valid()) return;                    // also: if (!r) return;
uint64_t a = r.address();
```

#### Actor, Component & Singleton Discovery
```cpp
// All loaded instances of a class (optional ttl_s caches the scan; avoid hot unthrottled scans)
std::vector<x0::Ref> doors = x0::all_of(L"DoorView", 1.0);
x0::Ref pc   = x0::first_of(L"PlayerController");
x0::Ref med  = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
x0::Ref ksl  = x0::find_path(L"/Script/Engine.Default__KismetSystemLibrary");

// Type checks & naming (is_a walks GetSuperStruct() and caches per UClass*)
if (x0::is_a(actor, L"BP_Trap_Grenade_C")) return;
std::string cls  = x0::class_name(actor);  // e.g. "BP_Padlock_Prototype_01_C"
std::string name = x0::obj_name(actor);    // instance name
std::string full = x0::full_name(actor);
```

#### Enumerating Components (`K2_GetComponentsByClass`)
Use `K2_GetComponentsByClass` instead of guessing component property names when a class can hold multiple components (audio, shapes, meshes). **Guardrail:** `ComponentClass` MUST be a `UActorComponent` subclass (`x0::class_is_a(cls, L"ActorComponent")` — passing an `AActor` class like `DeadBody` is invalid and rejected by `comps_of` in `src/s2n_nat_client.cpp`):
```cpp
x0::Ref cls = x0::find_path(L"/Script/Engine.SphereComponent");
x0::Call c(actor, L"K2_GetComponentsByClass");
c.o(L"ComponentClass", cls);
if (c.run())
{
    // rarr() copies UObject* elements into x0::Ref and frees UE's returned TArray buffer via FMemory::Free
    for (const x0::Ref& comp : c.rarr())
    {
        if (!comp.valid()) continue;
        double rad = x0::call_d(comp, L"GetScaledSphereRadius", 0.0);
    }
}
```

#### Property Reads & Writes (Dotted Paths)
`x0::prop<T>` and `x0::prop_set<T>` walk `UStruct::ForEachProperty()` across `GetSuperStruct()`, cache the resolved `FProperty*` per `UStruct*`, and support nested struct/object paths:
```cpp
bool broken = false;
x0::prop<bool>(actor, "bBroken", broken);

x0::Ref mesh;
if (x0::prop<x0::Ref>(pawn, "Mesh", mesh) && mesh.valid())
    x0::prop_set<bool>(mesh, "bPauseAnims", true);

// Low-level offset inspection (cached):
int64_t off = x0::prop_off(actor, "Guid.A");
```

#### UFunction Invocation (`x0::Call`)
`x0::Call` resolves `GetFunctionByNameInChain` (cached per `UClass*`), allocates a zero-initialized `alignas(16) uint8_t buf_[0x600]`, packs named parameters, runs `ProcessEvent`, and reads outputs:
```cpp
x0::Call c(ksl, L"LineTraceSingle");
c.o(L"WorldContextObject", ctx)
 .v(L"Start", startPos)
 .v(L"End", endPos)
 .i(L"TraceChannel", 0)
 .b(L"bTraceComplex", false)
 .i(L"DrawDebugType", 0)
 .b(L"bIgnoreSelf", true)
 .f(L"DrawTime", 0.f);
if (c.run() && c.rb())
{
    x0::Vec3 impact;
    c.rv(impact, L"OutHit.ImpactPoint");
}
```
Available builders: `.i()`, `.f()`, `.d()`, `.b()`, `.o()`, `.n()` (`FName`), `.v()` (`Vec3`), `.r()` (`Rot`), `.s()` (`FString`, automatically freed in `~Call()`), `.raw()`, `.xf()`.
Return/out-param readers: `rb()`, `ri()`, `rf()`, `rd()`, `ro()`, `rv()`, `rr()`, `rs()`, `rarr()`, `rraw()`, `rn()`.
Zero-arg shortcuts: `x0::call0`, `x0::call_b`, `x0::call_d`, `x0::call_o`, `x0::call_v`.

---

### 1.3 Dynamic `UClass` / `UFunction` Introspection (Pattern & Traps)

When replacing a static class-to-callback table (as done for `s2u_lockbrk.tsv` in `x0::find_brk_event`, `src/s2x_ref.cpp`):

1. **Iterate the inheritance chain via `ForEachFunctionInChain()`**:
   ```cpp
   UClass* c = o->GetClassPrivate();
   for (UFunction* f : c->ForEachFunctionInChain()) { ... }
   ```
2. **Validate parameters BEFORE invoking with zeroed `x0::Call` buffers**:
   - `x0::Call` accepts any `UFunction` with `0 <= f->GetPropertiesSize() <= 0x600` and zero-fills `buf_`.
   - Zero-filling is safe for POD/pointer parameters (e.g. `BP_Wire_C`'s `SignalReceiverComponentReceiveSignature__DelegateSignature` takes an 8-byte `UObject* DataObject` — checking `GetPropertiesSize() == 0` would falsely reject it!).
   - Zero-filling is **unsafe** for non-POD containers (`FString`, `TArray`, `TMap`, `FSet`, `FText`).
   - **UE4SS header trap**: `CastField<FStrProperty>(p)` fails MSVC concept compilation in `s2x_ref.cpp` because `FStrProperty`/`FArrayProperty`/`FMapProperty`/`FSetProperty` are forward-declared in `<Unreal/CoreUObject/UObject/UnrealType.hpp>`. Instead, inspect the property's class name directly (the exact idiom used by `prop_kind` in `src/s2x_ref.cpp`):
     ```cpp
     for (FProperty* p : f->ForEachProperty())
     {
         if (!p || !(p->GetPropertyFlags() & CPF_Parm)) continue;
         std::wstring pcn(p->GetClass().GetFName().ToString());
         if (pcn == L"StrProperty" || pcn == L"ArrayProperty" ||
             pcn == L"MapProperty" || pcn == L"SetProperty" || pcn == L"TextProperty")
             return false;
     }
     ```
3. **Guard against dangerous delegate matches**: Reflection finds *every* class implementing a pattern — always verify whether subclasses have destructive handlers (e.g. `BP_Trap_Grenade_C` and `BP_Trap_Shotgun_C` also bind `OnDamageAccumulated`; invoking it remotely detonates traps instead of disarming them).

---

### 1.4 GC, Threading, Caching & SEH Rules

- **Game thread only**: Never call `x0::all_of`, `x0::prop`, `x0::Call`, or `ProcessEvent` from background worker threads (relay, save `HostWorker`, scan threads). Guard entry points with `x0::on_game_thread()` and marshal callbacks back via `x0::post(...)`.
- **`ProcessEvent` pre-callbacks**: Global `RegisterProcessEventPreCallback` hooks fire off-thread — gate with lock-free `std::atomic<bool>` + `GetCurrentThreadId() == g_gameTid` + `thread_local` reentrancy guard, and set `bReadonly = false` when calling `PreventOriginalFunctionCall()`.
- **Property offsets & `FastFn` buffers**: Use `x0::field_off` on `UStruct`/`UScriptStruct` definitions and `x0::prop_off` on `UObject` instances. Never raw-write `RootComponent->RelativeLocation`. Allocate `>= 0x200` bytes for `K2_SetActorLocation*` stack buffers (`FHitResult` is `~304–320 B`) and guard `parmsSz <= sizeof(buf)`.
- **Audio, AI, interaction, trace & widget invariants**:
  - **Audio muting**: NEVER call `AkGameplayStatics::StopActor` (can lazily attach/crash in Wwise). Enumerate existing `/Script/AkAudio.AkComponent` components via `K2_GetComponentsByClass` and call `SetOutputBusVolume(0.0f)` + `Stop`.
  - **AI pausing**: NEVER call `BrainComponent::StopLogic` on AI controllers (leaves A-Life NPCs brain-dead). Use `Mesh->bPauseAnims = true` and always restore `bPauseAnims = false` on unhide, handoff, and puppet adopt.
  - **Corpse interactions**: Activate `UDeadBody` (Search) ahead of `UDeadBodyHoldComponent` (`(Hold) Pick up`, never `UNPCComponent`), using `pure::interPlan()` (`src/s2m_items_internal.h`).
  - **`LineTraceSingleForObjects`**: `EObjectTypeQuery` is 0-indexed (`{0, 1}` = WorldStatic/WorldDynamic; Pawn excluded).
  - **Bink `PlayVideo` widgets**: For `W_PlayVideo_C`/`PlayVideoWidget`/`VideoWidget`, require `IsInViewport() && IsVisible()` (`solo::video_widget_on()`) so collapsed pooled widgets never stall scene close.
- **Hot-reload static audit (`tests/hot/coverage.py`) & RE-UE4SS Lua seams**:
  - Keep `x0::hot::cb(` within 40 chars before `Hook::Register*Callback(`, `x0::hot::ufn(` within 60 chars before `RegisterHook(`, and `x0::hot::on_shutdown(` within 15 lines of `VirtualProtect`/`WriteProcessMemory`. Track every `Detour` (`DetourHandle::is_hooked()` must stay non-const for `PLH::IHook::isHooked()`), register all threads / `CreateThreadpool*` sites, and **never call `->unHook()` directly inside `x0::hot::on_shutdown`** (set the atomic shutting-down flag and let `shutdown_all()` → `unhook_safe()` unhook).
  - In `src/dllmain.cpp`, `src/s2x_hot.cpp`, and `src/s2x_lua.cpp`, `on_lua_start`/`on_lua_stop` use the 5-arg signature with `LuaMadeSimple::Lua *hook_lua` (guard `if (hook_lua)` and dedupe/untrack by `get_lua_state()`). NEVER call `LuaMadeSimple::Lua::get_string()` (it invokes `lua_remove` and shifts stack args); read args directly via `lua_State *L = lua.get_lua_state()` + `lua_tolstring` without popping, and keep Lua mod API functions thread-safe (`nola_mod_poll` pull queue instead of `lua_pcall`).
- **`x0::TextKeep` ownership (`src/s2x.h`, `src/s2x_ui.cpp`)**: `x0::TextKeep` is an opaque `0x30`-byte handle whose rule-of-5 copy/move/destructor delegate to `FText::StealFromBuffer` and `FText::ValueOpsProperty->CopyCompleteValue` inside `s2x_ui.cpp` (keeping `<Unreal/FText.hpp>` out of `s2x.h`). Never `memcpy` a `TextKeep` raw or overwrite `.b` without `text_keep`/`~TextKeep` releasing the engine refcount.
- **Invalidate `UClass*` / `UStruct*` caches on map change**: Clear per-class reflection caches inside `clear_caches()` (triggered when `x0::local_world_epoch()` increments) so unloaded Blueprint `UClass*` pointers can never alias freshly allocated classes after GC.
- **SEH leaf helpers only**: MSVC `/EHsc` forbids C++ objects with destructors (`std::string`, `std::vector`) inside `__try`/`__except` (`C2712`). Keep SEH reads in `__declspec(noinline)` POD-only leaf helpers (`src/nola_seh.h`: `rd_seh`, `wr_seh`, `rd_val<T>`, `wr_val<T>`, `ctListSeh`, `invReadableSeh`).
- **MSVC 32-bit `long` clamp trap**: On Windows, `std::lround` returns 32-bit `long`. Always clamp as `double` **before** calling `std::lround` (`(int)std::lround(std::clamp(v, 50.0, 1200.0))`) so huge floats cannot overflow to `LONG_MIN`.
- **Verify reflection assumptions against the live game**: Never assume a UE property exists or has a convenient type without verifying in-game or in `tests/callcheck/CALLS.tsv`:
  - `CppMediator::GetPrototypeID(Actor)` returns an `int32_t` hash, **not** an `FString` SID.
  - `Guid.A/B/C/D` exists on `InteractableObject` / `PlayerStash`, **not** on `BP_AI_Human_C` (`DeadBody`).
  - `CharacterMovement->MaxWalkSpeed` is a single mutable current-speed float (overwritten by NOLA every tick), **not** static `{walk, run, sprint}` gait thresholds.
  - `AActor::GetActorBounds` includes Niagara VFX plumes (useless for anomaly trigger cylinders — use `UShapeComponent`).

---

## Part 2: MSVC Toolchain & `vcvars64.bat` Workflow

### 2.1 Why `vcvars64.bat` Is Required

Windows PowerShell and standard `cmd.exe` terminals do **not** put MSVC on `PATH` or populate `INCLUDE` / `LIB` / Windows SDK variables by default. Running `vcvars64.bat` initializes the x64 native build environment for:
- `cl.exe` (MSVC C++23 compiler)
- `link.exe` / `lib.exe` (linker & librarian)
- `rc.exe` (Win32 resource compiler for `src/s2x_data.rc` embedded RCDATA tables)
- `dumpbin.exe` (PE export/import/section inspection)
- `cmake` / `ninja` / `msbuild`

### 2.2 Portable Discovery via `tests/test_build.py`

Never hard-code `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\...` in new scripts — contributors use different editions (Community, Professional, Enterprise, BuildTools) and newer Visual Studio releases (VS 2022 / VS 18).

Use the Python driver [`tests/test_build.py`](../tests/test_build.py). It queries `vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64` first and falls back across known install roots (the same lookup as `tools/build.py`), then captures `vcvars64.bat` into the environment of every Ninja compile step. Offline C++ test programs are declared as Ninja targets there; no `.bat` or `.cmd` wrapper remains under `tests/`.

```powershell
uv run --no-project python -I tests\test_build.py --build <target>
```

### 2.3 Critical PowerShell Gotcha (Environment Persistence)

Running `cmd /c "call vcvars64.bat"` in PowerShell **discards** all environment variables as soon as `cmd.exe` exits — the next command in PowerShell will still fail with `'cl' is not recognized`.

Always chain the environment setup and the compiler/tool invocation inside **one** `cmd /c` call:

```powershell
# <vcvars64.bat> is the path found by the vswhere lookup in tests/test_build.py (section 2.2).
# Compile and run a single offline C++ test cleanly from PowerShell 5.1:
uv run --no-project python -I tests\run_tests.py --only wsplice_unit

# Syntax/compile-check a single pure logic header or standalone test without a full DLL build:
cmd /c "call <vcvars64.bat> && cl /nologo /utf-8 /EHsc /std:c++latest /Zs /W3 /Isrc src\s2r_budget_logic.h"

# Inspect PE exports or delay-load imports (e.g. verifying AK::SoundEngine::PostEvent or steam_api64):
cmd /c "call <vcvars64.bat> && dumpbin /exports Stalker2-Win64-Shipping.exe | findstr PostEvent"
cmd /c "call <vcvars64.bat> && dumpbin /imports NolaNative.dll | findstr /i steam"
```

### 2.4 Full DLL & Fast Incremental Builds

All DLL builds go through the unified portable `tools/build.py` CLI (auto-discovering MSVC via `vswhere.exe` and reading optional env vars `NOLA_RE_UE4SS_DIR`, `NOLA_GIT_SSH=1`, `NOLA_CMAKE_ARGS`, `NOLA_SCCACHE`, `NOLA_SCCACHE_DIR`, `NOLA_LINKER`, `NOLA_FAST_LINK`; pass mod/game paths via CLI flags `--mods-dir`, `--mod-quests`, `--game-dir`):

| Workflow | Command | Notes |
|---|---|---|
| **Toolchain preflight** | `python tools/build.py --check-env` | Verifies MSVC, CMake, Ninja, Rust, and RE-UE4SS paths without building (use `--dry-run` to preview commands). |
| **Standard full build** | `python tools/build.py` | Compiles RE-UE4SS + `NolaNative.dll` (`Game__Shipping__Win64`). Supports `--re-ue4ss`, `--cppbuild-dir`, `--build-dir`, `--target`. |
| **Prebuild RE-UE4SS cache** | `python tools/build.py --cache-ue4ss <cache_dir>` | Builds cached RE-UE4SS static `.lib`s once for fast incremental linking. |
| **Fast incremental build** | `python tools/build.py --fast <cppbuild_dir> <ue4ss_build_dir>` | Ninja + `sccache` + prebuilt RE-UE4SS `.lib` cache; links only `NolaNative.dll` in seconds. |
| **Cached VS build** | `python tools/build.py --cached <cppbuild_dir> <cache_dir>` | VS build reusing cached RE-UE4SS Output `.lib`s without rebuilding project references. |
| **Baked mod-integrated build** | `python tools/build.py --mods-dir <~mods> [--mod-quests ...]` | Runs mod overlay into build dir and embeds modded tables into `NolaNative.dll`. |
| **Offline test suite** | `powershell -File tools\run_tests.ps1 --all --jobs 4` | Builds the C++ test targets from the Ninja graph in `tests/test_build.py` (output in `tests/.build/`) and runs the suites in `tests/suites.tsv`. |
| **CI data & logfmt checks** | `uv run --no-project python -I tools\check_ci_data.py` | Validates `flags.tsv`, `s2u_artspawn.tsv`, `s2x_data.rc`, `nola_texts.tsv`, and `.expect` logfmt. |

### 2.5 Common MSVC Build Pitfalls in NOLA

1. **`/std:c++latest` (never literal `/std:c++23`)**: Local VS 18 (MSVC 19.52+) accepts `/std:c++23`, but GitHub `windows-2022` CI runs VS 2022 19.4x where literal `/std:c++23` emits `D9002` and silently falls back to C++14. Always pass `/std:c++latest`.
2. **Build-step `cl` error masking & `extern "C"` ABI drift**:
   - Every compile step in the `tests/test_build.py` Ninja graph must stop on a nonzero `cl` exit; without that, a failed compile silently runs a stale `tests\.build\test_*.exe` and the suite exits `0`.
   - Always declare every `extern "C"` symbol in a shared `*_api.h` / `s2x_extern.h` and `#include` it in both the defining `.cpp` and every caller. `extern "C"` disables C++ name mangling, so hand-redeclared parameter drift links silently with UB.
3. **`src/nola_pch.h` & `<windows.h>` macro collisions**:
   - `<winsock2.h>` / `<ws2tcpip.h>` must stay **before** `<Windows.h>`, `WIN32_LEAN_AND_MEAN` and `NOMINMAX` stay defined before `<Windows.h>`, and `#undef AI_ALL` is kept for `s2m_pop.cpp`.
   - Windows headers define `#define near` and `#define far` (empty legacy 16-bit macros needed by `<winsock2.h>` `FAR`), which break local variables or struct fields named `near` / `far` (as happened in `src/s2m_throw.cpp`) — use non-colliding identifiers like `nearR`/`farR` or include pure `*_logic.h` headers before `<Windows.h>`.
   - **`/Zc:preprocessor` macro parameter hazard**: Never name a macro parameter `d` if the macro body invokes `.d()` (`NAT_FD`, `FL`, etc.).
   - Keep `/Zc:__cplusplus` and `/w14477` clean, and avoid the C++23 Do-Not-Adopt ban list: `<format>`/`<print>` (breaks `/EHsc` SEH `C2712`; use `snprintf` + `/w14477`), `std::jthread` (bypasses `tests/hot/coverage.py` + Loader Lock deadlock on `DLL_PROCESS_DETACH`), C++20/23 Modules (`.ixx`), `std::flat_map`/`std::flat_set` (absent on `windows-2022` CI) & hot-loop `<ranges>`, and runtime `<stacktrace>` (`dbghelp` game-thread stalls; use Flight Recorder `src/s2x_fr.cpp`).
4. **`RCDATA` table dependency tracking**:
   - `src/CMakeLists.txt` parses `src/s2x_data.rc` at configure time to register `OBJECT_DEPENDS` on every embedded `data/*` file. If you add/remove a file in `data/`, update `src/s2x_data.rc` (via `tools/gen_x0_data.py --rc`) so CMake reconfigures and re-embeds resources.
5. **PowerShell 5.1 command chaining**:
   - Windows ships PowerShell 5.1 by default, which does **not** support `&&` or `||` outside `cmd /c "..."`. Use `;` and check `$LASTEXITCODE` in PowerShell scripts.
