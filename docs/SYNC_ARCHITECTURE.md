# Co-op Synchronization Architecture

This document describes NOLA's core runtime synchronization protocols and hardening layers across inventory, artifacts, Wwise audio, async save pipelines, and world/AI replication.

See also: [DATA_DESIGN.md](DATA_DESIGN.md) (embedded tables vs. reflection), [MOD_SUPPORT.md](MOD_SUPPORT.md) (runtime overlays & ZoneKit isolation), and [RELEASE.md](RELEASE.md) (runtime file classes).

---

## 1. Shared Stash 1-at-a-Time Lock (`src/s2m_vault.cpp`, `src/s2m_items.cpp`)

Hub player stashes (`PlayerStash`) are synchronized as an authoritative full-`IState` snapshot (`S1;<count>|<encSid>;...`) persisted on the host (`vault\shared_stash.txt`) and arbitrated by a strict host-owned 1-at-a-time lock (`sharedstash=1`).

### Wire Protocol
| Tag | Direction | Payload | Purpose |
|---|---|---|---|
| `#SS` | Host → All | `<holder>\|<ver>\|<state>` | Authoritative lock state: `holder` (`-1` free, `0` host, `>0` client PID), monotonic `ver`, `state` (`0` free, `1` open, `2` committing). |
| `#SC` | Client → Host | `0` / `1\|<claimSeq>\|<cver>` / `2\|<txSeq>` | Client idle release (`0`), open claim + heartbeat (`1`), or commit-in-progress (`2`). |
| `#VB` | Client → Host | `SP\|<seq>\|<cver>` | Pull request on connect/reload or stale version detection. |
| `#VB` | Client → Host | `TS\|<seq>\|<idx>/<tot>\|<chunk>` | Chunked (200 B, max 512 chunks) edited `S1` stash upload after client closes stash. |
| `#VB` | Client → Host | `TK\|<ver>\|<idx>` | Chunk acknowledgment for host → client `SR` download. |
| `#VA` | Host → Client | `SE\|<seq>\|<ver>` / `SR\|<ver>\|<idx>/<tot>\|<chunk>` | Confirms client is already up to date (`SE`) or streams latest `S1` snapshot (`SR`). |
| `#VA` | Host → Client | `TA\|<seq>\|<idx>\|<doneVer>` | Chunk ack for client `TS` upload; final ack carries `hv.stRxDoneVer` (the newly committed host version). |

### Concurrency, Tiebreak & Stale-Version Guards
- **Simultaneous open (`<150 ms` RTT tiebreak) & `verStale` kick**: Host grants the lock to the first claim arriving while `lockHolder == -1 && lockState == 0` (and rejects claims whose `cver != H.stash.ver`). If a client already opened its local stash UI during the RTT window and subsequently receives `#SS` showing another holder (`lockBusy`) or a newer version (`verStale`, `ssVer != 0 && ver != ssVer`), `client_stash_tick()` immediately calls `close_loot_ui()`, clears `openSnap`/`liveSnap`, skips upload, and displays a toast.
- **`stRxDoneVer` fast unlock**: If a client's `#SC:2|<seq>` arrives after the final `TS` chunk was already assembled and committed (`hv.stRxSeq == seq && !hv.stRxOn && hv.stRxDoneVer != 0`), `host_in_sc()` releases the lock immediately (`commit_already_done`) instead of re-entering state `2`.
- **Timeouts & disconnect recovery**:
  - `kLockHbTimeout = 5.0 s`: releases state `1` if the client stops sending `#SC:1` heartbeats.
  - `kLockCommitTimeout = 25.0 s`: releases state `2` if a `TS` upload stalls.
  - `kTxTimeout = 25.0 s`: aborts stalled chunk transfers (`SR`/`TS`).
  - Peer disconnect (`p.state != Peer::up`): immediately calls `host_release_lock("peer_disconnect")`.

