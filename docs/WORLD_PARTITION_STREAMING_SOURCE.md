# Option 6B: Host-Side `UWorldPartitionStreamingSourceComponent` for Remote Players

Status: **Deferred / Future Experiment** (Run 3 mitigation landed as Option 6A client-side `#ND` LOS filter: `sndlos=1`, `sndlosr=12000`).

## Problem

In single-player S.T.A.L.K.E.R. 2, UE5 World Partition only streams high-detail static-mesh collision, navmesh, and world triggers around the single local camera (~100–200 m).

In NOLA coop, Host's `alifemc` (`corpsemc`) forces A-Life NPCs online around each remote player's `Nola_RemoteTarget` even when the Client is >150–265 m away from Host:
- **Wallbangs (Run 3, 265 m separation)**: Host World Partition unloaded building wall collision around Client's `Nola_RemoteTarget`. Host NPCs saw and shot straight through unloaded buildings into `Nola_RemoteTarget` (`nd_enviados=26`, `nd_aplicados=23`, 90.1 HP lost while local client `clinert` recorded 0 hits).
- **Unloaded triggers (Run 3)**: Client local triggers (`IKARCamp_*`, `E05_SQ03`) fired while Host's `TriggerManager` returned `r=-6` (`gatilho nao carregado`), causing 11 quest divergences (`qdiv`) on Host reload.

Option 6A (`sndlos=1` in `src/s2n_nat.cpp`) blocks bullet damage on Client when Client's loaded world geometry blocks LOS, but does not stop Host AI from aggroing/firing through unloaded walls or fix unloaded Host triggers.

## Proposed Design (Option 6B)

NOLA already has working UE5 `WorldPartitionStreamingSourceComponent` creation code in [`src/s2x_ue.cpp:275-301`](../src/s2x_ue.cpp) (`s2m_travel_spawn_source()`), which spawns an `/Script/Engine.TargetPoint` with an enabled `WorldPartitionStreamingSourceComponent` (`bStreamingSourceEnabled = true`, `TargetState = 1`).

For Option 6B (behind a runtime kill-switch flag, e.g. `shostwpss=0` default off until soak-tested):
1. **Attach / follow remote target**: On Host (`src/s2m_bodies.cpp`), maintain one `WorldPartitionStreamingSourceComponent` per active remote view (attached to `Nola_RemoteTarget` or a dedicated `TargetPoint` teleported throttled at 1 Hz when Host–Client distance > `100 m`, destroyed when Client disconnects or returns within `80 m`).
2. **Streaming radius / priority**: Inspect `UWorldPartitionStreamingSourceComponent` properties (`Priority`, `TargetGrids`, `Shapes`, `bStreamingSourceEnabled`, `TargetState`) — ideally restrict `TargetGrids` to collision/gameplay grids or cap shape radius (~60–80 m) to avoid doubling Host full-LOD visual streaming.
3. **Lifecycle & safety**:
   - Tear down streaming sources before Host save/load (`#HLD` / `lshold`) and on `session_reset`.
   - Ensure `ldstrip` / save-stripper ignores any spawned `TargetPoint` streaming anchor (or attach directly to `Nola_RemoteTarget`, which is already stripped).

## Tradeoffs & Risks to Verify Live

- **Host RAM / VRAM / CPU hitching**: Streaming a second full World Partition bubble on Host can increase memory usage and hitching during fast Client movement (e.g., sprinting or fast-travel).
- **Engine stability**: Verify Stalker 2's World Partition subsystem handles multiple concurrent dynamic streaming sources for 30+ minutes across hubs (IKAR, Zalissya, Rostok) without GC crashes or HLOD/collision leaks.
- **Expected payoff**: Eliminates Host-side wallbangs at the root, fixes AI pathing/cover around distant Clients, and eliminates Host `TriggerManager r=-6` misses when players split up.
