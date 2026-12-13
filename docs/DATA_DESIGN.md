# Static Embedded Data vs. Dynamic UE5 Introspection

This document records why NOLA keeps static embedded TSV tables (`RCDATA` in `src/s2x_data.rc`), which subsystems have migrated to live UE5 reflection with zero new EXE RVAs, which tables are intentionally static (and why), and how to regenerate them from STALKER 2 `.cfg` dumps.

See also: [MOD_SUPPORT.md](MOD_SUPPORT.md) (zero-rebuild 5-layer runtime TSV overlays), [RELEASE.md](RELEASE.md) (release packaging and `data/nola_runtime.tsv` checks), and [SYNC_ARCHITECTURE.md](SYNC_ARCHITECTURE.md) (runtime sync protocols).

---

## 1. Why Embedded Plain TSVs Instead of In-DLL SQLite

Every runtime table is compiled directly into `main.dll` as a raw UTF-8 `RCDATA` resource via `src/s2x_data.rc` (**45** resources totaling ~4 MB raw across `data/`, including `s2u_vendor.tsv`, `s2u_b164.tsv`, and the consolidated single `data/flags.tsv`). Replacing these TSVs with an embedded SQLite database was explicitly evaluated and rejected:

- **Hot-path execution still needs in-memory containers**: 60 Hz frame ticks (`worldFrame`, `bodies`, `nat`) and 10 Hz sync ticks (`itemsT100`, `worldT100`) require O(1) hash lookups and tight vector scans. Even with SQLite, every module would still deserialize its tables into `std::unordered_map` / `std::vector` at startup; querying SQLite on hot ticks would regress frame times.
- **Binary size & storage overhead**: Linking the SQLite amalgamation adds ~700 KB of code to `main.dll`, and SQLite B-tree pages + indexes are larger on disk than compact TSVs for small-to-medium read-only key/value tables.
- **Git diffs & zero-rebuild runtime overlays**: Plain text TSVs produce reviewable line-level `git diff`s across STALKER 2 patches and power NOLA's **5-layer runtime overlay stack** (`src/s2x_io.cpp`, `src/s2x_overlay_logic.h`):
  1. Layer 1 — Loose dev overrides in `%LOCALAPPDATA%\Stalker2\Saved\NOLA\s2x_data\`
  2. Layer 3b — Stackable loose mod-author patches in `ue4ss\Mods\NolaNative\mod_data\<ModName>\` merged via a 4-mode schema registry (`d1_eav`, `keyed_tsv`, `line_set`, `append_indexed` / `full_replace`; `flags.tsv`, `mc_tags.tsv`, and `nola_runtime.tsv` are deny-listed)
  3. Layer 2 — Whole-modpack diff-only snapshots in `ue4ss\Mods\NolaNative\pack_data\<pak_sig>\` (generated with pure Python via `tools/sync_modpack.py`)
  4. Layer 3a — In-pak `NOLA/` overlays inside `~mods\*.pak` in UE5 mount order (`non-_P` alphabetical, then `*_P` alphabetical)
  5. Layer 4 — Embedded vanilla RCDATA base tables inside `main.dll`
  See [MOD_SUPPORT.md](MOD_SUPPORT.md) for the complete overlay specification.

### Where SQLite or Compression *Would* Fit
- **Offline Python generators (`sqlite3`)**: Multi-hundred-megabyte `QuestNodePrototypes` and `SpawnActorPrototypes` joins in `tools/gen_*.py` can use Python's stdlib `sqlite3` as an offline build-time index if generator runtime ever grows too slow.
- **Build-time RCDATA compression**: If the raw embedded table footprint ever becomes an issue, compressing individual RCDATA payloads (e.g., zlib/zstd) and decompressing once on load preserves both git-friendly TSVs in `data/` and per-file loose overrides while shrinking DLL size without adding a database engine.

---

## 2. Systems Migrated to Dynamic UE5 Reflection (0 New EXE RVAs)

Where live UE5 reflection or existing native structs expose authoritative data without adding fragile EXE offsets, NOLA replaces or supplements static tables dynamically:

### 2.1 Breakable Lock Replay (`src/s2x_ref.cpp`, `src/s2m_world.cpp`)
- **Implementation**: `x0::find_brk_event()` (`src/s2x_ref.cpp`) walks `UClass::ForEachFunctionInChain()` on the target actor's class (cached per `UClass*`) to find `BndEvt__*OnDamageAccumulated*` delegates.
- **Safety gate (`brk_fn_callable`)**: Rejects any `UFunction` with `PropertiesSize > 0x600` or non-POD parameter properties (`StrProperty`, `ArrayProperty`, `MapProperty`, `SetProperty`, `TextProperty`) so zero-filled parameter buffers never corrupt heap-owning UE types.
- **3-class safety rule**:
  1. `BP_Trap_Grenade_C` — explicitly skipped (must not be remotely detonated through generic lock-break replay).
  2. `BP_Trap_Shotgun_C` — explicitly skipped (same hazard).
  3. `BP_Wire_C` — overridden to resolve its exact deactivation delegate (`BndEvt__BP_trap_wire_SignalReceiver_Deactivation_K2Node_ComponentBoundEvent_4_SignalReceiverComponentReceiveSignature__DelegateSignature`) so tripwires defuse cleanly instead of triggering.
- **Result**: Eliminated `data/s2u_lockbrk.tsv` (removed in `b820cd4`; `World::brk_event` retains a dormant fallback lookup if a loose override is ever supplied).

### 2.2 Unlisted / Modded Anomaly Trigger Bounds (`src/s2m_world_x0.cpp`, `src/s2m_world.cpp`)
- **Implementation**: When an anomaly Blueprint class is not listed in `data/s2u_anomaly.tsv`, `XEnv::anom_shape_bounds()` (`src/s2m_world_x0.cpp`) queries `K2_GetComponentsByClass` for `/Script/Engine.SphereComponent`, `/Script/Engine.CapsuleComponent`, and `/Script/Engine.BoxComponent`, takes the maximum scaled horizontal radius and half-height, clamps them (`r ∈ [50, 1200]` cm, `h ∈ [20, 800]` cm), and caches the result per class name.
- **Why not `AActor::GetActorBounds`**: Anomaly Niagara VFX plumes vastly exceed collision triggers and cause false remote activations.
- **Why `data/s2u_anomaly.tsv` is still kept**: Provides tuned runtime overrides for vanilla anomalies (e.g., Clicker/Steam/Psy/arch-anomalies) and preserves the **4-class `cd == 0` continuous skip** (`BP_ChemicalAnomaly_C`, `BP_FlycatcherAnomaly_C`, `BP_LavaLampAnomaly_C`, `BP_RazorAnomaly_C` have `scd 0` in `data/s2u_anomaly.tsv`; `World::anom_on_activate()` in `src/s2m_world.cpp` skips them) so always-active ambient anomalies do not spam `#AN`.