### Container Latch & Legacy Lock Bypass
- **Latched `{stashWidget, stashCtr}` (`src/s2m_items.cpp:3045-3106`, `openStash`)**: Tracks the visible `InventoryNew` widget and its native container pointer (`widget + 0x6e0`) as soon as `interacted()` identifies `PlayerStash`, holding the latch until the widget hides or a non-stash actor is interacted with. This keeps shared stash detection working even when `locks=0`.
- **`PlayerStash` `#K`/`#KH` & `taken` bypass (`src/s2m_items.cpp:4533,4569,4719`)**: When `sharedstash=1`, `PlayerStash` is excluded from legacy world-container `#K`/`#KH` holds and `taken` suppression so `#SS`/`#SC` is the single source of truth.

---

## 2. Count-Based Artifact Sync (`src/s2m_items.cpp:5150-5465`)

Artifact spawner sites are mapped to 1-based row indices (`1..85`) in `data/s2u_artspawn.tsv` (matched within `artrad`, default `2500` cm).

- **Modes & flags**:
  - `artsync=0`: disabled.
  - `artsync=1`: legacy sync.
  - `artsync=2` (default in host/client role TSVs): count-based spawner tracking over `#AL`.
  - `artperplayer`: when `0`, each client hides `max(0, totalTaken - mine)` live `Artifact` actors at that place (deterministically sorted by actor name) so multi-artifact sites deplete 1-for-1 across the squad; when `1`, picking up one artifact (`mine >= 1`) hides all remaining artifacts at that site for the picker.
- **Wire format**:
  - Host → Clients: `#AL:<place>` (when `count == 1`) or `#AL:<place>:<count>` (when `count > 1`), `.`-separated.
  - Client → Host: `itemSendI("A", place, "x", "1", true)` increments host `P.taken[place].count` and refreshes cooldown (`artcool`, default `5400` game seconds).
- **Destroyed-actor `recordPickup` fix (`src/s2m_items.cpp:5348-5406`)**: Some artifacts relocate near the world origin on pickup (`|x| + |y| < 1000`, `"sumiu"`), while others are destroyed outright and vanish from `E().all("Artifact")` (`"sumiu do mundo"`). Both paths route through `recordPickup()`, guarded by `artquiet` (`20` s post-load/teleport) and `artreach` (`600` cm proximity) so streaming unloads never count as pickups.
- **Client `myPend` RTT guard**: When a client picks up an artifact at `place`, it sets `P.myPend[place] = {expTot, now + 5.0}` and computes `totalTaken = max(hostCount, expTot)` until `#AL` catches up (or 5 s elapses), preventing a 1-tick unhide flicker during round-trip latency.
- **4-column persistence (`art_taken.txt`)**: Saved on host as `<place>\t<until>\t<count>\t<myCount>` (backward-compatible with legacy 2-column files) so host `myCount` survives restarts and reloads.

---

## 3. Wwise `AK::SoundEngine::PostEvent` Audio Sync (`src/s2m_audio.cpp`)

Detector beeps and player campfire guitar audio are synchronized via a single native detour on `AK::SoundEngine::PostEvent` and carried on wire tag `#DB:<idx>,<seq>;...` (registered in `data/mc_tags.tsv`, 0.6 s transmit window, capped at 8 queued entries).

- **Hook installation (`db_install`)**: Resolves the mangled Wwise export `?PostEvent@SoundEngine@AK@@...` via `GetProcAddress`, falling back to signature-verified RVA `0x271aed0` (`data/buildchk.tsv`). Cleanly unhooks on shutdown (`g_dbShuttingDown`).
- **49-entry compile-time FNV-1 table (`kDbEvs`, `static_assert(kDbEvCount == 49)`)**:
  - Computes lowercase 32-bit FNV-1 short IDs (`ak_fnv1`) at compile time.
  - **Indices `0..5` (6 Detector Beeps)**: `SFX_AnomalyDetector_Signal` (kind `2`, gated by `padetanombeep`) plus 5 artifact detectors (`Bear`, `Echo`, `Gilka`, `Oko`, `Veles`, kind `1`, gated by `padetbeep` + `IsDetectorInHands`). Rate-limited to **8 Hz** (`125 ms` minimum interval via `g_dbLastDetMs` CAS).
  - **Indices `6..48` (43 Campfire Guitar events)**: Chords, glissandos (kind `4`), and foley (kind `3`), gated by `paguitar`.
