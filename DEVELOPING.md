# Developing NOLA

[← Back to the overview](README.md)

For module boundaries, contributor invariants and sharp edges, read [AGENTS.md](AGENTS.md).

## Requirements

- Windows 10/11 x64 and your own copy of S.T.A.L.K.E.R. 2 on Steam (game build 26123434).
- Visual Studio 2022 Build Tools (MSVC, CMake, Ninja) and Rust stable (MSVC toolchain), both needed by RE-UE4SS.
- A [RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) checkout (tested at `5e62799`).
- [uv](https://docs.astral.sh/uv/) for the Python tools and tests, Node.js 20+ for the RE helper scripts.

## Folder setup

Several scripts still use the original dev machine's absolute paths. The easiest fix is to create these junctions (run in an admin `cmd`), or change the paths in the scripts:

| Expected path | Point it at |
|---|---|
| `D:\modding\cpp\S2CoopPort` | this checkout |
| `D:\modding\cpp\RE-UE4SS` | your RE-UE4SS checkout (used by `cppbuild/CMakeLists.txt`) |
| `<game>\ModWork` | `modwork\` in this checkout |

```
mklink /J D:\modding\cpp\S2CoopPort <this checkout>
mklink /J D:\modding\cpp\RE-UE4SS <your RE-UE4SS checkout>
mklink /J "<game>\ModWork" <this checkout>\modwork
```

Pull requests that replace a hard-coded path with a relative one are welcome.

## Build the DLL

```
cppbuild\build.bat
```

The output is `cppbuild\Output\NolaNative\Game__Shipping__Win64\NolaNative.dll` (staged as `main.dll` in the drop-in `Stalker2\` layout). All features ship in a single unified GPLv3 build with developer/diagnostic tools safe-off by default (`flightrec=0`, `hotreload=0`, `devinv=0`, `devwh=0`).

## Automated game-patch refresh & drop-in packaging

When S.T.A.L.K.E.R. 2 updates, the CMake/Python tooling can regenerate tables, verify UE4SS EXE signatures, rebuild the pak, and stage a drop-in `Stalker2\` folder + zip:

- `tools\refresh_gamedata.py` — bootstraps `repak` via `cargo`, unpacks `GameData/**/*.cfg.bin` from `<STALKER2_DIR>\Stalker2\Content\Paks\pakchunk*.pak`, decodes `.cfg.bin` → plain `.cfg` via `tools\bin2cfg.py`, and runs the `.cfg`-driven `tools\gen_*.py` scripts + `gen_x0_data.py --rc`. Pass `--mods-dir <~mods>` and `--out-data <dir>` to overlay third-party mod `.pak`s (via `tools\mod_overlay.py`, supporting `{bpatch}`, `{bskipref}`, `{refkey}`, `removenode`, `[*]`, `.cfg_patch*`, and UE5 `_P.pak` load order) without mutating tracked `data/`.
- `tools\check_exe_sigs.py` — statically scans all 6 `UE4SS_Signatures\*.lua` AOB patterns against `Stalker2-Win64-Shipping.exe` before launch.
- `tools\gen_pak.py` — regenerates `zzzzzz_Nola_P.pak` (combining `paksrc\static\` and generated `QuestNodePrototypes\zzzzzz_S2*` `.cfg` files) and packs it with `repak pack --version V3`. Brand-new modded utility quests are skipped by default (`--mod-quests=off`, or pass a comma-separated QuestSID allowlist).
- `tools\stage_dist.py` — stages the drop-in `Stalker2\` tree (`dwmapi.dll`, `ue4ss\`, `NolaNative\dlls\main.dll`, `assets\nola_title.png`, `~mods\zzzzzz_Nola_P.pak`) and builds a ready-to-extract `.zip`. Pass `--data <dir>` when verifying a modded build.

To build a custom mod-integrated DLL and pak with CMake (kept isolated in `${CMAKE_BINARY_DIR}/mod_data/` so repo `data/` stays clean):

```
cmake -DNOLA_MODS_DIR="C:/path/to/~mods" ...
cmake --build <build_dir> --target nola_refresh_data NolaNative nola_pak nola_dist
```

Optional `-DNOLA_MOD_QUESTS=QuestA,QuestB` mirrors specific brand-new modded quests into `zzzzzz_Nola_P.pak` (default `off`). All players (host and clients) must use the same mod-integrated build; NOLA's `#HM` / `#HC` handshake checks verify parity.

The DLL embeds the tables in `data/`. Four tables are built from cooked `.uasset` / animation exports rather than `.cfg` files and stay pinned across patches unless regenerated from asset exports: `data/s2u_actions.tsv`, `src/s2m_wsh_tab.inc`, `src/s2m_wrl_tab.inc`, and `src/s2m_bodies_tab.inc`.

How runtime tables are embedded and refreshed for a new game patch is in [docs/RELEASE.md](docs/RELEASE.md) and [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md).

## Run the tests

```
powershell -File tools\run_tests.ps1 --all --jobs 4
```

The runner reads `tests/suites.tsv` (one row per suite: steps, needed files, the source globs that trigger it) and compares the result with `tests/baseline.tsv`. A suite whose `needs` files are missing prints `SKIP`. CI runs the same command on every pull request.

Some suites need things you make yourself and never commit: a save from your own game, the game exe, a local decompile, or the quest node sources unpacked from your game's paks. They `SKIP` until you have them.

## Paks and the drop-in release package

- `paksrc\static\` tracks the 7 small NOLA-authored `.cfg` prototypes (`NolaPuppet`, `NolaDowned`, `NolaAvatar`, `NolaNpcCopy`, `NolaCopy`).
- `tools\gen_pak.py` generates `zzzzzz_Nola_P.pak` from decoded game `.cfg` files + `paksrc\static\` using `repak` (V3) and verifies node counts via `modwork\s2coop\tools\check_pak_nodes.py`.
- `tools\stage_dist.py` assembles the drop-in `Stalker2\` directory and `.zip` ready to extract onto any S.T.A.L.K.E.R. 2 install root.

## Install a dev build

Extract the staged `Stalker2\` folder onto your game root, or copy `NolaNative.dll` directly to `Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\dlls\main.dll`. `tools\hotreload.ps1` swaps a new DLL into a running game when `hotreload=1` is set in `%LOCALAPPDATA%\Stalker2\Saved\NOLA\flags.txt`.

For live debugging, [Game Crawler](https://github.com/Joaovitor404silva/Game-Crawler) (an in-process debugger with an MCP server) and its [Anomaly Scanner](https://github.com/Joaovitor404silva/Anomaly-Scanner) plugin work with NOLA.

## Reverse engineering

The repo has no decompile and no game symbols. Build them from your own copy of the game:

1. Copy `Stalker2\Binaries\Win64\Stalker2-Win64-Shipping.exe` somewhere else. Never work on the Steam file.
2. Import it into Ghidra 12.1.x (JDK 21, about 32 GB RAM) headless, with `re\ghidra_scripts\FastOpts.java` as a pre-script. Analysis takes hours.
3. Apply engine types from a live reflection dump with `ApplySdk.java`.
4. `node re\s2names\build_names.js` builds your local `names.tsv`; `re\ghidra_scripts\apply_names.ps1` applies it. Keep `names.tsv` local.
5. `DecompDump.java` dumps the decompile, and `node re\s2decomp\build_index.js` indexes it. Keep it local.

Use what you learn to write your own code. Don't commit decompiler output (see [CONTRIBUTING.md](CONTRIBUTING.md)).

## Design notes

- [docs/RELEASE.md](docs/RELEASE.md): what a release contains, how runtime tables are embedded, and how to regenerate tables for a new game patch.
- [docs/DATA_DESIGN.md](docs/DATA_DESIGN.md): static table architecture, `.cfg` vs `.uasset` sources, and runtime UE reflection boundaries.
- [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md): `x0` UE5 reflection playbook, dynamic `UClass`/`UFunction` scanning, GC/SEH rules, and MSVC `vcvars64` build/test workflows.
- [docs/SYNC_ARCHITECTURE.md](docs/SYNC_ARCHITECTURE.md): multiplayer synchronization architecture across subsystems.
- [docs/STEAM_DESIGN.md](docs/STEAM_DESIGN.md): how the Steam P2P connection and loopback shim work.
- [docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md): planned cross-store Epic Online Services (EOS) P2P and lobby route.
- [docs/WORLD_PARTITION_STREAMING_SOURCE.md](docs/WORLD_PARTITION_STREAMING_SOURCE.md): distant-player World Partition streaming design and client-side LOS mitigation (`ndlos`).

---

[← Back to the overview](README.md)