### 2.3 Additive Modded-Item Sync (`src/s2m_items_inv.cpp`, `src/s2m_items_x0.cpp`)
- **Implementation**: `syncableSid()` (`src/s2m_items_inv.cpp`) allows non-vanilla/modded item SIDs to sync automatically whenever `istate=1` (`isOn()`) and `s2x_is::sidOk(s)` pass, without needing to edit `data/loot_sids.tsv`.
- **Protection layers**:
  - `isBuiltinNonLoot()` (`src/s2m_items_inv.cpp`): Denylist for intrinsic/non-loot SIDs (`Bolt`, `PDA`, `Flashlight`, `Knife`, `EmptyHand`, `Empty`, `None`, `Default`, `Gun_SkifGun_HG`, `EchoE01`) and `Template*`/`Test_*`/`Debug_*` prefixes.
  - `isLiveQuest()` (`src/s2m_items_x0.cpp`): Captures the native quest-item bit (`(*(uint8_t*)(rec + 0x41) & 0x02) != 0`, stored in `NatRaw::q`) during native container enumeration into `liveQuestSids_` (cleared on `local_world_epoch()` change), combined with `s2m_quest::is_quest_item()`. This prevents modded quest items from being stripped or duplicated as ordinary loot.
- **Fallback**: `data/loot_sids.tsv` remains embedded as the fallback allowlist when `istate=0` or when native inventory enumeration is unavailable.

### 2.4 Optional `data/s2u_drop.tsv` Under `istate=1` (`src/s2m_items_drop.cpp`)
- `dropTick()` (`src/s2m_items_drop.cpp`) gates on `if (!dropTbl() && !isOn()) return;`: when native item-state tracking (`istate=1`) is active, dropped items resolve their prototype SIDs natively and `s2u_drop.tsv` is only required as a legacy fallback when `istate=0`.

