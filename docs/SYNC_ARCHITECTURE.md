# Co-op Synchronization Architecture

This document describes NOLA's core runtime synchronization protocols and hardening layers across inventory, artifacts, Wwise audio, async save pipelines, and world/AI replication.

See also: [DATA_DESIGN.md](DATA_DESIGN.md) (embedded tables vs. reflection), [MOD_SUPPORT.md](MOD_SUPPORT.md) (runtime overlays & ZoneKit isolation), and [RELEASE.md](RELEASE.md) (runtime file classes).

---

## 1. Shared Stash 1-at-a-Time Lock (`src/s2m_vault.cpp`, `src/s2m_items_loot.cpp`)

Hub player stashes (`PlayerStash`) are synchronized as an authoritative full-`IState` snapshot (`S1;<count>|<encSid>;...`) persisted in the host's single-envelope `NENV` world snapshot (`Host.world` inside `Host\NolaMeta\nola_<hguid>.sav`) and arbitrated by a strict host-owned 1-at-a-time lock (`sharedstash=1`).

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
- **Latched `{stashWidget, stashCtr}` (`src/s2m_items_loot.cpp`, `openStash`)**: Tracks the visible `InventoryNew` widget and its native container pointer (`widget + 0x6e0`) as soon as `interacted()` identifies `PlayerStash`, holding the latch until the widget hides or a non-stash actor is interacted with. This keeps shared stash detection working even when `locks=0`.
- **`PlayerStash` `#K`/`#KH` & `taken` bypass (`src/s2m_items_inv.cpp`)**: When `sharedstash=1`, `PlayerStash` is excluded from legacy world-container `#K`/`#KH` holds and `taken` suppression so `#SS`/`#SC` is the single source of truth.

---

## 2. Artifact Sync (`src/s2m_items_art.cpp`)

Artifact spawner sites are mapped to 1-based row indices (`1..85` vanilla preserved, `86+` appended) in `data/s2u_artspawn.tsv` (matched within `artrad`, default `3500` cm).

- **Modes & flags**:
  - `artsync=0`: disabled.
  - `artsync=2`: count-based spawner tracking over `#AL` (`artperplayer=1` hides remaining site artifacts once `mine >= 1`).
  - `artsync=3` (default): authoritative spawner + field artifact sync — tracks individual field artifacts (`bHidden` bypass removed on Client suppression), suppresses local Client artifacts inside `detSuppressRad`, permanently reveals Weird/Altered items (`AArtifactWeird*` / `bDetectorRequired == false`, never fled; `AArtifactWeirdBolt` skips physics + uses Client local Tornado position), gives normal unrevealed artifacts a `2–8` detector flee-hop budget (`AuthArt::fleeLeft`) via Host `hopPoints` + remote `#H` detector (`m01::remote_detector`) with a `<= 200 cm` Host no-flee guard and re-hides out-of-range (`showRad * 1.35`) `remoteDetRev` artifacts, fixes Client `art_mute` join oscillation using `authParked.origPos`, permanently retires claimed/picked mirrors (`claimMirror()` + `mirrorInv0` delta + unlimited pending-claim latch + `Env::retireGroundActor()` hiding child primitives, disabling physics, and parking surviving drops at `z - 50000`), and preserves `spawnPos` across binding hops.
- **Wire format**:
  - Host → Clients: `#AL:<place>` (when `count == 1`) or `#AL:<place>:<count>` (when `count > 1`), `.`-separated.
  - Client → Host: `itemSendI("A", place, "x", "1", true)` increments host `P.taken[place].count` and refreshes cooldown (`artcool`, default `5400` game seconds).
- **Destroyed-actor `recordPickup` fix (`src/s2m_items_art.cpp`)**: Some artifacts relocate near the world origin on pickup (`|x| + |y| < 1000`, `"sumiu"`), while others are destroyed outright and vanish from `E().all("Artifact")` (`"sumiu do mundo"`). Both paths route through `recordPickup()`, guarded by `artquiet` (`20` s post-load/teleport) and `artreach` (`600` cm proximity) so streaming unloads never count as pickups.
- **Client `myPend` RTT guard**: When a client picks up an artifact at `place`, it sets `P.myPend[place] = {expTot, now + 5.0}` and computes `totalTaken = max(hostCount, expTot)` until `#AL` catches up (or 5 s elapses), preventing a 1-tick unhide flicker during round-trip latency.
- **4-column persistence (`art_taken.txt`)**: Saved on host as `<place>\t<until>\t<count>\t<myCount>` (backward-compatible with legacy 2-column files) so host `myCount` survives restarts and reloads.

---

## 3. Wwise `AK::SoundEngine::PostEvent` Audio Sync (`src/s2m_audio.cpp`)

Detector beeps and player campfire guitar audio are synchronized via a single native detour on `AK::SoundEngine::PostEvent` and carried on wire tag `#DB:<idx>,<seq>;...` (`slane=0` urgent lane in `data/mc_tags.tsv`, 0.6 s transmit window, capped at 8 queued entries).