- **Lock-free double-buffered `localPawn` AkComponent filter**: Every 250 ms on the game thread, `db_refresh_local_ak()` collects up to 16 `UAkComponent*` addresses belonging to `localPawn`, its `GetAttachedActors`, and its `ChildActorComponent`s into the inactive slot of `g_dbAkBuf[2]` and publishes `g_dbAkIdx` with release semantics. Inside the detour (which runs on arbitrary threads), `in_gameObjectID` is checked against the active snapshot. Guitar events require a strict match so NPC campfire guitars never transmit, and a `thread_local bool t_dbInMirror` guard prevents remote playback from echoing.
- **CAS-bounded MPSC ring buffer**: `db_post_event_detour()` reserves slots in a 64-entry ring (`g_dbRing`) using a CAS loop on `g_dbRingWrite` bounded by `g_dbRingRead` (incrementing `g_dbDropCount` on overflow) and publishes `slot.ready` with release ordering. `db_drain_tx()` drains it on the game thread and triggers `x0::io_urgent("db")`.
- **Time-sliced guitar preload & spatial playback**: Receiving `SFX_GP_CA_Foley_Git_Take` (idx `31`), `SFX_GP_Foley_Git_Sit_Down` (idx `36`), or any guitar event when `!preloadDone` starts `db_preload_step()`, loading 3 `UAkAudioEvent` assets every 80 ms (~1.2–1.5 s total for all 43 events) to eliminate first-strum hitches. Remote playback invokes `AkGameplayStatics::PostEventAtLocation` at the puppet's `jnt_item` socket (detectors, fallback `z + 40` cm) or puppet world position (guitar).

---

## 4. Async Host Save Pipeline & Client UI Protection (`src/s2n_join.cpp`, `src/s2m_save.cpp`, `src/s2m_save_x0.cpp`)

- **Serialized `HostWorker` FIFO thread (`src/s2n_join.cpp:317-446`)**: Heavy host save operations — join-snapshot packaging (`Job::HostDo` → `host_do`) and world-package save freezes (`Job::WpFreeze` → `wp_freeze_do`) — execute sequentially on a single dedicated worker thread backed by a mutex/condvar `std::deque<Job>`. This keeps disk I/O, Oodle compression, and save stripping completely off the game thread while guaranteeing that `host_do` and `wpFreeze` never race on save files.
- **Non-blocking game-thread polling**: `s2m_save.cpp` initiates freezes via `wpFreezeBegin()` and polls completion via `wpFreezePoll()` (`src/s2m_save.cpp:1644-1686`). Completed results are retained in `wpDone` (capped at 64 entries in `wpDoneOrder`).
- **Client `uiBusy()` autosave deferral (`src/s2m_save_x0.cpp:701-704`, `src/s2m_save.cpp:2079`)**: Before triggering a client SP-backup autosave in response to a host save, `s2m_save.cpp` checks:
  ```cpp
  s2m_lock::vend_trade_open() || s2m_lock::in_vendor() || s2m_lock::host_dlg_open() || s2m_items::invOpen()
  ```
  If any vendor, technician upgrade, dialog, or inventory UI is active, the autosave is deferred until the UI closes, preventing mid-upgrade/trade state loss or UI lockups.

---

## 5. World, AI & Combat Sync Hardening

### 5.1 Rat Swarms (`src/s2n_nat.cpp:5826-6002`)
- **Hook**: Detours `UAISwarmComponent::SimulatePart2` at RVA `0x2552C4E` (verified via `sp2_buildchk_ok` + 32-byte prologue check, registered in `data/buildchk.tsv`).
- **Client → Host damage**: On mirrored swarm copies (`cp_find_actor`), `sp2_detour()` reads `curAlive` (`+0x294`), `killed` (`+0x298`), `killer` (`+0x2A0`), and `total` (`+0x2A8`) under SEH. When the local player kills rats, it computes proportional damage `(killed / total) * hpMax` (plus `+1.0` on wipe) and queues a synthetic `#MD` damage event (`ty=6, src=4`), then zeroes `+0x298` after calling the trampoline so local swarm count stays host-driven.
- **Visual convergence (`swarm_set_alpha`)**: On both host and client HP updates, `swarm_sync_actor()` computes `targetAlive = round((hp / mh) * total)` and calls `swarm_set_alpha()`, which marks `delta = curAlive - targetAlive` entries in `impactIdx` (`+0x8D0`) with `0xFF`, sets `+0x298 = delta`, invokes `g_sp2Tramp`, and clears `+0x298`.

