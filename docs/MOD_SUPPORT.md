# NOLA: Mod Support Guide

[← Back to the overview](../README.md) · [Install and play](../INSTALL.md) · [Settings](../FLAGS.md) · [Data design](DATA_DESIGN.md)

This guide covers how to play NOLA co-op with third-party S.T.A.L.K.E.R. 2 mods — both for **players** running modpacks and for **mod authors** shipping drop-in compatibility patches.

---

## 1. Out-of-the-Box Compatible Mods

Many S.T.A.L.K.E.R. 2 mods work automatically with NOLA with **zero configuration and zero table regeneration**, as long as the host and every client install the exact same `~mods` files:

- **Cosmetics & visuals:** textures, meshes, lighting, shaders, weather visuals, foliage, and character reskins
- **Audio & UI:** sound replacements, music, HUD layouts, crosshairs, icons, and font packs
- **Client-side QoL:** camera tweaks, input tweaks, map markers, and UI quality-of-life mods
- **Additive custom items:** when native item tracking (`istate=1`, default) is active, non-vanilla items with valid prototype SIDs automatically sync across players without needing manual `loot_sids.tsv` edits
- **Unlisted custom anomalies:** anomaly Blueprint classes not present in `data/s2u_anomaly.tsv` automatically derive their trigger cylinders at runtime from their `UShapeComponent` (`SphereComponent` / `CapsuleComponent` / `BoxComponent`) collision geometry