- **Hook installation (`db_install`)**: Resolves the mangled Wwise export `?PostEvent@SoundEngine@AK@@...` via `GetProcAddress`, falling back to signature-verified RVA `0x271aed0` (`data/buildchk.tsv`). Cleanly unhooks on shutdown (`g_dbShuttingDown`).
- **49-entry compile-time FNV-1 table (`kDbEvs`, `static_assert(kDbEvCount == 49)`)**:
  - Computes lowercase 32-bit FNV-1 short IDs (`ak_fnv1`) at compile time.
  - **Indices `0..5` (6 Detector Beeps)**: `SFX_AnomalyDetector_Signal` (kind `2`, gated by `padetanombeep`) plus 5 artifact detectors (`Bear`, `Echo`, `Gilka`, `Oko`, `Veles`, kind `1`, gated by `padetbeep` + `IsDetectorInHands`). Rate-limited to **8 Hz** (`125 ms` minimum interval via `g_dbLastDetMs` CAS).
  - **Indices `6..48` (43 Campfire Guitar events)**: Chords, glissandos (kind `4`), and foley (kind `3`), gated by `paguitar`.
- **Lock-free double-buffered `localPawn` AkComponent filter**: Every 250 ms on the game thread, `db_refresh_local_ak()` collects up to 16 `UAkComponent*` addresses belonging to `localPawn`, its `GetAttachedActors`, and its `ChildActorComponent`s into the inactive slot of `g_dbAkBuf[2]` and publishes `g_dbAkIdx` with release semantics. Inside the detour (which runs on arbitrary threads), `in_gameObjectID` is checked against the active snapshot. Guitar events require a strict match so NPC campfire guitars never transmit, and a `thread_local bool t_dbInMirror` guard prevents remote playback from echoing.
- **CAS-bounded MPSC ring buffer**: `db_post_event_detour()` reserves slots in a 64-entry ring (`g_dbRing`) using a CAS loop on `g_dbRingWrite` bounded by `g_dbRingRead` (incrementing `g_dbDropCount` on overflow) and publishes `slot.ready` with release ordering. `db_drain_tx()` drains it on the game thread and triggers `x0::io_urgent("db")`.
- **Time-sliced guitar preload & spatial playback**: Receiving `SFX_GP_CA_Foley_Git_Take` (idx `31`), `SFX_GP_Foley_Git_Sit_Down` (idx `36`), or any guitar event when `!preloadDone` starts `db_preload_step()`, loading 3 `UAkAudioEvent` assets every 80 ms (~1.2–1.5 s total for all 43 events) to eliminate first-strum hitches. Remote playback invokes `AkGameplayStatics::PostEventAtLocation` at the puppet's `jnt_item` socket (detectors, fallback `z + 40` cm) or puppet world position (guitar).

---

## 4. Async Host Save Pipeline, 3-Store Timeline, `wp_cache` & Client UI Protection (`src/s2n_join.cpp`, `src/s2m_save.cpp`, `src/s2m_save_x0.cpp`, `src/s2m_vault.cpp`, `src/s2m_wpkg.cpp`)