### 5.2 Zombies (`src/s2n_nat.cpp:774-856, 3404`)
- **Native bit replication**: `is_zombie_seh()` reads the native zombie flag `(entity+0x81) & 0x80` (where `entity = *(actor + 0x650)`). Host packs this into bit 14 (`kHostZombie = 1u << 14`) of NPC sync flags, and clients apply it via `set_zombie_seh()`.
- **`StealthKill` death path**: Ordinary gunfire damage (`BriefDamageData[0x21] = 2`) only knocks zombies down so they stand back up. `kill_gun()` detects zombified NPCs (`forceZombie || is_zombie_seh(a)`) and sends `ReceiveDamageStruct` with `BriefDamageData[0x21] = 46` (`StealthKill`). On fallback retry, `kill_copy()` clears the zombie bit (`set_zombie_seh(a, false)`) before fallback kill.

### 5.3 Loot Crates (`src/s2m_world.cpp:1082, 1125-1183`)
- Destructibles whose `data/s2u_destruct.tsv` entry has `phases > 1` are flagged as `loot_crate`.
- On remote break replay (`dg_apply`), `loot_crate` bypasses `StartDestructActions` (which would locally spawn a duplicate crate loot drop) and directly runs `dg_replay()` — playing the crate's Niagara VFX and Wwise SFX (rate-limited by `dobjfxmax=4/s`) and hiding/disabling collision via `dobj_hide()`. The authoritative items arrive exclusively through the ground-loot channel.

### 5.4 Post-Death & Hidden NPC Audio Silence (`S1.1–S1.4`)
Implemented across `src/s2n_nat.cpp:1053-1111, 7254, 9776`, `src/s2m_pop_x0.cpp:197-250`, and `src/s2m_bodies.cpp:143`:
- **S1.1 (`mute_ak` / `quietAudio`)**: Enumerates existing `UAkComponent`s via `K2_GetComponentsByClass` (never `StopActor`), setting `SetOutputBusVolume(0.0f)` + `Stop` on mute and restoring tick/active/volume `1.0f` on unmute **only if `IsAlive()` (`alive_of`) is true**.
- **S1.2 (`Mesh->bPauseAnims`)**: Stops AnimNotify footsteps/foley on hidden A-Life NPCs via `bPauseAnims = true` (never `StopLogic`) and explicitly resets `bPauseAnims = false` on unhide, AI handoff, and puppet adoption.
- **S1.3 (`silentCorpse`)**: Suppresses loud death-FX playback when killing newly-adopted or still-hidden copies (`now - e.takeAt < 0.5 || !e.shown`).
- **S1.4 (`IsAlive` unmute guards)**: Prevents corpses or dead A-Life actors from ever being unmuted during visibility transitions.

### 5.5 Doors (`src/s2m_world.cpp:756-1010`)
- **`doorrot=1`**: Host rotates batches of `kDoorRotBatch = 4` changed/open doors every 2 s into `#O:` so doors that were opened before a peer streamed into a World Partition cell converge automatically.
- **`quiet_until` & deferred `y0`**: Applying a remote `ForceOpenDoor` / `ForceCloseDoor` sets `s.quiet_until = now + 2.0` so the door's swing animation is not re-detected as a local toggle. If `ForceCloseDoor` runs on a previously unseen door, baseline leaf yaw capture (`y0`, `has_y0 = false`) is deferred until after the 2 s settle window.

### 5.6 Glass & Destructibles (`src/s2m_world.cpp:1097-1102`)
- `dobj_hidden(o)` checks `bHidden` (falling back to `IsHidden()`) consistently across destructible discovery, pending verification, fast-path checks, and re-hide scans (`lines 1268, 1286, 1433, 1449, 1490, 1580, 1668`), preventing already-broken glass panes from re-triggering or flickering.

