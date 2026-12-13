# NOLA: Changelog

[← Back to the overview](README.md)

## v1.6.x (unreleased)

For STALKER 2 patch 2.1 (Steam build 26123434). Every player in the session must use the same build: NOLA warns when the builds differ.

Previous version: v1.6.1.

This line started from the v1.5.2 source. It carries most of the v1.6.0 and v1.6.1 changes by Jaumn and the contributors thanked there, rewritten for this line's code, plus the changes below. The "In this build" list under v1.6.1 and v1.6.0 says which of their changes are included.

### New
- **Zero-rebuild dynamic mod support (4-layer runtime TSV overlays):** Gameplay, weapon, armor, balance, stash, vendor, and quest mods now work without compiling C++. Added `tools/sync_modpack.py` (pure Python + `repak`) to generate diff-only Layer 2 overlays (`ue4ss\Mods\NolaNative\pack_data\<pak_sig>\*.tsv`) keyed by a `< 2 ms` XXH64 `<pak_sig>` (auto-falling back to embedded vanilla tables when mods are removed) and conditionally regenerate `~mods\zzzzzz_Nola_P.pak` when `QuestNodePrototypes` overrides or `mod_data\<ModName>\mod_quests.txt` files are detected. Mod authors can also ship stackable Vortex/MO2-friendly Layer 3 patches under `ue4ss\Mods\NolaNative\mod_data\<ModName>\*.tsv` using a 4-mode schema merge engine (`src/s2x_overlay_logic.h`). Moved `s2u_vendor.tsv` and `s2u_b164.tsv` from compiled `.inc` headers to runtime RCDATA tables (44 embedded tables total). See [docs/MOD_SUPPORT.md](docs/MOD_SUPPORT.md).
- **ZoneKit `UModWorldSubsystem` co-op isolation:** Added `vaultmodsub=1` (`hc=1`) and `vaultmodsub_deny` (`hc=1`, default `PIR_ModWorldSubSystem_Main_C,PIR_ModWorldSubSystem_StashRework_C,MWS_MCM_C`) so per-player ZoneKit mods (such as Backpacks PoNR `#2022`) persist per client in Vault V1 (`;M|<ClassPath>|bin|<Base64Url>`) without host `.sav` overwrites, while world-scoped subsystems keep host `.sav` state.
- **Drop-in hosting & simplified transport UX:** Hosting is enabled by default (`hostdefault=1`, `hostcoopsave=1`, `steaminvite=0`) with isolated `SaveGamesNOLA\` host/client stores (`Store::normal` / `coop_host` / `coop_client`) — press **Home** to invite friends. Removed the legacy `net` flag: NOLA now auto-detects Steam (`steam_api64.dll`) or EOS (`EOSSDK-Win64-Shipping.dll`) by DLL presence and falls back cleanly to IP/LAN, with `nola join <ip[:port]>` always available.
- **Binary quantized NPC wire & scalability (`src/s2r_bin.{h,cpp}`, `netbin=1`):** Replaced verbose text `NN`/`NL` replication with quantized `T_NPCB`/`T_STR` wire packets, per-recipient distance-tiered update lanes (`<40m / <80m / <120m / >=120m`), `encode_shared` multi-client snapshot cache reuse, stationary-NPC exponential sleep backoff (`kF_Sleep`), settled-corpse stop-stream (`kF_Settled` keepalive), `MTU_SAFE` datagram packing, and `30 Hz` (`iohz=30`, `netloop=2`) low-latency sync.
- **3-store Vault timeline & zero-byte rejoin cache (`wp_cache`):** Added `host_set_timeline` to protect `latest_<ckey>` across host reloads into pre-client branches (serving `E|` clone fallback when loading saves older than client first join), asynchronous `PTP_WORK` local vault writes with tombstone read masking (`CM.ioMu -> CM.mu`), and SHA-256 `wp_cache` negotiation (`T_SXW`, `0-B` payload save transfers on matching host packages).
- **PDA custom waypoints & markers:** Added `pwpsync=1` (`sWP`) peer waypoint syncing, `pcompmark=30`, and `pmapmark`.
- **17-language UI localization & community overlays:** Expanded `data/nola_texts.tsv` to 134 UI string IDs across 17 built-in languages (`en`, `uk`, `ar`, `cs`, `fr`, `de`, `it`, `ja`, `ko`, `pl`, `pt`, `ru`, `sr`, `zh-Hans`, `zh-Hant`, `es`, `tr`) with single-pass `{named}` placeholders, `lang` flag override, and runtime community translation overlays in `%LOCALAPPDATA%\Stalker2\Saved\NOLA\texts\<tag>.tsv`.
- **4-tier async logfmt diagnostics & offline tooling:** Added `logasync=1` (`AsyncLogSink` off-GT logger with non-blocking watchdog flush), `ManifestAsync` non-blocking mod hashing, `nola logging debug|info|warn|error|silent` (`nloglvl`), expanded `tools/log_audit.py` telemetry + `--lint`/`--self-test`, and `tools/verify_expect_diff.py`.
- **Performance & `Stalker2PerfFix` coexistence:** Added `perfcvar=1` (`hc=0`) applying 9 safe Tier-1 parallel render/FX/audio CVars that automatically yield when `Stalker2PerfFix` (`version.dll` + `Stalker2PerfFix.ini`/`.log`) is present, alongside native spine and GameThread optimizations (0 new EXE RVAs).
- **Gather before mission dialogues:** before the host starts a conversation for a mission that is already in the journal, NOLA waits until every player is within about 15 m of the host (`gatherdlg`, `gatherdlgr`, `gathermax`). A toast in the top-right corner shows who is missing and how far away they are. Pressing the talk key again after 10 s starts the conversation anyway. Traders are never held, and joiners never wait.
- **Medic heal for joiners:** a joiner keeps the medic's dialogue, so the medic's free heal works (`vendsvc`). Other vendors still open their trade or upgrade window directly.
- **Host dialogues:** while the host talks to an NPC, the other players' characters are hidden and are placed beside the host when the conversation ends (`cinehide`).
- **Quest pickups collected by the host:** the host picks up scripted quest items such as Warlock's rifle and the psy emitter itself, so a joiner's pickup can no longer stall the quest (`qhostpick`).
- **Loot spawn points:** NOLA now knows the game's loot spawn points (`s2u_lootsp.tsv`). When one player takes an item from a spawn point, the item the other PC rolled at the same point disappears too, even if the two PCs rolled different items.
- **Downed teammates:** every other player gets a toast when a teammate goes down. A downed player who is stuck can hold **Home** for 5 s to be moved beside the nearest standing player (`downrescue`).
- **Hit reactions:** on the host, a player's character flinches when an NPC hits that player (`pahitnd`).
- **Co-op saves from your campaigns:** the first time co-op opens an empty Host save folder, NOLA copies your normal campaigns into it once (`csaveseed`). Your normal saves are never changed.
- **Voice lines:** when the host's NPC is cut off mid-line, the joiner's copy of the line stops too (`wvstop`).
- **Mutant voices:** the roars, screams, howls, growls and barks of the host's mutants are played for joiners too (`pamvoice`).
- **Enemies ignore downed players:** while a player is down, enemies within 150 m stop attacking them and pick the other player or nobody. They go back to normal 1 s after the player is up (`downaggro`). The change is undone before every save, and put back on the next load if the game closed while a player was down.
- **Quest conversations bring far players along:** when the host starts a conversation for any quest, not only the main story, a player who is far away is moved beside the host (`dlgpull`).
- **Mod sync warning:** NOLA warns in game when your mods changed but the mod sync was not re-run.
- **Support report (Ctrl+F10):** the first report is written at once and a fuller one 20 s later. Names, PC names and network addresses are removed from both.
- **Mutant ability effects reach joiners (`nabil`):** when a mutant's roar, or a psy strike such as Faust's, is aimed at a joiner's stand-in on the host, the host tells that joiner and the joiner applies the ability's non-damage effects (concussion, psy points) on their own PC if they are in range and, for abilities that need it (psy strikes, the Controller's roar), in sight of the caster. Abilities that play no animation and grabs are not covered yet.
- **Mod settings per player (MCM):** a mod listed with mode `profile` in `mod_meta.tsv` (the mod configuration menu, `MWS_MCM_C`) keeps each player's data in their own profile file, `SaveGamesNOLA\Client\Profile\<account>.sav`, named after the player's Steam account (else Epic account, else the install key in `vault_cid.txt`); a profile written under the install key is copied to the account once per setting group. At restore the profile replaces the campaign record's copy of those settings (except when the host's hashes are unknown and the record has them), and a changed capture refreshes the file. The file has the `.sav` extension on purpose, so Steam Cloud can carry it. See [Mod support](docs/MOD_SUPPORT.md#52-the-profile-scope).
- **Where a mod's data comes from (`modsub.trace`):** for 4 minutes after a join, every load or save request that reaches a player-scoped mod is logged with who triggered it (the game, NOLA's restore or NOLA's capture) and the size and hash of the data, so a settings overwrite can be traced to its source.
- **Backup copies of the co-op data files:** the co-op data file of each save (`NolaMeta\nola_<guid>.sav`) keeps its last three versions beside it as `.bak1` to `.bak3`. When the newest file cannot be read or belongs to another version of the save, the newest copy whose own stamp matches the save is used (`vault.meta_backup`). The copies stay on the PC (they are not `.sav` files) and are removed with the save's data.
- **Wandering lightning and fire balls stay in step:** the host sends the position of these balls near any player, not only near its own character, and a joiner binds its own ball to that stream, follows it smoothly and holds its own movement off so the two copies do not fight (`anomroamlock`). Which ball is a wanderer now comes from the game's data (the generator reads it from the `.cfg` files) and from observed motion instead of a fixed name list. The host also works out which player a ball that hunts artifacts should chase, by the rarity of the artifacts each player wears; it cannot steer the ball yet, so the ball keeps its own target.

### Fixed
- **Save/load follow, press-any-key & Steam SDR throughput:** Tuned Steam SDR `SendRateMin` (`1 MB/s`), `SendRateMax` (`4 MB/s`), and `SendBufferSize` (`2 MB`); gated host readiness past the "Press any key" screen; triggered immediate client loading screens on `#HLD` (`hostinvsave=1`) with `latestHostKh` cancellation guards; fixed death-screen quit/exit waits; and fixed recycled-pawn reload detection and `qdiv` midload crash guards.
- **Hub bunker auto-doors, exits & destructibles:** Excluded `OnTriggerExit` and `TriggerAction=1` exit triggers (`data/s2u_triggers.tsv`, `data/s2u_lockbehind.tsv`), stabilized `is_hub_autodoor()` (`Skadovsk_Radio`, `Shevchenko_Radio`, `NoonBase_Radio`, `RookieVillage_DoorOpener`, `BP_BunkerDoor_07_C`, hub `BP_BunkerDoor_06_C`), and added a `StartDestructActions` pre-hook (`dobj_hook_pre`) to catch instant-destroyed props.
- **NPC calm/wounded/mutant animation sync & floor snapping:** Added calm/combat weapon-down facing & `StateTag` reconciliation, `cw >= 1` `WakeUpWounded` & knockdown recovery (`ForceSetHP` clamp), modular looping mutant montage position/rate sync, `natfloor=1` height snapping, low-latency bullet hit delivery, and throwable TTL/replication fixes.
- **Join spawn placement (`overridePos`) & armor sync:** Clients patch host coordinates directly into the join save (`lshold`), with fixed remote armor redress and `body.armor_unmapped` diagnostics.
- **Save timeline:** a NOLA save record older than the game save it belongs to is ignored, so loading a save can no longer put a player back into an older state.
- **Doors:** a door whose closed position was recorded while it stood open corrects itself, a door that keeps opening and closing on its own stops syncing for the session after four changes in 10 s, and an opened door reaches the other players sooner (`doorfast`, `doorang`).
- **Time and weather:** a joiner whose clock drifts from the host's is brought back in steps of at most 15 game minutes (`syncslew`), and a weather change that does not take effect is forced after 5.5 s (`wxconfirm`).
- **Vendors and NPC copies:** NPCs that stop acting as vendors move and fight like other NPCs again, a vendor hidden by mistake comes back, NPC copies draw the host's weapon without an empty-hand flicker, pseudodog clones disappear together with the host's clones, fast mutants move more smoothly on joiners, and a copy that failed to appear is retried after 30 s (`natgiveup`).
- **Corpses:** a corpse the host emptied is emptied on the joiner only after the host has counted it again, and a looted corpse that has to be rebuilt keeps its loot.
- **Crash:** fixed a crash (stack overflow) in vendor matching.
- **Anomalies near the other player:** an anomaly that goes off, or a bubble that pops, near the other player is shared even when it is far from you (`anompeerr`). A shot from the other player pops a bubble that is only on your PC (`anomshotpop`).
- **Revive:** your weapon is drawn with its equip animation after you stand up.
- **Corpse loot and compass:** loot taken from the joiner's own copy of a body reaches the host, and the body's compass mark clears. A body that lost its search prompt gets it back.
- **Floating NPC copies:** an NPC copy that hovered above the floor on a joiner is put on the ground.
- **Missing head or arms:** the other player's character is checked after it is dressed, and hidden parts are shown again or the character is dressed once more (`pupparts`).
- **Joiner gear on a host rollback:** when the host loads an older save, a joiner keeps their own gear instead of taking the host's copy.
- **Quest events on load:** quest events that the loaded save already holds are not played again right after the load.
- **Dropped items:** NOLA tracks up to 200 dropped items instead of 60 (`idropmax`). Over the limit, only a drop far from every player is forgotten.
- **Late quest triggers:** a quest trigger that a joiner enters while the host has not loaded that area waits up to 10 minutes and fires when the host loads it. It is dropped if the joiner moves more than 50 m away.
- **NPC copies that fail to appear:** retries are spaced from 1.5 s to 30 s and then paused until the NPC or the joiner moves, instead of retrying all the time.
- **Dead NPCs stay quiet:** a dead NPC whose copy has to be made again is killed silently, so the death sounds and effects do not replay.
- **Items falling through the map:** a dropped item that falls through the floor is put back where it came to rest (`idropfall`).
- **Leftover dropped items:** after the other player picks up an item you dropped, a copy of it that stays or reappears on your ground within about 3 m is removed for the next 2 minutes, so it can no longer be picked up twice (`idroptomb`).
- **Mod state after a rejoin:** per-player mod state such as an equipped backpack (Backpacks PoNR) now comes back from the newest record. NOLA checks it after the restore, retries once, and shows a message if it still differs.
- **Quest rewards on a rejoin:** a quest reward a joiner already received (money or items) is no longer paid again when they rejoin a later host save.
- **Less traffic from dropped items:** the host sends only the drops that moved, plus the full list every 5 s and when it changes. A drop that keeps sliding is sent at most every 0.5 s (`idropdelta`, `idropslide`, `idropslidegap`).
- **Shared stash replaced by a joiner's own stash:** a joiner who opened the stash before the host had opened it once could commit their own save's stash as the shared one, and the host's stash was replaced on his next open. The joiner now waits until the host's stash is captured, every host wipe is backed up (`stashrestore` restores it), and a payload that never started from the host's stash is set aside instead of applied.
- **Faust's clones left bodies:** the clones Faust summons are now marked as clones on the host, like the pseudodog and cat clones, so a joiner no longer keeps a body or lootable copy of them. Clones are now recognised from the game's ability data for every summon ability, and psy phantom humans count as clones too.
- **Quick slots after a rejoin:** a joiner loaded the host's character block, so the quick slots were the host's. Your own four quick slots are now read from the newest save your game wrote, kept with your record, and written into the save before it loads (`lshold.quick`). Older builds ignore the extra record field.
- **Mod settings turning into the host's copy:** a joiner's MCM settings could become the host's copy shortly after the restore (the cause is not confirmed). The host reports hashes of its own copies. A joiner no longer uploads a copy of the host's mod data that the game loaded into the mod, and when the joiner's live data turns into such a copy NOLA loads the joiner's own data back (up to 3 times per mod, `modsub.leak`). A setting the player sets to exactly the host's value is left alone. Not checked in game yet.
- **Looted containers after loading a save:** loading a save puts back that save's lists of looted containers, picked-up artifacts, broken objects and world mod data at the moment the load starts, instead of after the world is up. A container looted after the save is full again and is no longer hidden while the world loads. If no load follows within 2 minutes, the previous lists are handed back (`loadswap`). Ported from Joao vitor alves's v1.6.1 fix ([issue #106](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/106)).
- **Upgraded items lost on restore:** the saved text of an item or of a box's contents was capped at 600 characters, so a fully upgraded exoskeleton armor was skipped on restore and a box with several upgraded items could lose their upgrades without a trace. A single item in your saved record or the stash may now be 2048 characters, and anything that does not fit in a list is logged (`istate.trunc`). Lists sent between PCs (box take/put keys, dropped items) keep the 600 character limit that older builds enforce, so a fully upgraded armor moved through them can still lose its upgrades. A peer on an older build still refuses single items over 600 characters.
- **Dropped item removed again:** an item restored on the ground after a host reload was removed by a later save and load while it lay there. The host now notes which drops lie on the ground at each save and keeps them (`drop.rb_keep`).

### Developer & Build
- **Join identity in logs:** each join logs `session.link` on both PCs with the host's process and log id, the hot-reload generation and whether it is a rejoin, so host and joiner logs can be paired.
- **Save format notes and tools:** `docs/SAVE_FORMAT.md` describes the save container, what the parser reads and which player fields a joiner's record restores (the table is checked by a test), `tools/savediff.py` compares two saves field by field (or a joiner's save against the host's), and the `savefile_corpus` suite runs parse, strip, splice and quick slot round trips on any folder of real saves (`NOLA_SAVE_CORPUS`, `NOLA_OODLE_DLL`). Save container facts are credited to the S.T.A.L.K.E.R. Save Editor project (see [Credits](CREDITS.md)).
- **Fast dev loop (`nola_pch.h` + `--fast` + `lld-link`):** Added precompiled headers (`src/nola_pch.h`), split `.paks_stamp`/`.data_stamp` CMake reconfigure inputs (`NOLA_LTO=OFF` auto-enabled for `lld-link` `--fast` builds while keeping LTO on `--release`/`nola_dist`), 2-wave `tools/refresh_gamedata.py`, and safe `on_shutdown` unhook sequencing enforced by `tests/hot/coverage.py`.
- **Faster `sync_modpack.py`:** a full modpack sync takes under a minute instead of about three. Base tables untouched by any mod are copied as they are instead of being parsed and rewritten, lines without a `//` comment skip the comment scan, mod paks unpack in parallel and are cached by content under `.tools\gamedata\modcache\`, the pak signature is hashed once per sync, and the slowest table generators start first. A quest delta found empty is remembered in `pack_data\delta_empty.txt`, so a later mod change that leaves quest inputs alone no longer rebuilds it.
- **Portable build CLI & expanded offline tests:** Replaced legacy build scripts with `python tools/build.py` (`--fast`, `--cached`, `--cache-ue4ss`, `--mods-dir`, `--mod-quests`, `--re-ue4ss`, `--release`, `--reconfigure`, `--target`, `--check-env`, `--dry-run`), consolidated flags into `data/flags.tsv`, dropped `MTU_SAFE` to `1150`, registered `alifenull.bones` in `data/hooks.tsv` (98 rows), and added `test_nat_bin`, `test_vault_timeline`, `test_sxreq`, `tests/m5` hub-autodoor / `dobj_hook_pre`, and `tools/check_ci_data.py`.
- **Undocumented settings fail CI:** `tools/check_ci_data.py` now fails when a user setting in `data/flags.tsv` has no row in `FLAGS.md`.
- **Tests and CI:** the Steam and network glue suites (`steam_glue`, `net_glue`) now run locally when `NOLA_BUILD_DIR` points at a build that has the PolyHook2 sources, the `lootsp` and `gather` suites are new, and the clang-tidy job is clean again.

## v1.6.1 (2026-12-09)

For STALKER 2 patch 2.1 (Steam build 26123434). Every player in the session must use this version: v1.6.0 and v1.6.1 cannot play together (the save and sync formats changed).

Previous version: v1.6.0.

### New
- **Joiners take damage:** NPCs and mutants now hurt joiners, with the game's own armor, bleeding and bone multipliers, for every joiner in a 3-4 player session ([issue #104](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/104)). Friendly NPCs fighting beside a joiner do not hit them. Set `natdmg=0` in `flags.txt` to turn it off.
- **Anomaly and grenade sync:** anomaly discharges set off by a bolt, a grenade or a player walking in now play for every player, and grenades thrown by one player explode for the others ([issue #112](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/112)).
- **Team marks:** each co-op player wears a colored arm band and head band so you can tell players from NPCs at a glance ([issue #85](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/85)). Thanks to MaksimsKu. Each player can opt out.
- **Faster sync everywhere:** the other player is drawn about twice as close to real time while walking (about 110 ms instead of 200-290 ms in our tests), with smaller position errors and no snapping ([issue #107](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/107)). Hits and friendly fire are sent every frame instead of 10 times a second; NPCs follow the host with less than half the delay and turn faster; doors, thrown items, moving anomalies, NPC voices and corpse loot update sooner. The network now runs at a steady 60 Hz, reacts the moment a packet arrives, and Steam can connect the PCs directly when possible.

### Fixed
- **Icarus vendors:** guests can talk to and trade with the Icarus vendors, including vendors that only exist in the host's world ([issue #124](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/124)). Thanks to Eena07.
- **Vendors on the joiner:** vendors such as Sidorovich are the same NPC for both players, sit in their chair instead of floating over it, and no longer snap back and forth.
- **Looted containers after loading a save:** loading a save restores which containers were looted at that point, so a container looted after the save is full again ([issue #106](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/106)).
- **Shared stash opened by the joiner first:** the stash stays shared, and what the joiner takes is gone for the host too.
- **Host crash on load:** fixed a host crash (stack overflow) while loading some saves.

### Known issues
- Vendor trades are local: each player buys and sells with their own money against their own copy of the vendor stock.
- Not tested live yet: the team mark opt-out, both players at one vendor at the same time, and 3-4 player sessions (covered by offline tests only).

### In this build (v1.6.x)
- Included: joiners take damage, anomaly and grenade sync, Icarus vendors, vendors on the joiner, the shared stash opened by the joiner first, the host crash on load, and looted containers after loading a save ([issue #106](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/106)).
- Faster sync, in part: remote players are drawn from arrival-stamped positions with smoothing, and doors, thrown items, NPC voice lines and corpse loot update sooner. Steam connects the PCs directly only over private (LAN) addresses and otherwise uses Valve's relay, so no public IP is shared (`steamice=2`). The network runs at 30 Hz (`iohz=30`), and the adaptive NPC motion smoothing is not included.
- Not included yet: team marks ([issue #85](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/85)).

## v1.6.0 (2026-11-27)

For STALKER 2 patch 2.1 (Steam build 26123434). Every player in the session must use this version.

Previous version: v1.5.2.

### New
- **Shared map pins:** player map markers placed on one PC now appear on the other players' maps ([issue #90](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/90)). Thanks to hmaiviet.
- **NPC sync overhaul:** story NPC and vendor copies now match the host look without local-only duplicate corpses, plus synced combat stances, hit reactions, short montage holds, hand-socket held props, 30/60 Hz bridge IO, and an O(1) object check to remove frame stalls.

### Fixed
- **Joiner hitboxes:** joiner shots now trace against the NPC's actual mesh and bones instead of a 45 cm cylinder, eliminating hits when aiming beside an NPC and applying accurate head/limb damage multipliers.
- **Quest pickups:** protected Warlock's rifle and the Emitter for native quest pickup ([issue #92](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/92)), and made relayed quest pickups wait for host item grants before advancing. Thanks to dreadnaughtgaming.
- **Dialogues:** kept the Varta Bravo Team Commander dialogue on the host ([issue #74](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/74)) and recovered guest dialogue answers if the follower view stays open. Thanks to dreadnaughtgaming.
- **Corpses & mutants:** stopped lingering aggro audio on dead mutant copies ([issue #72](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/72)) and restored synced corpses cleanly when guests leave and return to the area. Thanks to dreadnaughtgaming.
- **Chest throw duplication:** throwing an item out of a shared chest no longer duplicates it back into the chest on the next open ([issue #70](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/70)). Thanks to hmaiviet.
- **Distant player avatars:** preserved mesh visibility on distant player avatars so far-away joiners no longer show a grey dummy head ([issue #75](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/75)). Thanks to dreadnaughtgaming.
- **Solo play:** paused co-op item synchronization during solo play so single-player stashes and world items are untouched ([issue #83](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/83)). Thanks to dreadnaughtgaming.
- **Host loading screen & music loop:** kept the host loading-screen confirmation prompt by default, fixing the main menu music looping during gameplay ([issue #86](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/86)). Thanks to dreadnaughtgaming.
- **Installer:** avoided restoring an older NOLA install during uninstall ([issue #82](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/82)). Thanks to dreadnaughtgaming.

### In this build (v1.6.x)
- Included: shared map pins (several pins per player), the NPC sync overhaul, joiner hitboxes, quest pickups (in v1.6.x the host collects them itself), dialogues, corpses and mutants, chest throw duplication, distant player avatars, and the host loading screen and music loop fix.
- Not included yet: pausing co-op item sync during solo play ([issue #83](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/83)).
- Not applicable: the installer ([issue #82](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/82)). This build ships as a drop-in zip.

## v1.5.2 (2026-11-21)

Revive and sync fixes. Same game build as v1.5.1 (Update 2.1, Steam build 26123434). Every player must install the same version: v1.5.2 does not connect to older versions.

### Fixed
- **Revive medkit:** a medkit is no longer wasted when the rescuer moves after pressing F. If the rescuer was close enough when they started, the revive goes through even if they step away during the medkit animation ([issue #78](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/78)). Thanks to dreadnaughtgaming ([PR #79](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/pull/79)).
- **Downed players** no longer take damage: while waiting for a revive, and for a moment after getting up, enemy hits, anomalies and hazards no longer hurt you or wear down your gear, so there is no death loop right after a revive ([issue #76](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/76)). Bleeding out, or everyone going down, still ends the game as before. Thanks to dreadnaughtgaming ([PR #80](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/pull/80)).
- **NPCs in cover** now stand where the host sees them, instead of a few metres off for the guest ([issue #68](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/68)).

### New
- **Version check:** NOLA refuses to connect PCs running different NOLA versions and shows "Your radios are on different frequencies: install the same NOLA version on every PC!". Mixed versions caused many recent desync reports.

## v1.5.1 (2026-11-17)

A big fix update for reported issues. Same game build as v1.5.0 (Update 2.1, Steam build 26123434). Every player must install the same version.

### Fixed
- **Radiation after a load:** a guest no longer takes the host's radiation, hunger, thirst and sleep when the host loads a save; each player keeps their own ([issue #23](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/23)).
- **Moving anomalies** such as fire balls are now in the same place for every player ([issue #25](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/25)).
- **Guest look:** a guest wearing armour keeps the same suit after a long teleport or when far away, and changing armour shows the new suit to the others ([issue #36](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/36)).
- **Personal stash:** items a guest takes out or puts in now leave or reach the host's stash too, with no ghost items ([issue #42](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/42)).
- **Guest saves:** after an auto-reconnect the guest keeps their own inventory ([issue #48](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/48)); after a host quick-load the guest gets their own matching save ([issue #54](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/54)); loading an earlier save brings back the guest's inventory from that save ([issue #53](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/53)).
- **Dropped items** no longer multiply after save and load, and an item dropped after a save is gone when that save is loaded ([issue #49](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/49)). Items the host drops near a guest are no longer dragged around.
- **AI:** NPCs and mutants no longer freeze for a guest on a slow connection, and mutants attack a guest far from the host, up to the game's A-Life range of about 100 m ([issue #50](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/50)).
- **Guest shots** now hit running mutants and NPCs ([issue #55](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/55)).
- **NPC voices:** a guest no longer hears the same line twice, and a line the host skips also stops for the guest ([issue #51](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/51)).
- **Blowouts** start and end together for host and guest, also after the guest reloads during one ([issue #52](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/52)).
- **Picking up:** items on the ground stay still while a player takes them, and a sprinting guest no longer looks like they slide at high speed ([issue #56](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/56)).
- **Loot X mark** on a corpse disappears for the guest once the host has emptied it ([issue #57](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/57)).
- **Radiation revive:** a player downed by radiation no longer dies again right after being revived ([issue #59](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/59)).
- **Story scenes:** when the host's cutscene dialogue ends (for example Richter on the crane at the Slag Heap), the guest's copy closes too ([issue #60](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/60)).

### New
- The session log records whether each anomaly a player walks into hurt them, to help with reports like [issue #58](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/58).

### Known issues
- When the host talks to the bartender who calls you over in the first area, the guest does not see that dialogue ([issue #40](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/40)).
- Mutants farther than about 100 m from the host do not attack a guest: the game only runs AI that close to the host.

## v1.5.0 (2026-11-14)

A feature and fix update. Same game build as v1.4.2 (Update 2.1, Steam build 26123434). Every player must install the same version.

### Fixed
- **Guest crash** after travelling far across the map and back.
- **Frozen AI:** AI could stay frozen when a player went back to their own game after playing as a guest, if turning the game's AI back on failed once. It now keeps trying until the AI is back (related to [issue #41](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/41); [pull request #45](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/pull/45) by dreadnaughtgaming).
- **Story dialogues:** when the host is in a story dialogue, the guest's copy of it now shows the answers the host picks and closes when the host's closes. The guest's copy no longer takes over the dialogue or hides the host's answer menu.
- **Mutant in human clothes:** guests could see a mutant wearing human clothes (or a human with a mutant's body) when the host's game reused an NPC slot.
- **Dropped items:** an item dropped by the host could come back twice for a guest who walked away and returned, and a dropped item that disappeared next to a player (without being picked up) was lost for everyone. Both fixed.
- **Dropped artefacts** now show up for the other players.
- **PDA notes** added by host-only quest steps now reach the guests.

### New
- **Physics objects move on every PC:** props pushed, thrown or knocked over by a player, an explosion or a Poltergeist now land in the same place for everyone, and objects held by a Poltergeist float on every PC.

### Tests
- Regression test for the guest roster slot fix that shipped in v1.4.2 ([pull request #46](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/pull/46) by dreadnaughtgaming).

### Known issues
- A vendor can stand a few metres from where the host sees them, and can be out of place after the guest reloads a save in the middle of a session.
- When the host talks to the bartender who calls you over in the first area, the guest does not see that dialogue ([issue #40](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/40)).

## v1.4.2 (2026-11-11)

A fix update. Same game build as v1.4.1 (Update 2.1, Steam build 26123434). Every player must install the same version.

### Fixed
- **Steam join:** a guest who accepted a Steam invite (or used Join co-op) waited about 20 seconds on the loading screen and went back to the main menu. The guest now connects.
- **Hamster in Zalissya:** guests can talk to him and buy from him again ([issue #32](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/32)). The same fix applies to other calm NPCs whose dialogue did not open for the guest.
- **Guest crash** when a different campaign was loaded while already in the world.
- **Faceless player copies after a teleport:** after a downed player moved beside a teammate (HOME) or any long teleport, one or two faceless copies of a player could stay standing at the destination. They are now removed, for the host and the guests.

### Known issues
- A vendor can stand a few metres from where the host sees them, and can be out of place after the guest reloads a save in the middle of a session.

## v1.4.1 (2026-11-11)

Smoother NPCs for guests, a report key, and old co-op saves back after an update. Same game build as v1.3.2 (Update 2.1, Steam build 26123434). Every player must install the same version. Includes everything from the v1.4.0-beta.1 test build ([pull request #39](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/pull/39) by dreadnaughtgaming).

### Fixed
- **NPCs freezing, sliding and teleporting for guests:** the host sent each world update as one large packet that some routers, VPNs and mobile connections drop. Updates now travel as small packets and a lost one is repaired without a resend, every received update is used, and the smoothing of NPC movement adapts to the connection. Tested at 120-200 ms with packet loss.
- **NPCs invisible for a guest when the players are far apart:** far-away NPCs no longer block the ones near you from appearing.
- **An NPC the guest's game could not move was teleported many times a second:** it is retried at longer intervals instead.
- **Old co-op saves missing after an update:** since v1.3.1 co-op games are saved in their own folder (`SaveGamesNOLA`), so campaigns saved with older versions did not show in co-op. The first time you open co-op and its save folder is empty, NOLA copies your saves into it once. Your normal saves are not changed. `csaveseed=0` turns this off.
- **Revive medkit:** it is taken only when the revive request goes out, holding F no longer uses a second one, and a rejected revive gives the medkit back.
- **Trade screen for guests:** guests can open the trade screen at vendors and technicians in more cases, and a failed trade request brings the dialogue answers back (related to [issue #32](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/32)).
- Story NPCs whose interaction was paused get it back even when the first try fails; a door lock the game refuses is retried; broken, oversized or old network packets are dropped safely; leftover main menu refreshes no longer run in the world.

### New
- **Report key Ctrl+F10:** when something goes wrong, press Ctrl+F10. NOLA writes one file to `C:\nola_bridge\reports\`, shows its name on screen, and adds what happens in the next 20 seconds. Send us that file.
- **Session log:** NOLA keeps a log of each session in `C:\nola_bridge\logs\` (the last 5 sessions). After a crash, send the newest one before you start the game again.
- **Privacy:** IP addresses, Steam IDs, your Windows user folder, PC names and player names are masked in both files. Nothing is sent anywhere by itself.
- **No bleed-out timer:** a downed player stays down until a teammate revives them with F + a medkit. If every player is down, the team restarts from the host's last save. The host can bring back a timer with `downsecs` (for example `downsecs=30`).
- **Hold HOME for 5 seconds while down** to move beside the nearest standing teammate (you still need a revive).
- **"<name> is down!"** is shown to the other players.

### Known issues
- A vendor can stand a few metres from where the host sees them, and can be out of place after the guest reloads a save in the middle of a session.

## v1.3.2 (2026-11-04)

Fixes five reported bugs. Same game build as v1.3.1 (Update 2.1, Steam build 26123434). Every player must install the same version.

### Fixed
- **Guest locked out behind code doors:** when the host entered a door code (for example 2605 in Nestor's quest) and walked through, the door closed behind the host and the guest could not open it. Doors and areas that close behind the player now stay open until every player is inside, for every such door in the game. ([issue #29](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/29))
- **Guest dies after disarming the mill grenade trap:** disarming a tripwire grenade in the old mill set the grenade off on the host's side. Disarming now works the same for everyone. ([issue #37](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/37))
- **Partner icon disappears from the compass:** the partner icon no longer vanishes and comes back, near or far. ([issue #22](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/22))
- **Main menu stops responding after toggling co-op:** switching co-op on, off and on again quickly no longer freezes the menu. ([issue #21](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/21))
- **No information when a partner is down:** a downed player sees a countdown, the partner sees "Press F to revive (uses a medkit)", and everyone sees who revived whom. ([issue #20](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/20))

## v1.3.1 (2026-11-01)

Fixes [issue #18](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/18) and lost loot, and makes IP play easier for groups. Same game build as v1.3.0 (Update 2.1, Steam build 26123434). Every player must install the same version.

### Fixed
- **Joiner always hungry and sleepy:** when the joiner's game clock was ahead of the host's, the clock sync set it back, the game counted a whole day passing, and hunger and sleepiness filled up again right after eating or sleeping. The sync no longer moves the clock back. ([issue #18](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/18))
- **Items next to a picked-up item vanished:** picking up one item could hide an identical item lying close to it, for every player. Now only the item you took is removed. Fix by Sternab.

### New
- **IP play with several PCs:** the installer asks for the IP address of every PC that may host, separated by commas. Every player can type the same list, their own address included. Join co-op tries each address until a host answers; Host co-op ignores the list. See `netpeer` in [Flags](FLAGS.md).

### Removed
- The `devdlc` developer switch. NOLA never touches DLC ownership: every player needs their own copy of the game and of every DLC the host uses.

## v1.3.0 (2026-10-31)

This update is about the enemies, mutants and bodies a joiner sees, and about not losing things. It also fixes parts of [issue #16](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/16). The game build stays Update 2.1 (Steam build 26123434). Every player must install the same version.

### Fixed
#### Your character, saves and items
- **Rejoin keeps money and items:** A joiner who leaves and joins again now keeps their money and items on saves made by game patch 2.1. Before, every 2.1 save fell back to a basic restore that lost them. ([issue #16](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/16))
- **Items dropped by a joiner:** If the host loads an older save from before it picked up a joiner's drop, the drop comes back on the ground instead of being lost. Taking two stacked drops at once, or holding F to use one from the ground, now gives the right count. ([issue #16](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/16))

#### Loading and cutscenes
- **Host load freeze:** Loading a save on the host no longer hangs on a stuck loading step. The press-any-button screen after a load now closes by itself in about 30 seconds (it used to wait for a key, and joiners could be let into a frozen world).
- **Esc menu in cutscenes:** Opening the Esc menu during a cutscene no longer freezes the host's game time.

#### Enemies and mutants on a joiner's screen
- **Every nearby enemy is there:** A joiner now sees every enemy and mutant the host has near each player. Before, only the 8 nearest were sent: in a live check 7 of 15 bandits were missing, now none. ([issue #16](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/16))
- **Enemy health and death:** An enemy's health follows the host, and it dies right after the host's copy dies. Deaths now play the normal death instead of the burn animation. ([issue #16](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/16))
- **Bloodsuckers:** A bloodsucker that is cloaked for the host is cloaked for the joiner too, and visible when the host sees it. ([issue #16](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/16))
- **Enemy shots:** Joiners now see the bullets of enemies shooting, not only the muzzle flash.
- **Hits:** When a joiner shoots an enemy it flinches and bleeds like it does for the host.
- **Double enemies:** A real enemy and its copy no longer stand in the same place after a reload or a late stream-in.
- **No more rubber band:** Enemies that move on a joiner's screen are no longer pulled back to an old spot by the game.
- **Enemies around a far joiner:** When a joiner is far from the host, for example in a village, the enemies and NPCs around the joiner now appear for the joiner.
- **Leftover props:** Props left behind by a finished NPC action are removed on joiners.

#### Dead bodies
- **Missing corpses:** Bodies that were already lying near a player are now sent to every joiner. Before, some never showed up.
- **Corpses far away:** A body the game removed while a joiner was far away comes back when the joiner returns, in the same place and pose as the host's body.

#### Looks and animation
- **Floating weapons:** The weapon of a hidden NPC no longer floats in the air on a joiner's screen.
- **Enemy looks:** Vests, coats, mutant skins and other look parts now match the host's, and blood and damage marks on a body are copied.
- **Cover:** Enemies in cover keep the cover animation instead of standing up in the middle of it. Not perfect yet, see known issues.
- **Legs:** Walking and running enemies and dogs move their legs in step with the body more often. Fast running can still slide a little.

#### Story and missions
- **Host-only mission objects:** A joiner can no longer touch a mission object that the host's story runs (for example the scanner in the first mission). A short HUD text says why. The object's state (hidden, on, broken) is sent from the host to every joiner.
- **Trigger areas:** A joiner who stands inside a quest trigger area now counts for the host's quest, and the host stays inside while any joiner is in it.

### Also in this build
These changes are in v1.3.0 but were not checked in a live session yet:
- Story quests are run only by the host. Joiners get their effects, dialogs and events from the host.
- Enemy copies on a joiner's screen are neutral to everything, so they no longer fight each other or the local townsfolk.
- A wounded enemy on the host also lies wounded on the joiner, and gets up when the host's one does.
- The bar cutscene in the first story part waits for the host's dialog before the joiner moves on.

## v1.2.1 (2026-10-28)

This update makes NOLA work on the new STALKER 2 game patch (Update 2.1, Steam build 26123434). With v1.2.0 on the new patch the co-op entries were missing from the main menu. Every player must install the same version, and v1.2.1 needs the new game patch.

### Fixed
- **Game patch support:** every game address the mod uses was moved to the new patch, so all co-op features turn on again, including corpse sync and container loot sync.
- **UE4SS start crash ([issue #7](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/7)):** the two UE4SS signature files (`GUObjectArray.lua`, `ProcessLocalScriptFunction.lua`) were updated for the new patch. You no longer need to set `HookProcessLocalScriptFunction = 0`.
- **Quest sync:** the quest sync data was rebuilt from the new patch, so the quest steps the patch changed or added stay in sync between players.

## v1.2.0 (2026-10-25)

This update is about how your friends look and move in your game: the other players' characters now use far more of the game's own animations. It also fixes the problems reported in [issue #6](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/6). Every player must install the same version.

### Fixed (issue #6)
- **Movement delay and fast catch-up:** when updates from the other player arrive late, their character keeps moving smoothly instead of freezing and then racing to catch up.
- **Invisible tutorial monster:** the monster after the bunker in the tutorial could hurt and kill a joiner without being visible to them. A joiner now only takes damage from enemies the host also has.
- **Partner gunshots:** you now hear the other player's gunshots and see the muzzle flash and the shot on their character.
- **Connection drops:** a joiner no longer hangs on the loading screen when the host loads. A joiner's game is saved when they leave, and their own worn gear is restored when they join again, so they don't come back holding items they never looted.
- **Death screen:** a co-op death shows the real cause (or the game's default text) instead of always "shot".

### New
- **Friends on the compass:** each other player shows as a marker on your HUD compass at any distance, and it follows them as they move.

### Your partner's character
- **Aiming and lowering the weapon:** rifles and pistols are held up in the aiming pose; pressing H lowers the weapon into the relaxed pose. In a safe zone the weapon is hidden, as it is for you.
- **Shooting:** each shot plays the game's own fire animation for that weapon, on the body and on the gun. The Mosin shows its bolt cycle.
- **Reloads:** rifles, shotguns, the SVD and the PKP play the body and weapon reload together, and the pistol stays in the hand while reloading.
- **Pistol, knife and bolt grips:** proper pistol grip, the game's knife grip (standing, walking, crouched) and a visible bolt in hand. With a detector out, the detector is in the left hand and the bolt in the right.
- **Movement:** lean left and right, crouch and stand-up transitions, smoother blends, vaulting over obstacles instead of through them, and ladder climbing with hands on the rungs.
- **Standing still:** feet stay planted. Before, the legs kept shifting as if the ground height was changing.
- **Stashes and bodies:** a partner who opens a stash crouches and searches for as long as it is open, then stands up when it closes. Searching a body plays the search animation.

### Known limits
- No crouch-walk animation: the game has none for other characters, so a crouched partner slides along with still legs.
- Throwing the bolt uses the rifle grenade-throw motion.
- Not yet tested in a live session: a grenade throw seen on the partner.
- Movement smoothing over the Steam relay is in this build, but the remaining delay there was not measured (testing used LAN).
- Four and five player sessions are still lightly tested.

## v1.1 (2026-10-21)

### Fixed
- **Ghost enemies:** some enemies (the tutorial bandits, the bandits attacking Zhorik in Zalissya) showed up only for joiners, standing still with no health. They are gone now: joiners see the same enemies as the host.
- **Stash window closing:** after one player emptied a stash (for example the mobile lab stash), the next player's window kept closing. It now opens, empty.
- **Shared stashes and boxes:** items a player puts into a stash or box now show up for everyone. Taking an item removes it for everyone, and only the player who took it gets it.
- **One player per box:** while a player is looking at or using a box, the others can't open it, the same as items on the ground.
- **Items keep everything:** items put into a box or dropped on the ground keep their condition, upgrades, attachments, loaded ammo and ammo type for the other players.
- **Dead bodies:** bodies no longer vanish from a joiner's screen when the host walks far away. They stay while any player is near them.
- **Quest sync:** quests no longer drift apart between host and joiner, and the joiner no longer reloads two or three times in a row to catch up.
- **Zhorik event and story characters:** characters that a quest spawns (Zhorik and his attackers in Zalissya, and others like them) now appear correctly for joiners, so these events play out for everyone.
- **Self-contained install:** every data table the mod needs is now inside the mod itself, so nothing depends on extra files in the bridge folder.

### Known issues (planned for v1.2)
- Joiners see NPC animations reset now and then.
- On a joiner's screen, enemies that die sometimes play the anomaly death animation instead of the right one.
- The compass shows no direction marker for nearby enemies.
- Some enemy animations on a joiner's screen stutter or skip a frame.

## v1.0 (2026-10-21)
First release.

---

[← Back to the overview](README.md)