- **Serialized `HostWorker` FIFO thread & `latestHostKh` cancellation (`src/s2n_join.cpp`):** Heavy host save operations — join-snapshot packaging (`Job::HostDo` → `host_do`) and world-package save freezes (`Job::WpFreeze` → `wp_freeze_do`) — execute sequentially on a single dedicated worker thread backed by a mutex/condvar `std::deque<Job>`. This keeps disk I/O, Oodle compression, and save stripping completely off the game thread while guaranteeing that `host_do` and `wpFreeze` never race on save files. `host_tick()` updates `latestHostKh` atomically so any reload into `#HLD` (`sxHost(-1)`) aborts stale in-flight join packages before packing or writing `sx_out.pkg`.
- **SHA-256 `wp_cache` `0-B` save-transfer hits (`src/s2m_wpkg.{h,cpp}`, `src/s2r_net_relay.cpp`, `src/s2m_lshold.cpp`, `src/s2m_menu.cpp`):** Clients persist `wp_cache.sav` + SHA-256 metadata (`wp_cache.txt`) and negotiate `T_SXW` / `sx_req.txt`. When host and client match, `pack_world_or_hit` serves a 0-byte payload hit and `fulfill_cached()` reconstructs the local save directly (wiping poisoned cache files and retrying full transfer on mismatch).
- **Immediate `#HLD` host reload follow (`src/s2m_save.cpp`):** Receiving `#HLD` triggers `hostinvFollow("host_load_early")` (`hostinvsave=1`) so clients enter the loading screen immediately alongside the host, while blocking host readiness past "Press any key" screens and protecting `n7Early::rearmed` equal-`kh` retries.
- **3-store Vault timeline & async local writes (`src/s2m_vault.cpp`):** Co-op stores stay separated across `Store::normal`, `Store::coop_host`, and `Store::coop_client` under `coopsavedir=SaveGamesNOLA` (`coopsaves=1`). Local vault writes and deletes queue on the `CM` (`cloud::MirrorQueue`) under `CM.mu` and drain asynchronously on a `PTP_WORK` worker (`cloud_work_cb` -> `cloud_drain_pending`); `CM.accepting` is cleared at shutdown. Mirror I/O is serialized by `CM.ioMu`, taken in a separate scope after `CM.mu` is released, so the two locks are never nested. `host_set_timeline()` gates pre-client historical saves (`kh < first_kh` or mismatched campaign) to `E|` clone restores without overwriting `latest_<ckey>`.
- **Non-blocking game-thread polling & `uiBusy()` autosave deferral (`src/s2m_save.cpp`, `src/s2m_save_x0.cpp`):** `wpFreezeBegin()` / `wpFreezePoll()` track up to 64 completed freezes (`wpDoneOrder`), and client SP-backup autosaves defer whenever `vend_trade_open() || in_vendor() || host_dlg_open() || invOpen()`.
- **Clean-sheet single-envelope save vault & FastCDC streaming (`Host\NolaMeta\nola_<hguid>.sav`, `src/nola_tlv.h`, `src/s2m_vault.cpp`, `src/s2m_lshold.cpp`, `src/s2m_loadscreen.cpp`):**
  - Host intercepts `SaveLoadManager::EnqueueSaveWrite` (`0x2f1fcd2`) to atomically write `SaveGamesNOLA\Host\NolaMeta\nola_<hguid>.sav` (`NENV` TLV framing via `nola_tlv.h`), capturing Host's own character alongside `Host.world` (`taken`, `art_taken`, `stash_ledger`, `dobj_broken`, quests/locks/rewards) and continuous RAM `Host.shadow[cid][ckey]` (fed by Client debounced `#VS` snapshots on `slane=2` and chunked `player_mod_blobs`, backed by `bridge_dir()/hot_shadow.bin` across `hotreload=1` so `HotSessionHandoff` stays within Win32 env-var limits, with unified Unix-epoch load timestamps, rewind-only `#VS` fencing on `H.busyStartKh`, and post-`vault.meta_load` `H.curKh`/`N.kh` sync + stale high-water mark clamping). Legacy `vault\*.txt` files are neither read nor written: the `NENV` envelope is the only persistence path.
  - FastCDC gear rolling chunks over raw uncompressed `.sav` bytes key the CDC base on a 32-hex 128-bit content digest (`nola::cdc::content_id()`, resilient to reused autosave slot GUIDs) in `T_SXW`, stream missing Oodle-compressed literals via `SaveXfer` (with automatic RAM + disk `wp_raw_cache.*` purge on `decode_delta()` failure), and apply 5 relaxed version gates (`0xBF+`) in `s2m_lshold`/`s2m_wsplice` plus a 2-stage loading curtain (`client_hydration_busy`) restoring location, 6 vitals (`HP`, `Money`, `Bleeding`, `Radiation`, `HungerPoints`, `SleepinessPoints` + `ThirstPoints`), `stack_count` equipment/quickslots, and `player_mod_blobs` behind `s2m_loadscreen` (`clientarchgap=90` s solo backup throttle; store-aware GC).

---

## 5. World, AI & Combat Sync Hardening

### 5.1 Rat Swarms (`src/s2n_nat_hooks.cpp`)
- **Hook**: Detours `UAISwarmComponent::SimulatePart2` at RVA `0x2552C4E` (verified via `sp2_buildchk_ok` + 32-byte prologue check, registered in `data/buildchk.tsv`).
- **Client → Host damage**: On mirrored swarm copies (`cp_find_actor`), `sp2_detour()` reads `curAlive` (`+0x294`), `killed` (`+0x298`), `killer` (`+0x2A0`), and `total` (`+0x2A8`) under SEH. When the local player kills rats, it computes proportional damage `(killed / total) * hpMax` (plus `+1.0` on wipe) and queues a synthetic `#MD` damage event (`ty=6, src=4`), then zeroes `+0x298` after calling the trampoline so local swarm count stays host-driven.
- **Visual convergence (`swarm_set_alpha`)**: On both host and client HP updates, `swarm_sync_actor()` computes `targetAlive = round((hp / mh) * total)` and calls `swarm_set_alpha()`, which marks `delta = curAlive - targetAlive` entries in `impactIdx` (`+0x8D0`) with `0xFF`, sets `+0x298 = delta`, invokes `g_sp2Tramp`, and clears `+0x298`.

### 5.2 Zombies (`src/s2n_nat_client.cpp`)
- **Native bit replication**: `is_zombie_seh()` reads the native zombie flag `(entity+0x81) & 0x80` (where `entity = *(actor + 0x650)`). Host packs this into bit 14 (`kHostZombie = 1u << 14`) of NPC sync flags, and clients apply it via `set_zombie_seh()`.
- **`StealthKill` death path**: Ordinary gunfire damage (`BriefDamageData[0x21] = 2`) only knocks zombies down so they stand back up. `kill_gun()` detects zombified NPCs (`forceZombie || is_zombie_seh(a)`) and sends `ReceiveDamageStruct` with `BriefDamageData[0x21] = 46` (`StealthKill`). On fallback retry, `kill_copy()` clears the zombie bit (`set_zombie_seh(a, false)`) before fallback kill.

