# Epic Online Services (EOS) multiplayer route (design note)

Goal: let players connect across **all stores** (Steam, Epic Games Store, GOG, Xbox/Game Pass) without typing an IP, running a VPN, or forwarding ports. The host creates an EOS lobby and shares a short join code (or Epic friend invite if logged into Epic Account Services). NOLA automatically detects Steam (`steam_api64.dll`) or EOS (`EOSSDK-Win64-Shipping.dll`) by shipped SDK DLL presence and falls back cleanly to IP/LAN (the legacy `net` flag has been removed), keeping direct UDP (`nola join <ip[:port]>`, `nola scan`, `netpeer`) active alongside.

## 1. Recon & constraints

| Fact | Detail |
|---|---|
| Transport API | **EOS P2P (`EOS_P2P_*`)** — ICE/STUN UDP hole-punching with automatic fallback to free Epic TURN relays (`EOS_ERC_AllowRelays`, or `EOS_ERC_ForceRelays` for IP privacy). |
| Lobby / discovery | **EOS Lobbies (`EOS_Lobby_*`)** — host creates a lobby (up to 5 members, matching NOLA's max players) with lobby attribute `nola=2` and a short join code (`BucketId` / `JoinCode` attribute) for zero-login discovery. |
| Identity (cross-store) | **EOS Connect (`EOS_Connect_*`)** using `EOS_ECT_DEVICEID_ACCESS_TOKEN` (anonymous per-PC device ID, zero Epic account login required) — works identically on Steam, GOG, Game Pass, and Epic installs. Optional Epic Account Services (EAS) OAuth enables native Epic friends-list "Join Game" overlay later. |
| Credentials required | Unlike Steam (where the game already loads `steam_api64.dll` with AppID `1643320`), EOS requires a free Epic Developer Portal product (`ProductId`, `SandboxId`, `DeploymentId`, `ClientId`, `ClientSecret`). |
| SDK runtime | `EOSSDK-Win64-Shipping.dll` (~15–20 MB) is not initialized by STALKER 2's Steam build for NOLA. Load dynamically via `LoadLibraryW` / `GetProcAddress` (never static-linked) from the mod folder or game binaries so Steam and LAN/IP sessions never depend on it. |
| Packet size limit | `EOS_P2P_MAX_PACKET_SIZE = 1170` bytes. NOLA's `proto::MTU_SAFE = 1150` (`FRAG_SLICE = 1140`) in `src/s2r_net.h` is already lowered to fit cleanly with 20 B headroom (while `FRAG_SLICE_RX_MAX = 1190` stays wire-compatible with legacy peers). |
| Bandwidth to carry | Same relay_v2 stream as Steam: host median ~62 KB/s (p95 ~72.5 KB/s), client ~3 KB/s, largest unfragmented datagram ~4 KB (already split by `T_FRAG`). |
| GPL-3.0 licence note | The EOS SDK binary is proprietary (not MIT/GPL-compatible). Keep `s2r_eos.cpp` dynamically loading `EOSSDK-Win64-Shipping.dll` via flat C ABI headers/trampolines, and review GPL-3.0 distribution terms before bundling the proprietary DLL in releases (users can alternatively fetch or install it separately). |

## 2. Design

Same loopback-shim architecture as `src/s2r_steam.cpp`, leaving `src/s2r_net.cpp` (R1) untouched:

```
game relay (s2r::Net) 127.0.0.1:listen  <-UDP loopback->  shim 127.0.0.1:ephemeral  <-EOS_P2P (ICE/STUN/TURN)->  peer shim  <-loopback->  peer relay
```

- **Loopback shim.** `eos_route` points the relay's peer at `127.0.0.1:<shim port>`, binding `s2r::Net` to loopback only (no Windows Firewall prompt). The shim forwards each UDP datagram verbatim via `EOS_P2P_SendPacket` (`EOS_PR_UnreliableUnordered`, channel `0`, `bAllowDelayedDelivery = EOS_TRUE`) and pumps incoming `EOS_P2P_ReceivePacket` back to the relay's local UDP port.
- **MTU adjustment (`MTU_SAFE = 1150`, already implemented in `src/s2r_net.h`).** Lowering `proto::MTU_SAFE` from `1200` to `1150` (`FRAG_SLICE = 1140`, `-4.2%`) fits cleanly under EOS's 1170 B cap with 20 B headroom:
  - **100% wire-compatible** with legacy `1200`-MTU peers (`FRAG_SLICE_RX_MAX = 1190`; `FragRing::feed` reassembles arbitrary slice sizes using `idx`/`total` in the 10 B `T_FRAG` header).
  - **Negligible overhead**: ~`+0.3 KB/s` on a `65 KB/s` host stream; max reassembled message size stays `72.9 KB` (`64 × 1140`, ~18× larger than NOLA's ~4 KB peak datagram).
  - **Side benefit**: safer over WireGuard / Tailscale / PPPoE / IPv6 tunnels where effective path MTU can sit below 1400 B.
- **Owned pump thread (simpler than Steam).** Unlike `steam_api64.dll` (where the game owns `SteamAPI_RunCallbacks` on `OnlineAsyncTaskThreadSteam`, forcing an IAT trampoline hook), NOLA owns its own `EOS_HPlatform` handle and calls `EOS_Platform_Tick` directly on the shim thread (e.g. 5–10 ms cadence). Zero game-exe hooks or RVAs needed.
- **Host.** Initializes EOS Platform -> logs in via `EOS_Connect_Login` (`DeviceID`, creating one if missing) -> creates a lobby via `EOS_Lobby_CreateLobby` (`MaxLobbyMembers = max_clients + 1`, `EOS_LPL_PUBLICADVERTISED` or `INVITEONLY` with attribute `nola=2` and random 6-char `code` e.g. `K7M9P2`). Displays the join code in the NOLA menu/console (`nola eos code`). Tracks joined member `EOS_ProductUserId`s for multi-client routing (1 loopback shim port per peer, matching `s2r_steam.cpp` hub mode).
- **Client.** Logs in via `EOS_Connect_Login` (`DeviceID`) -> joins via `nola join <code>` or `eos join <code>` (`EOS_Lobby_CreateLobbySearch` filtering `nola=2` + `code=<code>`, then `EOS_Lobby_JoinLobby`). Verifies host ownership and `nola=2`; leaves and returns to waiting if host disconnects.
- **Sessions.** `EOS_P2P_AddNotifyPeerConnectionRequest` accepts only `EOS_ProductUserId`s currently present in the active lobby. Foreign P2P packets and non-relay loopback datagrams are dropped and counted (`foreign`, `local_foreign`).
- **Fallback.** Route selection is automatic by shipped SDK DLL presence (`steam_api64.dll` / `EOSSDK-Win64-Shipping.dll`, already wired in `src/s2r_steam.cpp` / `src/s2r_steam_x0.cpp`), keeping direct LAN/IP (`nola join <ip[:port]>`, `nola scan`, `netpeer`) active alongside, with `neteoswait=30` planned for EOS init timeout. If `EOSSDK-Win64-Shipping.dll` is missing, credentials are unset, or EOS Connect fails within the wait, log `eos.fallback` and fall back cleanly to IP. Steam-only installs never load `EOSSDK-Win64-Shipping.dll`.
- **Stop.** Leave/destroy lobby, close P2P sessions, release `EOS_HPlatform`, call `EOS_Shutdown`, join the shim thread.
- **Dev PCs.** Two instances on one PC cannot share the same `DeviceID` login simultaneously; either pass distinct device display names/temp credentials or connect directly over loopback IP via `nola join 127.0.0.1` (`netpeer=127.0.0.1`).

## 3. Planned files

- `src\s2r_eos.h`, `src\s2r_eos.cpp`: EOS Link (dynamic DLL loader, `EOS_HPlatform` pump thread, `DeviceID` login, lobby state machine, multi-peer P2P loopback shim). Zero `x0` or `UObject` dependency.
- `src\s2r_eos_x0.cpp`: `x0` glue (`eos_route(Config&)`, `eos_stop`, `eos` console command `status | code | join <code> | leave`, status line, automatic SDK route integration).
- `src\s2r_net.h`: `MTU_SAFE = 1150` (`FRAG_SLICE = 1140`) is already in place.
- `tests\eos\fake_eos_sdk.cpp`: fake `EOSSDK-Win64-Shipping.dll` reproducing `EOS_Platform_Tick`, `EOS_Connect`, `EOS_Lobby`, and `EOS_P2P` for offline unit tests (mirroring `tests\steam\`).

## 4. Status line and logs

`eos <state> self code peer(puid) port sent recv foreign nopeer send_err last_err sess_ok sess_rej ticks`
States: `loading_sdk`, `logging_in`, `creating_lobby`, `hosting`, `waiting_for_code`, `joining`, `joined`, `failed`.
All log lines follow canonical `<mod>.<event> k=v` logfmt (`eos.*`, `net.*`).

## 5. Open unknowns (live verification needed)

1. Whether `EOS_P2P` sustained throughput over Epic TURN relays holds 65–75 KB/s cleanly during 4–5 player combat and 6 MB save transfers without relay throttling.
2. Whether `EOS_Connect` `DeviceID` token refresh needs periodic renewal during multi-hour co-op sessions (`EOS_Connect_AddNotifyAuthExpiration`).
3. Whether shipping an EOS ClientSecret in an open-source repo is acceptable under Epic's rate-limit/abuse rules (or whether release builds inject credentials at CI build time + allow user-supplied `eos_cfg.txt`).
4. GPL-3.0 licence compatibility if distributing `EOSSDK-Win64-Shipping.dll` directly in release zips vs downloading on install.
