# Offline tests

One command builds and runs every suite and prints one table:

    powershell -NoProfile -ExecutionPolicy Bypass -File tools\run_tests.ps1 --all

It exits 0 when there is no new failure and 1 when there is at least one. A failure that is listed in
`tests\baseline.tsv` is shown as "known" and does not fail the run.

Core self-contained tests — including `steam`, `net`, `net_udp_core`, `strip_unit`, `savefile_unit`,
`wsplice_unit`, `lock` (`test_lock.exe --self` + `run_mc.py`), `save` (`build_vault_timeline.bat` +
`test_migrate_save.py`), `bodies` (`test_hold.exe`), and `buildchk_self` (`test_pe_re.py`) — all run under
`--all` with zero external fixtures or PolyHook2. Additional targeted targets can be invoked directly when
`cppbuild\Output` or local fixtures live in another path: `tests\steam\build_test.bat glue` +
`tests\steam\out_glue\glue_steam_test.exe`, `tests\net\build_test.bat glue` + `tests\net\udp_test.py`
(`--only-glue --glue-exe tests\net\out_glue\glue_test.exe --port 28000`), `tests\orphans\build_test.bat`
(`console-only` runs `out\test_orphans.exe console`; `test_ply.cpp` stays excluded pending `wshotFast`
rewrite), `tests\eos\build_test.bat` (ABI + fake-SDK + optional `smoke_real_dll`), and
`tests\wpkg\build_test.bat <host_save.sav>`.

## Options

| option | meaning |
|---|---|
| `--only a,b` | run only these suites (`python tests\run_tests.py --only ...` also works directly) |
| `--skip a,b` | skip these suites |
| `--all` | run all non-`full` suites in `tests\suites.tsv` |
| `--list` | print the manifest and exit |
| `--full` | also run the slow `full` group (`strip_full`, all strip files instead of 30) |
| `--jobs N` | parallel suites, default min(8, cores) |
| `--timeout S` | per step timeout in seconds, default 1200 |
| `--strict` | exit 2 when a baseline row no longer fails (stale row) |

Each suite log is written to `tests\.run\<suite>.log`. Suites that need an unavailable input (the offline
fixtures under `%NOLA_OFFLINE_DIR%`, the polyhook sources of a built worktree) are shown as `SKIP`; suites
whose earlier steps passed and whose optional trailing step returned exit `77` (`bodies`, `quest`) are shown
as `PARTIAL` (exit 0). Parallel glue suites (`steam_glue`, `net_glue`) build into isolated `out_glue\`
directories so they never collide with `out\` builds under `--jobs N`. The `excl` group (`net_udp_core`,
`net_glue`, `buildchk`) runs sequentially after the parallel suites because it uses fixed UDP ports, timing,
or the game EXE.

## Files

`suites.tsv`: suite, group (`par`, `excl`, `full`), weight (longest first), needs (comma separated paths,
`{repo}` is the worktree), steps (separated by `;;`: `bat`, `exe` or `py` followed by a path under `tests\`).

A `needs` path may contain `%NAME%` environment placeholders. An unset variable leaves the placeholder
verbatim, so the suite is skipped instead of resolving to a bogus path. The offline save/oracle suites read
`NOLA_OFFLINE_DIR` (a root holding `s1\port\oracle`, `s1\reA`, `s1\s1c_oracle` and `testsave\be_*`) and
`NOLA_OODLE_DLL` (path to an externally supplied `oo2core_9_win64.dll` — Steam STALKER 2 embeds Oodle
statically inside `Stalker2-Win64-Shipping.exe` rather than shipping a standalone DLL); the matching
`build*.bat` prints the missing variable and exits 2.

Targeted `--changed` selection (`select_changed()` in `tests\run_tests.py`) maps touched `src/` headers and
files to suites by scanning identifier tokens across `tests\<dir>\*` (as well as `suites.tsv` globs), so
keeping `.bat` entry points and referencing real `src/` header/module names in tests is load-bearing for
automatic suite selection.

`baseline.tsv`: suite, case, reason, since. `case` is a prefix of the failure text printed by the suite.
When a baselined case passes again the runner prints "FIXED (remove from baseline.tsv)".
Adding a row is only for a failure whose cause is understood and written in `reason`.

Fixtures live in the repo (`tests\net\fixtures`, `tests\wpkg\fixtures`). Nothing reads `C:\s2coop_inst`.

## Native layer suite

`natlayer` compiles `src\s2n_nat.cpp` itself into a test with the defines, includes and libs of the
`NolaNative.vcxproj` (so the worktree must be built once). `GetModuleHandleW(nullptr)` is mapped to a fake
exe image, a stub `UE4SS.dll` is generated from the imports, and the unresolved game hooks are stubbed. It checks
the config switches, the feed buffer, the owner set, and the aggro-scorer installer (`ag_install`): refuses
other bytes, patches the three sites with near jumps to the emitted stub. It never touches a game process.

## Checklist for every new feature

Every feature needs a test (or a scenario line) for each of these four cases before it is called done:

1. Peer absent: the other side never answers (no join, no packet, no file). The feature must not hang, spam
   the log, or change local play.
2. Flag off: the flag set to 0 at boot and flipped to 0 in the middle of a session. Behaviour must be exactly
   the pre-feature behaviour, and in-flight state must be released.
3. Stale file: a bridge, save, or data file left from a previous run or an older build is present at boot.
   The feature must ignore or replace it, never trust it.
4. Second client: two clients (and a client with a different pid) at the same time. State must be per client,
   frames must carry the pid, and one client leaving must not affect the other.

Add the test to the suite of the module (or a new row in `suites.tsv`), run `tools\run_tests.ps1 --only <suite>`,
and commit the golden files with the code change.