### 5.3 Loot Crates (`src/s2m_world.cpp:1082, 1125-1183`)
- Destructibles whose `data/s2u_destruct.tsv` entry has `phases > 1` are flagged as `loot_crate`.
- On remote break replay (`dg_apply`), `loot_crate` bypasses `StartDestructActions` (which would locally spawn a duplicate crate loot drop) and directly runs `dg_replay()` — playing the crate's Niagara VFX and Wwise SFX (rate-limited by `dobjfxmax=4/s`) and hiding/disabling collision via `dobj_hide()`. The authoritative items arrive exclusively through the ground-loot channel.

### 5.4 Post-Death & Hidden NPC Audio Silence
Implemented across `src/s2n_nat_client.cpp`, `src/s2m_pop_x0.cpp:197-250`, and `src/s2m_bodies_pup.cpp`:
- **`mute_ak` / `quietAudio`**: Enumerates existing `UAkComponent`s via `K2_GetComponentsByClass` (never `StopActor`), setting `SetOutputBusVolume(0.0f)` + `Stop` on mute and restoring tick/active/volume `1.0f` on unmute **only if `IsAlive()` (`alive_of`) is true**.
- **`Mesh->bPauseAnims`**: Stops AnimNotify footsteps/foley on hidden A-Life NPCs via `bPauseAnims = true` (never `StopLogic`) and explicitly resets `bPauseAnims = false` on unhide, AI handoff, and puppet adoption.
- **`silentCorpse`**: Suppresses loud death-FX playback when killing newly-adopted or still-hidden copies (`now - e.takeAt < 0.5 || !e.shown`).
- **`IsAlive` unmute guards**: Prevents corpses or dead A-Life actors from ever being unmuted during visibility transitions.

### 5.5 Doors & Hub Auto-Doors (`src/s2m_world.cpp`, `src/s2m_quest_host.cpp`, `tools/gen_triggers.py`, `tools/gen_lockbehind.py`)
- **`doorrot=1`**: Host rotates batches of `kDoorRotBatch = 4` changed/open doors every 2 s into `#O:` so doors that were opened before a peer streamed into a World Partition cell converge automatically.
- **`quiet_until` & deferred `y0`**: Applying a remote `ForceOpenDoor` / `ForceCloseDoor` sets `s.quiet_until = now + 2.0` so the door's swing animation is not re-detected as a local toggle. If `ForceCloseDoor` runs on a previously unseen door, baseline leaf yaw capture (`y0`, `has_y0 = false`) is deferred until after the 2 s settle window.
- **Hub auto-doors & exit trigger suppression (`is_hub_autodoor`)**: `is_hub_autodoor()` handles `BP_BunkerDoor_07_C` and hub-proximal `BP_BunkerDoor_06_C` (within `1500 cm` of Rookie Village / NoonBase), while `s2m_quest_host.cpp` exempts hub radio auto-door quests/nodes (`_hub_door_` patterns excluding story doors, plus `Skadovsk_Radio`, `Shevchenko_Radio`, `NoonBase_Radio`, `RookieVillage_DoorOpener`, keeping `hub_door_4` synced) and generators exclude `OnTriggerExit` / `TriggerAction=1` exit triggers.

### 5.6 Glass & Destructibles (`src/s2m_world.cpp`, `src/s2m_world_x0.cpp`)
- `dobj_hidden(o)` checks `bHidden` (falling back to `IsHidden()`) consistently across destructible discovery, pending verification, fast-path checks, and re-hide scans, preventing already-broken glass panes from re-triggering or flickering.
- **`StartDestructActions` pre-hook (`post=false`) & `dobjexp=1`**: `dobj_hook_pre()` captures `{ref, name, key, loc, pre_p, pre_m, watched, movable}` before UE5 tears down instant-destroyed destructibles so `dobj_tick()` immediately replicates `why=hook_gone` / `hook_hide` / `hook_sig`, and `dobjexp=1` enables remote `StartDestructActions` replay for explosive barrels/destructibles.

### 5.7 Host & Companion Compass Marker Cleanup (`src/s2m_pcompass.cpp`, `src/s2m_strip.cpp`)
- **Save stripping (`src/s2m_strip.cpp:2060`)**: Strips both synthetic `PartyLeader` markers (`pcomp::synthetic`) and synthetic `DeadBody` markers (`pcomp::is_dead_synthetic`) from `S_Marker` when preparing world-package saves so stale markers never bake into client saves.
- **Live deduplication, 2-parity UIDs & open-map defer (`src/s2m_pcompass.cpp`, `src/s2m_pcompass_logic.h`)**:
  - `find_recs()` detects and deletes duplicate synthetic `PartyLeader` records per view across both rotating UID parities (`pcomp::mark_uid`, `pcomp::is_any_synthetic`).
  - `s2m_pcompass_before_save()` is guarded to the game thread and holds marker creation for `kSaveHold = 2.0 s` across saves.
  - **On jumps `> 25 m` (`2500 cm`) or World Partition cell rebucket**, markers use a `300 cm` grid-cell boundary hysteresis, alternate between two synthetic UIDs per view so same-tick `recreate-del` + `recreate-add` never alias in the HUD, and defer `why=rebucket` via `pcomp::rebucket_gate()` while `WorldMapPage` is visible (keeping in-place position updates and flushing on close). `tick_tooltip()` polls `WorldMapPage` independently of `IsUsingPDA` so `[M]` direct-map hovers show `<PeerName>` cleanly, and `tick_dead()` deduplicates companion `DeadMark` entries by `localUid` first with a `450 cm` spatial fallback.