---

## 3. Systems Intentionally Kept Static (With Technical Proofs)

Do not attempt to replace the following tables with live runtime reflection without first addressing the fundamental engine constraints documented below.

| Table(s) | Why It Must Stay Static |
|---|---|
| `s2u_cont.tsv`, `s2u_contk.tsv` | World Partition streams containers in and out by cell. Container lock keys, stash classification, and allowed-loot sets (`ST3`) must be known globally before actors load or before a remote peer opens a container in another cell. |
| `s2u_destruct.tsv` | Maps `OriginalMesh` short names to `DestructibleObjectPrototypes` metadata (`kind`, `phases`, `nm`, `fx`, `au`, `sx`). Individual `StaticMeshActor` instances do not expose their multi-phase destruction table via UProperty reflection before destruction; crucially, `phases > 1` is how `World::dg_apply` / `World::dg_replay` in `src/s2m_world.cpp` distinguish loot crates (`dobj_hide` + VFX/SFX replay, suppressing duplicate loot). |
| `s2u_equip.tsv`, `pup_armor_gen.tsv` | Equipment slot/kind/ammo classification and puppet armor `MeshGenerator` SIDs live in `ItemPrototypes`/`ObjPrototypes`/`MeshGeneratorPrototypes` `.cfg` data, not on remote puppet actors. |
| `nat_classes.tsv` | Maps `BP_AI_*` class names, agent prototypes, and montage capabilities needed by `s2n_nat_host.cpp` before an NPC spawns or when host/client spawn streams diverge. |
| `nat_abilities.tsv` | Ability montage to ability, type, effect SIDs and range (one row per montage and ability pair), plus the summon templates whose clones are never real species. The DLL cannot read ability config at run time; the host marks clones from the template rows and the ability relay applies effects from the montage rows. |
| `s2u_wshot.tsv`, `weapons_main.tsv`, `diff_weapon_mult_main.tsv` | Ballistic damage parity (`BaseDamage`, `ArmorPiercing`, range dropoff, bleeding, difficulty multipliers) and remote weapon shot VFX/audio mappings. Remote pawns have no locally firing weapon component to introspect. |
| `revive_items.tsv`, `revive_heal.tsv` | Items carrying gameplay tag `Item.WoundedHeal` and their heal values from `EffectPrototypes`. Tiny static tables (4 and 14 lines); runtime reflection has no direct lookup from SID to healed HP. |
| `s2u_vendor.tsv`, `s2u_trade.tsv` | Placed hub vendor coordinates, vendor prototype SIDs, and trader A-Life keep-zone coordinates (loaded at runtime from embedded/overlaid TSVs; compiled `s2n_vend.inc` retired). Required across the entire map even when hubs are streamed out. |
| `s2u_qitems.tsv`, `s2u_questitems.txt` (`s2u_qdrop.tsv`, `s2u_qshare.tsv`) | Full set of `IsQuestItem=true` SIDs, required quest-item counts, `ItemAdd` skip nodes, and corpse/container quest-item placeholders. Needed during join-snapshot splicing (`s2n_join.cpp`) and host-keep guards before those items exist in any live container. |
| `s2u_triggers.tsv` | 4,009 rows including **1,098 `_CondDist`** distance/condition triggers plus base `Trigger` and `_CondTrigger` nodes. Under World Partition, unstreamed trigger volumes do not exist in `UWorld`, so proximity/quest trigger relay cannot discover them dynamically. |
| `ScenarioManager` quest tables: `s2u_b164.tsv`, `qmute_client.txt`, `s2u_qbranch.tsv`, `s2u_qcatch.tsv`, `s2u_qevent.tsv`, `s2u_choice.tsv`, `s2u_cine.tsv`, `s2u_lockbehind.tsv`, `s2u_qobj.tsv` | Derived from whole-graph static analysis of `QuestNodePrototypes` + `DialogPrototypes` + `SpawnActorPrototypes` (forward/reverse reachability, excluding launchers, branch classification, client mute set, cutscene lead actors, lock-behind doors, mission objectives). `s2u_b164.tsv` is loaded as a runtime TSV (overlayable by modpacks) rather than a compiled `.inc`. The live `ScenarioManager` only tracks active node states and cannot be queried for future branch consequences or reverse dependencies. |
| `src/s2m_wsh_tab.inc`, `src/s2m_wrl_tab.inc`, `src/s2m_bodies_tab.inc` | Cooked `.uasset` `AnimSequence`/`AnimMontage` paths, additive types, durations, and measured natural locomotion speeds per weapon skeleton (`SKEL_*`). Unloaded animation assets cannot be discovered or measured via runtime reflection. |