> **Rule of thumb:** Every player in the session must have the **same `~mods` paks** (and, if used, the same `pack_data\` / `mod_data\` overlays). NOLA automatically verifies peer mod parity on connect (see [Peer Parity & Troubleshooting](#6-peer-parity--troubleshooting)).

### Mod Archetype Compatibility Matrix

| Mod Archetype | Works Out of the Box? | Recommended NOLA Action |
|---|---|---|
| **Cosmetic / Audio / UI / QoL** (textures, shaders, weather visuals, HUD) | Yes (matching `~mods` required) | None — works automatically. |
| **`.cfg` / `{bpatch}` Gameplay, Item, Weapon, Stash, Economy Mods** | Partial (live `istate=1` syncs custom items; table overrides need sync) | Run `python tools/sync_modpack.py` (scans all 3 config roots: `GameData`, `DLCGameData`, `Mods/<Plugin>/Content/GameLite/ModGameData/<Plugin>`). |
| **Quest-Changing Mods** (`QuestNodePrototypes` overrides or new story quests) | Needs pak sync | Run `python tools/sync_modpack.py` (auto-detects `QuestNodePrototypes` changes or `mod_data\<ModName>\mod_quests.txt` and rebuilds `zzzzzz_Nola_P.pak`). |
| **ZoneKit `UModWorldSubsystem` Mods** (IoStore `.utoc`/`.ucas` Blueprints with `.sav` state, e.g., Backpacks PoNR `#2022` vs PIR StashRework) | Yes with `vaultmodsub=1` (default) | Per-player mods isolate automatically in Client Vault V1; add world-shared subsystems to `vaultmodsub_deny`. |
| **External Proxy DLLs (`version.dll` like `Stalker2PerfFix`) & `Engine.ini` Packs** | Yes | NOLA `perfcvar` (`hc=0`) reads & yields automatically to `Stalker2PerfFix` and non-stock user CVars. |
| **Third-Party UE4SS Lua Mods** (`ue4ss\Mods\<Mod>\Scripts\main.lua`) | Client-local only (not replicated) | Gameplay-mutating Lua mods do not replicate and share the GameThread `ProcessEvent` chain; check `framegap10 - nola_avg` via `tools/log_audit.py`. |
| **Save-Rule / Sleeping-Bag / Relocated-Spawner Overhauls** | Unsupported | Collide with `solo.*` save detours, `wsplice`, or pinned World Partition spawner indices (`data/s2u_artspawn.tsv`). |

---

## 2. Zero-Rebuild Dynamic Mod Support (4-Layer Overlay Engine)

Mods that modify gameplay `.cfg` data — **new items, armor suits, weapon balance, stashes, loot tables, vendors, destructibles, triggers, or quests** — can be synced with NOLA **without Visual Studio, CMake, or any C++ rebuild**.

At startup, NOLA resolves every data table (`x0::data()` / `x0::table()` in `src/s2x_io.cpp`) through a 4-layer stack:

| Precedence | Layer | Path | Purpose |
|---|---|---|---|
| **1 (Highest)** | **Layer 1** — Loose developer override | `%LOCALAPPDATA%\Stalker2\Saved\NOLA\s2x_data\<table_name>` | Single-file debug overrides (replaces the resolved table directly). |
| **2** | **Layer 3** — Stackable mod-author patches | `Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\mod_data\<ModName>\<table_name>` | Small, Nexus/Vortex/MO2-installable patches merged in alphabetical `<ModName>` order on top of Layer 2 (or Layer 4). |
| **3** | **Layer 2** — Whole-modpack snapshot | `Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\pack_data\<pak_sig>\<table_name>` | Diff-only regenerated tables for your exact `~mods` load order (replaces Layer 4 base), generated with pure Python + `repak`. |
| **4 (Base)** | **Layer 4** — Embedded vanilla tables | Compiled RCDATA inside `NolaNative\dlls\main.dll` | Stock S.T.A.L.K.E.R. 2 tables (37 embedded tables). |

Three core internal tables are **deny-listed** and can never be overlaid by `pack_data\` or `mod_data\`: `flags.tsv`, `mc_tags.tsv`, and `nola_runtime.tsv`.

### How `<pak_sig>` Auto-Fallback Works

On startup, `src/s2x_io.cpp` scans `Stalker2\Content\Paks\~mods\**\*.pak` (recursively, skipping NOLA's own `zzzzzz*_nola*.pak` files), sorts entries by lowercase relative path and file size, and computes a synchronous `< 2 ms` **XXH64** (`seed=0`) digest called `<pak_sig>`:

- If `pack_data\<pak_sig>\` exists, NOLA loads every overridden table inside it automatically.
- If you remove your mods and switch back to vanilla (no third-party `.pak` files in `~mods`), `<pak_sig>` becomes `"vanilla"` and NOLA **automatically falls back to the embedded vanilla tables** — no file swapping and no rebuilds required.
- If you add or update a mod `.pak`, `<pak_sig>` changes so stale overlays from an older modpack are never applied by accident.

---

## 3. For Players: Syncing a Whole Modpack (Zero Compiler)

If you use gameplay overhauls, weapon/armor packs, stash/economy mods, or quest mods, run `tools/sync_modpack.py` once after installing or updating your `~mods`:

```powershell
# Auto-detects Steam default STALKER 2 install, ~mods, and NolaNative mod directory:
python tools/sync_modpack.py

# Or specify paths explicitly (for non-default install roots or mod-manager staging):
python tools/sync_modpack.py --game-dir "D:\Games\STALKER 2" --clean-stale
```

### What `tools/sync_modpack.py` Does

1. **Computes `<pak_sig>`** over all non-NOLA `.pak` files under `~mods`. If no third-party `.pak` files are present (`vanilla`), it exits cleanly without modifying anything.
2. **Generates a diff-only Layer 2 overlay** by invoking:
   ```powershell
   python tools/refresh_gamedata.py --reuse-work --game-dir <game_root> --mods-dir <~mods> --overlay-out <NolaNative>\pack_data\<pak_sig> --diff-only
   ```
   This unpacks and merges your `~mods` `.cfg` / `.cfg.bin` / `{bpatch}` overrides via `tools/mod_overlay.py`, runs NOLA's table generators, and writes **only the tables that actually differ from vanilla** (plus `pack_manifest.txt`) into `ue4ss\Mods\NolaNative\pack_data\<pak_sig>\`.
3. **Handles quest-changing mods automatically:**
   - Checks whether any mod `.pak` overrides `QuestNodePrototypes` **or** whether any `ue4ss\Mods\NolaNative\mod_data\<ModName>\mod_quests.txt` file exists.
   - If quest overrides or `mod_quests.txt` are detected (or `--force-pak` is passed), it invokes `tools/gen_pak.py` to regenerate `Stalker2\Content\Paks\~mods\zzzzzz_Nola_P.pak` (still with **zero C++ compiler**).
   - Otherwise, your stock vanilla `zzzzzz_Nola_P.pak` is left untouched.

### Useful `sync_modpack.py` Flags

| Flag | Effect |
|---|---|
| `--dry-run` | Prints `<pak_sig>`, planned overlay output path, and whether `zzzzzz_Nola_P.pak` would be rebuilt without writing any files. |
| `--clean-stale` | Deletes older `pack_data\<old_sig>\` directories that no longer match your current `~mods`. |
| `--force-pak` | Forces regeneration of `~mods\zzzzzz_Nola_P.pak` even if no quest overrides were detected. |
| `--skip-bad-bin` | Warns instead of aborting if a third-party mod ships a malformed `.cfg.bin` file. |
| `--game-data <dir>` | Reuses an already-decoded vanilla `GameData` directory instead of unpacking base `pakchunk*.pak` files. |

> **Sharing with friends:** After running `tools/sync_modpack.py`, zip and share your `ue4ss\Mods\NolaNative\pack_data\<pak_sig>\` folder (and the rebuilt `~mods\zzzzzz_Nola_P.pak` if `quest_pak_rebuilt=1` in `pack_manifest.txt`) with your co-op group so every player has identical files without needing Python installed on every PC.

### Companion Merge Pak Note: PIR StashRework + Backpacks PoNR

If you combine **PIR StashRework** and **Backpacks of the Zone (PoNR)** in the same modpack, both mods edit overlapping stash/item prototypes. Use a companion merge pak such as `z_PIR_PoNR_StashMerge_P.pak` (loaded after both mods via `z_` prefix) so the merged `.cfg` rules resolve cleanly before running `tools/sync_modpack.py`, and keep `vaultmodsub=1` with `vaultmodsub_deny=PIR_ModWorldSubSystem_StashRework_C` (the default; see [ZoneKit `UModWorldSubsystem` Co-op Isolation](#5-zonekit-umodworldsubsystem-co-op-isolation)).

---

## 4. For Mod Authors: Stackable `mod_data\` Patches (Layer 3)

Mod authors can bundle a lightweight, zero-conflict NOLA compatibility patch directly inside their Nexus / Vortex / MO2 archive by placing files under:

```text
Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\mod_data\<ModName>\
```

Because each mod gets its own `<ModName>` subfolder, multiple mod compatibility patches stack cleanly without overwriting one another. NOLA scans `mod_data\*` subdirectories in **alphabetical `<ModName>` order** and merges each table using a schema-aware overlay engine (`src/s2x_overlay_logic.h`).

### 4.1 The 4 Merge Modes

| Mode | Behavior | Directives & Deletions | Tables |
|---|---|---|---|
| **1. `d1_eav`** | Upserts rows by key path (`k1 [k2 ...]`); automatically widens header `k`-columns if needed. | Lines starting with `#` are comments. `#replace` on line 1 replaces the entire base table. Prefix a key path with `-` (e.g. `-MyWeaponSID`) to delete all rows matching that key prefix. | `weapons_main.tsv`, `diff_weapon_mult_main.tsv`, `revive_heal.tsv`, `s2u_choice.tsv`, `nat_classes.tsv`, `s2u_cine.tsv`, `s2u_actions.tsv`, `s2u_anomaly.tsv`, `s2u_destruct.tsv`, `s2u_wshot.tsv`, `s2u_qevent.tsv`, `s2u_qdrop.tsv` |
| **2. `keyed_tsv`** | Upserts rows by the first `1` or `2` tab-separated key columns (preserving headers on tables that have them). | `#` comments, `#replace` on line 1, `-<key>` (or `-<k1>\t<k2>` for 2-key tables) removes matching rows. | **1 key, no header:** `pup_armor_gen.tsv`, `s2u_cont.tsv`, `s2u_contk.tsv`, `s2u_equip.tsv`, `s2u_kit.tsv`, `s2u_qcatch.tsv`, `s2u_trade.tsv`, `s2u_triggers.tsv`, `s2u_lockbrk.tsv`, `s2u_hubs.tsv`<br>**1 key, with header:** `s2u_drop.tsv`, `s2u_qshare.tsv`<br>**2 keys, no header:** `qmute_client.txt`, `s2u_b164.tsv`, `s2u_qbranch.tsv` |
| **3. `line_set`** | Deduplicated set of lines (order-preserving). | `#` comments, `#replace` on line 1, `-<exact_line>` removes an existing entry. | `s2c_skip.txt`, `s2u_questitems.txt` |
| **4. `append_indexed` / `full_replace`** | **`append_indexed`**: appends new entries with auto-incremented `i<N>` indices (deduplicating 1D values and recomputing `sn` counts for `srows` tables).<br>**`full_replace`**: replaces the table wholesale (used for positional/wire-indexed tables where index stability is critical). | `#replace` on line 1 works in both modes. | **`append_indexed`:** `loot_sids.tsv`, `s2u_vendor.tsv`<br>**`full_replace`:** `s2u_qitems.tsv`, `revive_items.tsv`, `s2u_artspawn.tsv`, `s2u_lockbehind.tsv`, `s2u_qobj.tsv` (and safe default for any other table) |
| **Deny-listed** | Never overlaid by `pack_data\` or `mod_data\`. | Ignored for security and protocol stability. | `flags.tsv`, `mc_tags.tsv`, `nola_runtime.tsv` |

### 4.2 Example Mod-Author Patches

**Add a custom armor suit visual mapping (`mod_data\MyArmorPack\pup_armor_gen.tsv`):**
```tsv
# Mode: keyed_tsv (1 key col, headerless): <ArmorItemSID>\t<MeshGeneratorSID>
MyCustomExo_Armor	MyCustomExo_MeshGen
```

**Add custom loot SIDs (`mod_data\MyWeaponPack\loot_sids.tsv`):**
```tsv
# Mode: append_indexed (1 value per line, or i<N>\ts\t<SID> — auto-indexed on load)
Gun_MyCustomRifle_AR
Ammo_MyCustomCaliber
```

**Override a weapon's damage stats (`mod_data\MyBalanceMod\weapons_main.tsv`):**
```tsv
# Mode: d1_eav (k1 k2 t v)
k1	k2	t	v
GunAK74_ST	BaseDamage	f	42.5
GunAK74_ST	ArmorPiercing	f	1.8
```

**Register brand-new custom quests (`mod_data\MyQuestMod\mod_quests.txt`):**
```text
# One custom QuestSID per line (# comments and blank lines are ignored).
# Detected automatically by tools/sync_modpack.py and tools/gen_pak.py --mod-data-dir.
MyMod_SQ01_Intro
MyMod_SQ02_ArtifactHunt
```

When a player installs a quest mod that includes `mod_quests.txt`, running `python tools/sync_modpack.py` automatically discovers every `mod_data\<ModName>\mod_quests.txt` file and mirrors those custom QuestSIDs into `~mods\zzzzzz_Nola_P.pak`.

### 4.3 Optional Baked CMake Builds

For full custom distributions where you want modded tables compiled directly into `main.dll` and `zzzzzz_Nola_P.pak`, CMake baked builds remain fully supported (isolated in `${CMAKE_BINARY_DIR}/mod_data/` so repo `data/` stays clean):

```powershell
# Unified build helper:
python tools/build.py --mods-dir "C:\path\to\~mods"

# Or raw CMake:
cmake -DNOLA_MODS_DIR="C:/path/to/~mods" -DNOLA_MOD_QUESTS=MyMod_SQ01,MyMod_SQ02 ...
cmake --build <build_dir> --target nola_refresh_data NolaNative nola_pak nola_dist
```

---

## 5. ZoneKit `UModWorldSubsystem` Co-op Isolation

Many UE5 ZoneKit mods store persistent state inside custom `UModWorldSubsystem` classes serialized directly inside the `.sav` file. In co-op, when a client joins the host's world, the client loads a spliced copy of the host's `.sav` — which creates two distinct categories of ZoneKit mod state:

1. **Per-player mods** (for example **Backpacks of the Zone / PoNR `#2022`**): each player owns their own backpack contents or personal progression. Loading the host's `.sav` blob onto the client would overwrite the client's personal backpack with the host's!
2. **World-scoped mods** (for example **PIR StashRework**, `PIR_ModWorldSubSystem_StashRework_C`): the subsystem stores shared world state (such as regenerated world stashes) that **should** come from the host's `.sav` so every player sees the same world.

NOLA handles both automatically via `src/s2x_modsub.cpp` and Vault V1 persistence:

| Flag | Default | Scope | Behavior |
|---|---|---|---|
| `vaultmodsub` 🔗 | `1` | Host-controlled (`hc=1`) | On clients, intercepts `OnSaveDataLoaded` for non-denied `UModWorldSubsystem` instances so the host's `.sav` blob does not overwrite personal client mod state, and persists each client's own subsystem blobs in the host's Vault V1 store as `;M\|<ClassPath>\|bin\|<Base64Url>` records (restored automatically on join/reload). |
| `vaultmodsub_deny` 🔗 | `PIR_ModWorldSubSystem_Main_C,PIR_ModWorldSubSystem_StashRework_C` | Host-controlled (`hc=1`) | Comma-separated list of **class-name or path-segment substrings** identifying **world-scoped** `UModWorldSubsystem` classes that should bypass client Vault isolation and keep the host's `.sav` state. |

### `vaultmodsub_deny` Syntax Rule

Because `flags.txt` and `nola config set` only permit characters matching `[A-Za-z0-9._-,:]`, entries in `vaultmodsub_deny` **must not contain `/`, `;`, or spaces**:

- ✅ Good: `vaultmodsub_deny=PIR_ModWorldSubSystem_StashRework_C,MyWorldMod_SubSystem_C`
- ❌ Bad: `vaultmodsub_deny=/Game/Mods/PIR/PIR_ModWorldSubSystem_StashRework_C` (contains `/`)
- ❌ Bad: `vaultmodsub_deny=SubA; SubB` (contains `;` and space)

Because `vaultmodsub` and `vaultmodsub_deny` are both host-controlled (`hc=1`), you only need to configure them on the **host** PC (in `%LOCALAPPDATA%\Stalker2\Saved\NOLA\flags.txt` or via `nola config set vaultmodsub_deny ...`).

---

## 6. Peer Parity & Troubleshooting

### 6.1 Manifest Hash Exchange (`#HM` / `#MH`) & `modstrict`

When NOLA starts, a background worker (`src/s2m_session_x0.cpp`) hashes every active file under:

- `Stalker2\Content\Paks\~mods\`
- `Stalker2\Binaries\Win64\ue4ss\Mods\` (which automatically covers `NolaNative\pack_data\` and `NolaNative\mod_data\`)
- `Stalker2\Binaries\Win64\ue4ss\mods.txt`

Ignoring `.log`, `.tmp`, `.bak`, `.disabled`, `thumbs.db`, and `.ds_store`, NOLA writes the sorted list to `%LOCALAPPDATA%\Stalker2\Saved\NOLA\mod_manifest.txt` and exchanges the digest (`#HM`) and per-file diff details (`#MH`) with every peer:

- **`modstrict=0` (default, `hc=1`):** logs `session.mod ok=0 why=manifest_mismatch ...` and `session.mod_diff ...` to `UE4SS.log` so you can see exactly which file differs without blocking play.
- **`modstrict=1` (`hc=1`):** escalates mismatches to an error log and displays an on-screen warning banner (`sess_modstrict`) alerting players that their mod installations do not match.

### 6.2 `.uasset`-Only Table Limits (4 Tables)

Four NOLA tables depend on cooked `.uasset` Blueprint or animation exports rather than `.cfg` files and cannot be regenerated from `.cfg` alone:

1. `data/s2u_actions.tsv` — Interactable Blueprint component delegates (`OnInteractedEvent`, `BndEvt__*`) from cooked `BP_*.uasset` Blueprints.
2. `src/s2m_wsh_tab.inc` — Weapon shooting character + weapon `AnimSequence` paths and durations.
3. `src/s2m_wrl_tab.inc` — Weapon reload character + weapon `AnimSequence` paths and durations.
4. `src/s2m_bodies_tab.inc` — Remote player locomotion/stance `AnimSequence` paths and root-motion speeds.

Consequence for mods:
- Mods that add weapons reusing vanilla animation skeletons/montages work cleanly via Layer 2/3 overlays.
- Mods introducing completely custom weapon reload/fire `AnimSequence` assets or brand-new interactable Blueprint delegate names fall back to stock puppet animations (or require an explicit `mod_data\<ModName>\s2u_actions.tsv` entry for custom interactables).

### 6.3 Diagnostic Log Events to Check in `UE4SS.log`

Run `python tools/log_audit.py path/to/UE4SS.log` (or inspect `Stalker2\Binaries\Win64\ue4ss\UE4SS.log` directly) for these canonical `<mod>.<event>` lines:

| Log Event | What It Tells You |
|---|---|
| `io.overlay pak_sig=<sig> pack_hit=<0\|1> mods=<n>` | Confirms the computed `<pak_sig>`, whether `pack_data\<pak_sig>\` matched (`pack_hit=1`), and how many `mod_data\<ModName>\` folders loaded. If `pak_sig != vanilla` and `pack_hit=0`, run `python tools/sync_modpack.py`. |
| `session.manifest ok=0 why=...` | Reports if NOLA couldn't resolve the game root or hit an unreadable file while hashing `~mods` / `ue4ss\Mods`. |
| `session.mod ok=<0\|1> ...` / `session.mod_diff ...` | Confirms peer mod parity (`ok=1`) or prints the exact files that differ between host and client (`ok=0`). |
| `body.armor_unmapped eq=<sid> table=<n>` | A player is wearing a modded armor SID that has no `MeshGenerator` mapping in `pup_armor_gen.tsv`. Fix by running `python tools/sync_modpack.py` or adding a 1-line `mod_data\<ModName>\pup_armor_gen.tsv` patch. |
| `modsub.init` / `modsub.guard` / `modsub.suppress` | Shows ZoneKit `UModWorldSubsystem` Vault V1 isolation arming/disarming and which non-denied subsystem classes had host `.sav` overwrites suppressed on the client. |

---

[← Back to the overview](../README.md) · [Data design](DATA_DESIGN.md) · [Developing](../DEVELOPING.md)