### 5.8 Client A-Life UID Denylist, Revive & Multi-Lane Scheduler (`alifeclgate`, `0x6843842`, pre-`io` drain)
  - **Hybrid Client A-Life UID denylist (`src/s2m_cgcmc_x0.cpp`):** `alifeclgate=1` filters non-host ambient `HN_COMMON` UIDs via `0x704a76` / `0x221f7d8` (`g_blockUids`), preventing `clinert` ghosts while leaving story/vendor/host-listed NPCs intact.
  - **Native revive parity (`src/s2m_damage.cpp`, `0x6843842`):** `kWhOnRunAction` detours the real `UWoundedHoldComponent` heal delegate handler (`0x6843842`) without dead `x0::hook` scans, pairing `wh_detour_active()`, `revholdsecs`, `s2m_session::peer_name()` prompts, and `Mesh` channel-15 isolation (`pup_wounded_iso`).
  - **Pre-`io` anomaly urgency & 3-lane network scheduling (`src/s2x_sched.cpp`, `src/s2r_net_relay.cpp`):** `mc_tags` `slane` (`0`/`1`/`2`) routes urgent control/audio (`P0`, `x0::io_urgent_p0()` + negative-order `Rate::frame` pre-`io` drains like `worldAnomDrain` at `order=-10`), gameplay (`P1`), and bulk vault/quest (`P2`) traffic independently, alongside `BP_FireBallAnomaly_C` moving-anomaly sync.
- **Anomaly activation stage sync, arch/spline mirroring & SoapBubble pops (`src/s2m_world.cpp`, `src/s2m_world_x0.cpp`, `src/s2m_quest_host.cpp`, `tools/gen_world_data.py`):** `#AN` emits standard 3-field `<seq>;<cls>;<x,y,z>` on `Activation` and `<seq>;<cls>;<x,y,z>;2` on direct `Active` (no `Activation` in prior `2.0 s`), logging `stage=act|active` and `forced_dt_ms` during `forcedUntil`. A popped `ASoapBubbleAnomaly` uses the same tag as `<seq>;<cls>;<key>;B`: bubbles never run the Anomaly state machine, so the rising edge of the actor's `Explosion`/`Splash` `NiagaraComponent` is the only shared signal (0.5 s re-send gap, the receiver calls `Activate(true)` on those components). Two wake rules keep activation latency low: `anom_wake` writes the reflected `PrimaryActorTick.TickInterval` via `SetActorTickInterval` for `kAnomWakeHold = 3.0 s` so a request issued while the actor idles on a coarse tick grid does not wait for the next grid step, and a gunshot only arms an anomaly when `recent_shot(0.75)` is true and the anomaly is inside `60 m` (`d2 <= 6000^2`) of the shooter. `#AA` (host-only, `srelay=0`, `slane=1`) mirrors the arch/spline families that never inherit `AAnomaly`, matched by class name: `T` FireBreath (`GetTimeAlpha`/`GetScaleAlpha` at 20 Hz), `Q` Bulba (`LevelSequenceActor` playback frame), `S` WaterElectroTornado/Vortex (spline position is the phase, 10 Hz), `L` Wandering Lights, and `M` Mist (teleport unlock only). Entries are `<seq>;<cls>;<x,y,z>;<kind>[;v1][;v2]`, range-gated per family (150–250 m), re-sent only on a `> 30 cm` move or a changed alpha/frame, and resolved through a shared class-name actor cache rebuilt every 15–60 s. `BP_VortexAnomaly_C`/`BP_WhirlwindAnomaly_C` rows stay removed from `data/s2u_anomaly.tsv` (`19` rows), while Mist (`SetTeleportationEnabled(false)` + `2.5 s` signal debounce) and Poppy Field sync via `artsync=3` / quest / leash rules.
- **Combat VFX async readiness, throw clamp & target hitboxes (`src/s2m_wshot.cpp`, `src/s2m_throw.cpp`, `src/s2m_pop.cpp`, `src/s2m_bodies_tgt.cpp`, `src/s2m_bodies_anim.cpp`):** `wshot` and `throw` resolve Niagara VFX through `x0::find_path_state` / `x0::asset_ready` + `x0::is_a(L"NiagaraSystem")`, skipping `InFlight` async packages without poisoning `evMiss`. `s2m_throw` falls back to `BoltComponent`/`RootComponent` `GetPhysicsLinearVelocity`, rejects first-frame snap jumps `> 4500 cm/s` (`dt >= 0.03`), and clamps finite-diff speeds to `4000`/`3500 cm/s`. `ownBody` rescue in `s2m_pop` and `tgt_tick` in `s2m_bodies_tgt.cpp` always clear `bPauseAnims = false`, enable actor/mesh tick + `VisibilityBasedAnimTickOption = 0`, disable capsule-only collision (restoring `SetActorEnableCollision(true)` before `SetCollisionEnabled(3)` so `PhysicsAsset` bone hitboxes never stall at `ce=0/0/0`), snap `tgt_fast()` to `P.pawn`'s live transform, mirror every active `P.pm.ov` overlay slot montage onto the hit proxy (`bStopAllMontages=false`, `0.05 s` active resync, `d_fa_cm` forearm telemetry), and honor the `tgthb` kill-switch. In `s2m_bodies_anim.cpp`, `ac_shoot_cancelable()` lets incoming gunfire preempt interruptible action clips (`acrl`, `acia`, `acgf`, `acpk`) while keeping `acdn`/`acrv` protected, and `remoteCineCamera()` keeps puppets visible during NPC dialogue while parking on cutscenes.

