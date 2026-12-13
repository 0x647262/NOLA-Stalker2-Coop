# Contributing to NOLA

Thanks for helping! Bug reports, test reports, translations, docs and code are all welcome. For reports and ideas, see [How to contribute](README.md#how-to-contribute). This page is about pull requests.

## The hard rules

A pull request that breaks one of these is closed. CI checks the first two.

1. **No game files.** Never commit anything from the game or extracted from it: `.pak`, `.utoc`, `.ucas`, `.uasset`, `.uexp`, the exe or its DLLs, `.cfg` dumps from the game's paks, game text, audio, textures or models.
2. **No binaries and no saves.** No `.dll`, `.exe`, `.lib`, `.sav`, `.zip` or `.7z`. Releases are built from source.
3. **No decompiled game code.** You may read your own decompile to understand the game. Write the mod's code yourself; never paste decompiler output, and don't commit the decompile or the name database you build from it.
4. **No third-party code without its licence.** Code you copy must have a GPL-3.0 compatible licence, and you keep its notice.
5. **No personal data.** No IPs, Steam IDs, user names or paths with your name in code, tests or logs.
6. **No cheats for other people's games, no paywalls, no telemetry.**

By opening a pull request you agree that your change is released under the [GPL-3.0 licence](LICENSE).

## How a change gets in

1. Fork the repo and branch from `main`.
2. One fix or feature per pull request. Keep it small, squash WIP history into logical, self-contained commits (separating mechanical refactors/docs from functional fixes) so individual changes stay easy to review and cherry-pick, and write freestanding commit messages with no references to external scratch docs or local paths.
3. Add or update an offline test in `tests/` that fails before your change and passes after it.
4. Run the tests (see [DEVELOPING.md](DEVELOPING.md)).
5. If you changed a table generator, regenerate the table in `data/` and commit both.
6. If players will notice the change, say so in the PR so it can go into the [Changelog](CHANGELOG.md).
7. Open the pull request and fill in the template.

`main` is protected: every change goes through a pull request, CI must pass, and the maintainer reviews and merges it. Nobody pushes to `main` directly.

## What CI checks

The `ci` workflow runs on every pull request:

- **Repo rules**: no game files, binaries, saves, or files over 5 MB.
- **Python lint & format**: the `lint` job runs `uv run --no-project --with ruff==0.17.7 ruff check --isolated tools tests` and `uv run --no-project --with ruff==0.17.7 ruff format --isolated --check tools tests` (stock Ruff defaults, version pinned).
- **C++ format**: the `cpp-format` job runs `uv run --no-project --with clang-format==23.1.5 clang-format --dry-run --Werror --style=file` over every tracked `src/` and `tests/` C++ file, skipping only the generated `.inc` tables listed in `.clang-format-ignore`.
- **Data & logfmt integrity**: `uv run --no-project python -I tools\check_ci_data.py` validates `data/flags.tsv`, `data/s2u_artspawn.tsv`, `src/s2x_data.rc` (`gen_x0_data.py --check`), `src/s2m_text_tab.inc` (`gen_texts.py --check`), and canonical `<mod>.<event>` logfmt across all `.expect` baselines (`tools/log_audit.py --lint`).
- **Offline tests**: `tools\run_tests.ps1 --all` builds the C++ test programs through the declarative Ninja graph in `tests/test_build.py` (MSVC via `vswhere`, `/utf-8 /std:c++latest`) and runs every non-`full` suite in `tests/suites.tsv`. Suites that need a configured CMake build dir (`steam_glue`, `net_glue`, `natlayer`) or local game/save fixtures (`buildchk`, `strip`, `strip_be`, `savefile`, `savefile_be`, `wsplice`, `wsplice_be`, `wpkg`, `paknodes`) report `SKIP` cleanly when absent, while suites whose optional trailing step exits `77` (`bodies`, `quest`) report `PARTIAL`. To run targeted suites locally, pass a comma-separated `--only` list (no positional args; world suite is `m5`), e.g. `python tests/run_tests.py --only x0,items,m5`.

Pre-PR local checklist:
1. `python tools/build.py --check-env` (verify toolchain) and `uv run --no-project python -I tools\check_ci_data.py` (flags, embedded tables, i18n, logfmt lint).
2. `uv run --no-project python -I tests\run_tests.py --only <affected_suites>` (or the portable offline suites — 44 of the 57 rows in `tests/suites.tsv`, listed in [DEVELOPING.md](DEVELOPING.md)).
3. If your change updates `.expect` or `_spec.txt` log lines without changing behavior, run `uv run --no-project python -I tools\verify_expect_diff.py` to confirm zero non-LOG behavioral diffs.
4. Keep the working tree free of stray `*.obj`/`*.exe` artifacts (never run ad-hoc `cl.exe` compiles into repo root without `/Fo` and `/Fe`).

Live tests in the real game are run by the maintainer before a release. If your change affects what players see or do, describe how you tested it in game (two PCs, or two game copies on one PC) and add screenshots if you can.

## Design Durability Check

Before requesting review, confirm:

- Did I hardcode a specific bone/widget/quest/actor name where reflection or full-set enumeration works?
- Is pure logic isolated in a standalone header with offline tests (no duplicated test/diag logic)?
- Does it survive world reload, hot-reload, 3+ peers, and third-party mods?
- Are new logs structured, bounded, and `log_audit.py --lint` clean?

## Style

- C++ in `src/` targets **C++23** (`cxx_std_23` / `/utf-8 /std:c++latest` across both `NolaNative.dll` and all offline test build targets in `tests/test_build.py`), with short names and one module per `s2*_` prefix. Prefer `nola::StrMap`/`nola::StrSet` (`src/nola_strmap.h`) and non-throwing `src/nola_parse.h` helpers, and see [AGENTS.md](AGENTS.md#runtime-toolchain--testing-rules) / [docs/UE_REFLECTION.md](docs/UE_REFLECTION.md#25-common-msvc-build-pitfalls-in-nola) for the C++23 Do-Not-Adopt ban list. C/C++ formatting follows `.clang-format` (`BasedOnStyle: Microsoft`, `SortIncludes: Never`) + `.clang-format-ignore` (only the 9 generated table `.inc` files are excluded); run `uv run --no-project --with clang-format==23.1.5 clang-format -i --style=file` on touched files and keep bulk formatting commits listed in `.git-blame-ignore-revs`.
- New log lines follow canonical `<mod>.<event> k=v` logfmt with an explicit `x0::LogLevel` (`Debug`/`Info`/`Warn`/`Error`), and new user-facing UI strings go in `data/nola_texts.tsv`.
- No commented-out code.
- Python tools run via `uv run --no-project python -I` (CI runs Python **3.15** via `UV_PYTHON=3.15`; scripts remain stdlib-compatible with Python **3.11+**). Lint and format touched `.py` files with stock Ruff defaults pinned at `ruff==0.17.7` (`uv run --no-project --with ruff==0.17.7 ruff check --isolated --fix` and `uv run --no-project --with ruff==0.17.7 ruff format --isolated`).
- Text files keep their current line endings (the repo stores them as they are, and `.gitattributes` does not normalize them). In a CRLF file every `\n` is preceded by `\r`; in an LF file there is no `\r`; no file has a lone `\r` or a `\r\r`. Never normalize endings with `perl` or `sed`, and check the bytes (for example with Python binary I/O) before you commit.