---

## 4. Table Regeneration Guide

### 4.1 Shared Parser (`tools/s2cfg.py`)
All 22 `.cfg` generators import `tools/s2cfg.py`, which resolves GameData in order:
1. Explicit `--gamedata <path>` (or `--cfg <path>` on older scripts).
2. `NOLA_GAMEDATA_DIR` environment variable.
3. `S2_GAMEDATA` environment variable (monolithic unpacked `GameData/*.cfg` dump).
4. `S2_ZONEKIT` environment variable (split ZoneKit `GameData/<Group>/**/*.cfg` tree).

`s2cfg.normalize_gamedata()` accepts either the repo/dump root containing `Stalker2\Content\GameLite\GameData` or the `GameData` directory directly, and `s2cfg.cfg_sources()` handles both monolithic (`<Group>.cfg`) and split (`<Group>/*.cfg`) layouts across `GameData`, sibling `../DLCGameData/*/`, and `Mods/<Plugin>/Content/GameLite/ModGameData/<Plugin>/`. Shared helpers in `tools/s2cfg.py` also centralize `default_paksrc()` (`NOLA_PAKSRC` / `S2_PAKSRC` → `.tools/paksrc`), `quest_paths()`, `d1_esc()`, `load_quest_item_meta()`, and `write_or_check()`. Never "fix" unusual spelling in `.cfg` filters without checking vanilla dumps first (for example, GSC's literal `"tamplate"` typo in vanilla SIDs handled by `tools/s2cfg.py`). Prototype `refkey` inheritance is resolved by `resolve_get()` / `resolve_merged()`, while the 6 `QuestNodePrototypes` generators (`gen_lockbehind`, `gen_qcatch`, `gen_qmute`, `gen_qobj`, `gen_qbranch`, `gen_qdist`) intentionally keep fast custom streaming scanners (preserving duplicate block keys and avoiding ~25–30 s `parse_block()` overhead across 2.38M lines, while stripping inline `//` comments without truncating `://` URLs).

### 4.2 All 22 `.cfg` Generators

| Generator | Output(s) |
|---|---|
| `tools/gen_b164.py` | `data/s2u_b164.tsv` *(runtime RCDATA / overlayable table)* |
| `tools/gen_choice.py` | `data/s2u_choice.tsv` *(see BFS caveat below)* |
| `tools/gen_cine.py` | `data/s2u_cine.tsv` |
| `tools/gen_cont.py` | `data/s2u_cont.tsv` |
| `tools/gen_drop_data.py` | `data/s2u_drop.tsv` |
| `tools/gen_equip.py` | `data/s2u_equip.tsv`, `data/pup_armor_gen.tsv` |
| `tools/gen_lockbehind.py` | `data/s2u_lockbehind.tsv` |
| `tools/gen_loot_sids.py` | `data/loot_sids.tsv` |
| `tools/gen_nat_classes.py` | `data/nat_classes.tsv`, `data/nat_abilities.tsv` |
| `tools/gen_qbranch.py` | `data/s2u_qbranch.tsv`, plus the coverage file `tests/quest/s2u_qbranch_cov.tsv` (not shipped) |
| `tools/gen_qcatch.py` | `data/s2u_qcatch.tsv` |
| `tools/gen_qdist.py` | Appends `_CondDist` rows into `data/s2u_triggers.tsv` |
| `tools/gen_qevent.py` | `data/s2u_qevent.tsv` |
| `tools/gen_qitems.py` | `data/s2u_qitems.tsv`, `data/s2u_questitems.txt` |
| `tools/gen_qmute.py` | `data/qmute_client.txt` (uses `tools/qmute_seed.txt`) |
| `tools/gen_qobj.py` | `data/s2u_qobj.tsv` |
| `tools/gen_revive_heal.py` | `data/revive_items.tsv`, `data/revive_heal.tsv` |
| `tools/gen_triggers.py` | `data/s2u_triggers.tsv` (full rebuild: base + `_CondTrigger` + `_CondDist`) |
| `tools/gen_trigguid.py` | Annotates `TriggerQuestGuid` and appends `_CondTrigger` rows in `data/s2u_triggers.tsv` |
| `tools/gen_vendor.py` | `data/s2u_vendor.tsv`, `data/s2u_trade.tsv` *(runtime RCDATA / overlayable tables; `s2n_vend.inc` retired)* |
| `tools/gen_weapons_main.py` | `data/weapons_main.tsv`, `data/diff_weapon_mult_main.tsv`, `data/s2u_wshot.tsv` |
| `tools/gen_world_data.py` | `data/s2u_destruct.tsv`, `data/s2u_artspawn.tsv` *(see order caveat)*, `data/s2u_anomaly.tsv` |

Run any generator in check mode first (note `--out` CLI asymmetry across generators: roughly half take `--out <dir>` and half take `--out <file>` — check `tools/refresh_gamedata.py` or `--help` before wrapping):
```powershell
uv run --no-project python -I tools\gen_vendor.py --gamedata $env:S2_GAMEDATA --check
```

### 4.3 The 4 `.uasset`-Only Tables (Cannot Be Generated from `.cfg`)
These 4 files depend on cooked Blueprint or animation `.uasset` exports (e.g., FModel JSON dumps), not `GameData/*.cfg`:
1. `data/s2u_actions.tsv` — Interactable Blueprint component click/toggle delegates (`OnInteractedEvent`, `BndEvt__*`) extracted from cooked `BP_*.uasset` Blueprints.
2. `src/s2m_wsh_tab.inc` — Weapon shooting character + weapon `AnimSequence` paths, additive flags, and lengths (built by `tools/gen_wsh_tab.py` via shared `tools/_anim_json.py` from FModel `.json` dumps).
3. `src/s2m_wrl_tab.inc` — Weapon reload character + weapon `AnimSequence` paths, additive flags, and lengths (built by `tools/gen_wrl_tab.py` via shared `tools/_anim_json.py` from FModel `.json` dumps).
4. `src/s2m_bodies_tab.inc` — Puppet locomotion/stance `AnimSequence` table (`kPa[]`) referencing cooked `/Game/_STALKER2/Animations/Characters/AnimSequences/...` assets and measured root-motion speeds.

*(Small hand-maintained / pak-coupled files — `data/s2u_contk.tsv`, `data/s2u_qdrop.tsv`, `data/s2u_qshare.tsv`, `data/s2u_kit.tsv`, `data/s2c_skip.txt`, and `data/flags.tsv` — are updated directly when their corresponding pak overrides or rules change.)*

### 4.4 Critical Regeneration Caveats
1. **`data/s2u_artspawn.tsv` row-order stability**: `s2m_items_art.cpp` indexes `s2u_artspawn.tsv` by **1-based row number (`1..85`)** for both the `#AL:<place>:<count>` wire protocol and `art_taken.txt`. The committed file is *not* sorted by SID (rows 65–85 were appended after the original 1–64 set). Because `tools/gen_world_data.py` sorts `build_artspawn()` alphabetically by SID, overwriting `data/s2u_artspawn.tsv` directly will renumber existing places and break cross-version `#AL` and saved `art_taken.txt` files. Always preserve existing row positions and append only genuinely new spawners at the bottom.
2. **`data/s2u_choice.tsv` bounded BFS caveat**: `tools/gen_choice.py` classifies story-branching triggers/NPCs/interactables using a bounded short-depth BFS (`max_hops=2`, with 0-cost pass-through for `Technical`, `Condition`, `If`, and `BridgeEvent`). Multi-hop quest chains beyond 2 non-technical hops (which an unbounded full-depth BFS would reach) can differ from the committed table; inspect `git diff data/s2u_choice.tsv` carefully before accepting regenerated rows.
3. **Manifest, RC & overlay sync**: After adding or removing any embedded table, update `data/nola_runtime.tsv`, run `uv run --no-project python -I tools/gen_x0_data.py --rc` to refresh `src/s2x_data.rc`, check `schema_for()` in `src/s2x_overlay_logic.h`, and verify with `uv run --no-project python -I tools/check_ci_data.py` and `powershell -File tools\run_tests.ps1 --all --jobs 4`.