### 5.9 Frame-Rate Shot & Receive Fast Paths, Cold-Load & Weapon Preload

- **Pre-`io` shot flush (`wshotFast`, order `-10`)** in `src/s2m_wshot.cpp`: a queued player shot line is flushed on the same frame it is queued instead of waiting for the next 30 Hz `wshotTr` tick. `tick_fast()` returns after one map probe when nothing is pending; otherwise `ws_flush()` pushes the batched lines and calls `x0::io_urgent_p0("wshot")`, so the shot rides the priority-zero lane ahead of the `io` boundary drain (the `P0` lane itself stays throttled at 16 ms by the scheduler).
- **Pre-`io` mailbox drain (`ioRxFast`, order `-5`)** in `src/s2x_sched.cpp` → `Bridge::io_rx_drain_fast()` in `src/s2x_bridge.cpp`: pops only datagrams already queued in the non-blocking `mbox` / `mbox.vget` mailbox (at most 4 per view) and splices each through `take_in_view()`, so the snapshot a frame carries is parsed on that same frame. The disk bridge file, the idle keep-alive touch, the byte counters and every transmit path stay on the 30 Hz `io_step` cadence.
- **Cold-load & non-blocking Wwise/Niagara weapon preload (`src/s2x_ue.cpp`, `src/s2m_wshot.cpp`, `src/s2m_wshot_logic.h`)**: `s2x_load_asset()` runs a 3-stage resolution chain (`find -> asset registry -> reflected UKismetSystemLibrary::LoadAsset_Blocking(TSoftObjectPtr)` with thread, `AssetsAreLoading`, and SEH guards) so unreferenced IoStore weapon SFX/VFX still load on first encounter, paired with `MissCache` (`10 s` TTL, `2 s` live bypass, `erase_sk()` on skeleton change, and `sweep_expired()` -> `preloadQ.forget()` in `preload_poll()`). `preload_poll()` refreshes the queue once per second — the three shared silencer switches, the local player's equipped weapon, and every mirrored peer's weapon resolved through `m01::puppet_weapon(v)` — while `preload_step()` pops at most `kPreloadPerStep = 2` assets every `kPreloadGap = 0.1 s` without touching the live-shot root-set reserve (`preload_headroom()`).

---

## 6. Join-Time Spawn Placement (`lshold` `override_pos` / V2 Splice `overridePos`)

Implemented across `src/s2m_lshold.cpp`, `src/s2m_lshold_logic.h`, `src/s2m_wsplice.cpp`, and `src/s2m_savefile.cpp`:

- When a client receives the host's world package during `lshold`, `lsh::override_pos_ok()` checks whether a recent, valid host position snapshot (`sn.ok`, within safe Z bounds `killz`..`kztop`) is available.
- If valid (`override_pos=1`), the worker passes `(ovX, ovY, ovZ)` into `s2m_wsplice` / `s2m_savefile::patch_pos()`, overwriting the client's player spawn coordinates inside the spliced `.sav` **before** the game loads the world.
- This lands the joiner beside the host on initial spawn without waiting for a post-load cross-map teleport.

---

## 7. ZoneKit `UModWorldSubsystem` Co-op Isolation (`src/s2x_modsub.cpp`, `src/s2x_overlay_logic.h`, `src/s2m_vault.cpp`)