### 5.7 Host & Companion Compass Marker Cleanup (`src/s2m_pcompass.cpp`, `src/s2m_strip.cpp`)
- **Save stripping (`src/s2m_strip.cpp:2060`)**: Strips both synthetic `PartyLeader` markers (`pcomp::synthetic`) and synthetic `DeadBody` markers (`pcomp::is_dead_synthetic`) from `S_Marker` when preparing world-package saves so stale markers never bake into client saves.
- **Live deduplication & recreation (`src/s2m_pcompass.cpp`)**:
  - `find_recs()` detects and deletes duplicate synthetic `PartyLeader` records per view.
  - `s2m_pcompass_before_save()` is guarded to the game thread and holds marker creation for `kSaveHold = 2.0 s` across saves.
  - **On jumps `> 25 m` (`2500 cm`) or World Partition cell rebucket**, markers are deleted and recreated (`recreate-del` + `recreate-add`, throttled to 1 s) so the compass/world-map UI never strands a marker in an old cell.

---

## 6. Join-Time Spawn Placement (`lshold` `override_pos` / V2 Splice `overridePos`)

Implemented across `src/s2m_lshold.cpp`, `src/s2m_lshold_logic.h`, `src/s2m_wsplice.cpp`, and `src/s2m_savefile.cpp`:

- When a client receives the host's world package during `lshold`, `lsh::override_pos_ok()` checks whether a recent, valid host position snapshot (`sn.ok`, within safe Z bounds `killz`..`kztop`) is available.
- If valid (`override_pos=1`), the worker passes `(ovX, ovY, ovZ)` into `s2m_wsplice` / `s2m_savefile::patch_pos()`, overwriting the client's player spawn coordinates inside the spliced `.sav` **before** the game loads the world.
- This lands the joiner beside the host on initial spawn without waiting for a post-load cross-map teleport.

---

## 7. ZoneKit `UModWorldSubsystem` Co-op Isolation (`src/s2x_modsub.cpp`, `src/s2m_vault.cpp`)

To support UE5 ZoneKit mods cleanly in co-op (see [MOD_SUPPORT.md](MOD_SUPPORT.md#5-zonekit-umodworldsubsystem-co-op-isolation)):

- **`vaultmodsub=1` (`hc=1`):** On clients, NOLA intercepts `OnSaveDataLoaded` for non-denied `UModWorldSubsystem` classes so the host's `.sav` subsystem blobs do not clobber per-player client state (e.g., Backpacks PoNR `#2022`).
- **Vault V1 persistence:** Client subsystem blobs are serialized alongside inventory/vital records in the host's Vault V1 payload as `;M|<ClassPath>|bin|<Base64Url>` entries and restored automatically on rejoin or reload.
- **`vaultmodsub_deny` (`hc=1`, default `PIR_ModWorldSubSystem_StashRework_C`):** Comma-separated class-name or path-segment substrings (restricted to `[A-Za-z0-9._-,:]` — no `/`, `;`, or spaces) identifying world-scoped subsystems that should keep the host's `.sav` state.

---

## 8. Steam SDR Save-Transfer Tuning & Performance Coexistence

- **Steam SDR throughput (`src/s2r_steam.cpp`, `src/s2r_net.cpp`):** Globally tunes `ISteamNetworkingUtils::SetConfigValue` to `SendRateMax = 4 MB/s` (`SDR_SEND_RATE_MAX_BPS`) and `SendBufferSize = 2 MB` (`SDR_SEND_BUFFER_SIZE_B`), combined with bounded in-flight `SaveXfer` pacing (`serve_checked` / `tick_checked`) and `MTU_SAFE = 1150` (`FRAG_SLICE = 1140`) for fast, drop-free join save transfers over Steam SDR and VPN tunnels.
- **Tier-1 Performance CVars & `Stalker2PerfFix` coexistence (`src/s2x_ue.cpp`):** `perfcvar=1` (`hc=0`) applies 9 safe UE5 parallel render/FX/audio CVars once per world epoch via `KismetSystemLibrary` (0 new EXE RVAs) only when each CVar still holds its stock value. If `Stalker2PerfFix` (`version.dll` + `Stalker2PerfFix.ini` or `Stalker2PerfFix.log` next to `Stalker2-Win64-Shipping.exe`) is detected, NOLA logs `perf.sibling_detected mod=Stalker2PerfFix` and yields automatically.