To support UE5 ZoneKit mods cleanly in co-op (see [MOD_SUPPORT.md](MOD_SUPPORT.md#5-zonekit-umodworldsubsystem-mod_metatsv--built-in-survival-vitals)):

- **`vaultmodsub=1` (`hc=1`) & `mod_meta.tsv`:** Subsystems resolve `player` vs `world` scope declaratively from `data/mod_meta.tsv` (`Mode::KeyedTsv, 2, false`) + explicit `vaultmodsub_deny` overrides (`PIR_ModWorldSubSystem_Main_C,PIR_ModWorldSubSystem_StashRework_C`; `MWS_MCM_C` and `BP_BackpacksPackInit_C` default to `player`).
- **Suppression & `.sav` zeroing:** On clients, NOLA suppresses `OnSaveDataLoaded` for `player`-scoped `UModWorldSubsystem` classes and zeroes `DataForSave.Num` (`+0x48` under SEH) so host `.sav` blobs never leak onto clients.
- **Vault TLV persistence:** Client subsystem blobs persist per-player as raw binary `player_mod_blobs` inside `Host.shadow` / `Host\NolaMeta\nola_<hguid>.sav` (hashed independently via `mod_hash64` and chunk-synced only when changed), eliminating Base64 expansion.
- **`#XM` Mod Event & State Bus (`src/s2x_modbus.{h,cpp}`, `src/s2m_console.cpp`):** Bidirectional `slane=2` peer-relayed bus (`<= 256 B` Base64URL deltas, `4 KB/s` per-mod token bucket, `64` keys / `16 KB` cap per `(scope, mod_id)`) replicating `world` and `player` latched KV state (`world_mod_kv` / `player_mod_kv` in `nola_<hguid>.sav`), exposed to ZoneKit (`nola_mod_emit`, `nola_mod_state`, `nola_mod_world_state` -> `OnNolaModEvent`), UE4SS Lua, and native C++ (`NolaModApiV1`).

---

## 8. Steam SDR Throughput, Async Logging & Performance Coexistence

- **Steam SDR throughput, LAN pacing & hot-reload repoint (`src/s2r_steam.cpp`, `src/s2r_net_relay.cpp`, `src/s2r_net_hub.cpp`, `src/s2r_x0.cpp`):** Globally tunes `ISteamNetworkingUtils::SetConfigValue` to `SendRateMin = 1 MB/s` (`1048576`), `SendRateMax = 4 MB/s` (`SDR_SEND_RATE_MAX_BPS`), and `SendBufferSize = 2 MB` (`SDR_SEND_BUFFER_SIZE_B`), combined with `direct_lan_addr` + `rtt_min_ms <= 40 ms` detection and pool-divided `proto::sx_pace()`/`proto::sx_burst_b()` across both Client 1v1 and Host Hub (`netloop=2` ms relay wake latency, `MTU_SAFE = 1150`, `FRAG_SLICE = 1140`). On Client hot-reload over Steam SDR, `s2r::x0_repoint_peer()` switches the running relay onto Steam's newly bound ephemeral loopback port (`net_start(false)`) without resetting active co-op state.
- **Off-game-thread persistent logging & async mod manifest (`src/s2x_log_sink.h`, `src/s2x_lua.cpp`, `src/s2m_session_x0.cpp`):** `AsyncLogSink` (`logasync=1`, `logkeep=20`) batches UTF-8 session logs to `ue4ss\logs\nola-<epoch>-<id>.log` (+ `nola.log` NTFS hardlink, preserved across `hotreload=1` via `NOLA_LOG_ACTIVE_PATH`) while mirroring `Warn`/`Error`/`boot.log_file` (or `logue4ssall=1`) to `UE4SS.log`, with non-blocking `watchdog` `try_flush_ue4ss_log_sink()`, and `ManifestAsync` hashes mods cooperatively off the game thread with `stopReq` shutdown join.
- **Tier-1 Performance CVars & `Stalker2PerfFix` coexistence (`src/s2x_ue.cpp`):** `perfcvar=1` (`hc=0`) applies 9 safe UE5 parallel render/FX/audio CVars once per world epoch via `KismetSystemLibrary` (0 new EXE RVAs) only when each CVar still holds its stock value. If `Stalker2PerfFix` (`version.dll` + `Stalker2PerfFix.ini` or `Stalker2PerfFix.log` next to `Stalker2-Win64-Shipping.exe`) is detected, NOLA logs `perf.sibling_detected mod=Stalker2PerfFix` and yields automatically.

---

## 9. Binary Quantized NPC Wire, Tiers & Animation Sync (`src/s2r_bin.{h,cpp}`, `src/s2n_nat_host.cpp`, `src/s2r_net_hub.cpp`, `src/s2n_mab.h`, `src/s2r_x0.cpp`)

- **Quantized binary replication (`netbin=1`, `iohz=30`):** Host interns dynamic strings via `T_STR` and encodes NPC poses/states into `T_NPCB` packets across 4 per-recipient distance priority tiers (`<40m / <80m / <120m / >=120m`) with `P0..P2` budget scheduling and non-consuming `Net::peek_in()` / `s2r::x0_peek_in()` binary splice readers (`s2x_nat.cpp` + `Bridge::io_step()`).
- **Multi-client & bandwidth scaling:**
  - `encode_shared` / `prepare_shared_snap` caches keyed binary slices across views while keeping per-recipient `first_seen || join_wake` looks and clean flag masks (`~(kF_TierMask | kF_Sleep | kF_Settled)`).
  - Stationary living NPCs enter exponential sleep backoff (`kF_Sleep`) with `1 Hz` heartbeat and instant wake on state change; settled dead NPCs emit rest pulses then drop to `0.2 Hz` `kF_Settled` keepalives; stale `pres_flags` clear on `BinDeltaBatch::merge`.
- **Stance, hands, floor snap, death strip & solo/cutscene sync (`src/s2n_nat_client.cpp`, `src/s2n_nat_hooks.cpp`, `src/s2n_wpn.cpp`, `src/s2n_hand_logic.h`, `src/s2n_mab.h`, `src/s2m_solo.cpp`, `src/s2m_quest_host.cpp`):** Replicates calm weapon-down facing & `StateTag` reconciliation, `EqGate` weapon-swap debounce (`1.2 s` settle, unarmed-wins, `2.5 s` hysteresis), `s2n_hand_logic.h` preserving SIRCAA/Ward/Scientist hands, `cw >= 1` `WakeUpWounded` / knockdown recovery (`ForceSetHP` clamp), `natfloor=1` height snapping via `LineTraceSingleForObjects` (`EObjectTypeQuery` `{0, 1}` = WorldStatic/WorldDynamic, Pawn excluded; asymmetric `[-50, +12]` cm snap window), `wpn_strip_on_death()` (`StripGate` skipping mutants, `< 0.25 s` fresh copies, and unequipped copies), `pick_species_ok()` + `natStory`/`g_storyHold` story-actor protection, `CpSnap`/`NwSnap` dirty-skip throttles capped at `<= 200 ms` (readers in `s2n_nat_hooks.cpp` drop snapshots after `1000 ms`), and modular looping mutant montage `s2nmab::pos_drift()` / leap death snap. In `s2m_solo.cpp`/`s2m_quest_host.cpp`, chained `SetDialog` (`hSt=1->2`) tears down residual `W_DialogueView_C` views cleanly, `PlayVideo` scenes track `W_PlayVideo_C`/`PlayVideoWidget`/`VideoWidget` via `IsInViewport() && IsVisible()` on Host with Client `g_scVidHold` early-skip freeze, `qdiv` covers `hfire`/`host_entered` and filters `host_only` muted quests from `#QD`, and `cjoin` remote causes fire only on active triggers with `cjcooldown`/`cjscenehold` guards.

---

## 10. Single-Pak Schema v2, Runtime `{bpatch}` Overlays & Talkable A-Life Humans

- **`zzzzzz_Nola_P.pak` schema v2 (`tools/gen_pak.py`, `tools/check_pak_nodes.py`, `src/s2x_io.cpp`, `src/s2m_quest_host.cpp`, `src/s2m_items_internal.h`):** One compressed archive (`repak pack --version V3 --compression Zlib`, `~4.3 MB`) carries every NOLA prototype node instead of separate `S2*` shards. `Stalker2/Content/NOLA/pak_meta.txt` declares `pak_schema=2`, `s2p_folded=1`, `loot_body_proto=1`, `node_count`, `file_count`, and `static_sha16`; the DLL reads it at startup and treats a missing or older schema as stale (`nola_pak_schema() < 2` re-enables the legacy duplicate-quest suppression window). Folded content: loot bodies spawn as `Nola_LootBody` (`VitalParams::MaxHP = 5000.f` matching `kProxyHp`, with `Nola_RemoteTarget` as fallback), spawned NPC copies carry `Nola_NpcCopyProto` (`NameTextKey = sid_character_stalker_0`) with ordered corpse interaction activation (`pure::interPlan` putting `UDeadBody` Search ahead of `UDeadBodyHoldComponent` pickup hold, with one-shot `forceOrder` on initial bind), and ambient talkers spawn as `Nola_NpcTalkCopy`; the retired `_S2L`/`_S2D` `S2P` quest nodes now live inside the vanilla-shaped `#J`/`#G`/`#W`/`#N` quest families, and `tools/check_pak_nodes.py` fails the build if any `_S2L`/`_S2D` name reappears (`s2p_folded`).
- **Runtime `{bpatch}` detector overlay (`src/s2x_overlay_logic.h`, `src/s2m_items_art.cpp`, `src/s2x_io.h`):** A third-party `~mods/*.pak` that ships an `ItemPrototypes` detector `{bpatch}` block overrides `ShowArtifactRadius` and `DetectorWorkRadius` for that SID at runtime, in UE5 mount order with the outermost block winning, without any `sync_modpack.py` pass. Unreadable or absent keys fall back to the embedded `data/s2u_detector.tsv` row.
- **Talkable ambient A-Life humans (`nattalk`, `kHostTalkable` bit `20`):** The host probes idle, non-vendor, non-quest, non-mutant stalkers for a live dialogue interaction at most once every `2 s` (`interaction_live()` + `s2nat::host_talkable()`), sets `kHostTalkable` on the NPC sync flags, and a client spawns the marked copy as `Nola_NpcTalkCopy` (`C.nattalksid`) through `talk_copy_wanted()` instead of the plain `Nola_NpcCopy`, so the local player can talk to it. `nattalk=0` suppresses the host-side marking (the NPC stays a non-interactive puppet on clients). Bit `20` is `kHostTalkable` in `src/s2n_nat_api.h` and `kFlTalkable` in `src/s2r_bin.h`.
