# Epic Online Services (EOS) multiplayer route (implementation note)

Goal: let players connect across **all stores** (Steam, Epic Games Store, GOG, Xbox/Game Pass) without typing an IP, running a VPN, or forwarding ports. The host creates an EOS lobby (`nola host eos`) and shares a short join code (or peer PUID via `nola peer eos`). NOLA automatically detects active Steam (`steam_api64.dll`, `SteamAppId`/`SteamGameId`, `exe_dir\steam_appid.txt`, or `\steamapps\common\`) before checking `EOSSDK-Win64-Shipping.dll`, falling back cleanly to IP/LAN while keeping direct UDP (`nola peer ip ...` / `nola join <ip[:port]>`, `nola peer scan`, `netpeer`) and lazy EOS commands (`nola peer eos ...`) available alongside.

## 1. Recon & constraints

| Fact | Detail |
|---|---|
| Transport API | **EOS P2P (`EOS_P2P_*`)** — ICE/STUN UDP hole-punching with configurable Epic TURN relays (`eosrelay=0\|1\|2`: `NoRelays` / `AllowRelays` / `ForceRelays`), socket name `"NOLA2"`, and `4 MB` P2P packet queue (`P2P_QUEUE_BYTES`). |
| Lobby / discovery | **EOS Lobbies (`EOS_Lobby_*`)** — host creates a `EOS_LPL_PUBLICADVERTISED` lobby (up to 5 members) with `BucketId = "NOLA2:<CODE>"` (6-char code with `>= 1` digit) and attributes `nola=2`, `host=<puid>`, `name=<name>`, `code=<CODE>`, and `nola_wire=<xxh64>` for `WireVersion` gating (`ENTER_WIRE_MISMATCH = 102`). Peer PUID lookups use `EOS_LobbySearch_SetTargetUserId` alone (mutually exclusive with `SetParameter`/`SetLobbyId`). |
| Identity (cross-store) | **EOS Connect (`EOS_Connect_*`)** using `EOS_ECT_DEVICEID_ACCESS_TOKEN` (`10`, anonymous per-PC device ID, zero Epic account login required; handles `EOS_DuplicateNotAllowed = 24`) plus `EOS_Connect_AddNotifyAuthExpiration` 60-minute token refresh — works identically on Steam, GOG, Game Pass, and Epic installs. |
| Credentials required | EOS requires an Epic Developer Portal product (`ProductId`, `SandboxId`, `DeploymentId`, `ClientId`, `ClientSecret`) via `eos.ini` / env vars; missing credentials fast-fail in `< 1 ms` before `LoadLibraryW("EOSSDK-Win64-Shipping.dll")` and fall back to LAN/IP. |
| SDK runtime | `EOSSDK-Win64-Shipping.dll` (~15–20 MB) is loaded dynamically via `LoadLibraryW` / `GetProcAddress` (never static-linked) using clean-room flat C ABI headers (`src/s2r_eos_abi.h`, `#pragma pack(push, 8)`). |
| Packet size limit | `EOS_P2P_MAX_PACKET_SIZE = 1170` bytes. NOLA's `proto::MTU_SAFE = 1150` (`FRAG_SLICE = 1140`) in `src/s2r_net.h` fits cleanly with 20 B headroom (while `FRAG_SLICE_RX_MAX = 1190` stays wire-compatible with legacy peers). |
| Bandwidth to carry | Same relay_v2 stream as Steam: host median ~62 KB/s (p95 ~72.5 KB/s), client ~3 KB/s, largest unfragmented datagram ~4 KB (already split by `T_FRAG`). |
| GPL-3.0 licence note | The EOS SDK binary is proprietary (not MIT/GPL-compatible). Keep `s2r_eos.cpp` dynamically loading `EOSSDK-Win64-Shipping.dll` via `src/s2r_eos_abi.h`, and review GPL-3.0 distribution terms before bundling the proprietary DLL in releases. |

## 2. Design

Same loopback-shim architecture as `src/s2r_steam.cpp`, leaving `src/s2r_net_relay.cpp` untouched:

```
game relay (s2r::Net) 127.0.0.1:listen  <-UDP loopback->  shim 127.0.0.1:ephemeral  <-EOS_P2P (ICE/STUN/TURN)->  peer shim  <-loopback->  peer relay
```

- **Loopback shim.** `eos_route` points the relay's peer at `127.0.0.1:<shim port>`, binding `s2r::Net` to loopback only (no Windows Firewall prompt). The shim forwards each UDP datagram verbatim via `EOS_P2P_SendPacket` (`EOS_PR_UnreliableUnordered`, channel `0`, `bAllowDelayedDelivery = EOS_FALSE` once connected to avoid stale burst floods) and drains incoming `EOS_P2P_ReceivePacket` (`OutSocketId.ApiVersion = 1`) back to the relay's local UDP port.
- **MTU adjustment (`MTU_SAFE = 1150`, in `src/s2r_net.h`).** Lowering `proto::MTU_SAFE` from `1200` to `1150` (`FRAG_SLICE = 1140`, `-4.2%`) fits cleanly under EOS's 1170 B cap with 20 B headroom while staying 100% wire-compatible with legacy `1200`-MTU peers (`FRAG_SLICE_RX_MAX = 1190`).
- **GameThread `Rate::frame` pumping (zero `std::thread`).** NOLA owns its `EOS_HPlatform` handle and pumps `EOS_Platform_Tick` + non-blocking UDP/P2P drain inside `eos_pump_frame()` on the UE4SS game thread (`x0::Rate::frame`). Zero background threads (avoiding hot-reload teardown races and `tests/hot/coverage.py` thread hazards) and zero game-exe hooks/RVAs.
- **Host.** Initializes EOS Platform -> logs in via `EOS_Connect_Login` (`DeviceID`, creating one if missing) -> creates a `EOS_LPL_PUBLICADVERTISED` lobby (`MaxLobbyMembers = max_clients + 1`, `BucketId = "NOLA2:<CODE>"`, `nola=2`, `code=<CODE>`, `nola_wire=<xxh64>`). Press **Home** to copy the join code to clipboard or run `nola peer code [copy]`. Tracks joined member `EOS_ProductUserId`s for multi-client routing (1 loopback shim port per peer, matching `s2r_steam.cpp` hub mode).
- **Client.** Logs in via `EOS_Connect_Login` (`DeviceID`) -> joins via `nola peer join <code|puid|alias|index>` (`nola peer eos ...`). Validates `nola=2` and `nola_wire` (`wirechk=1`, rejecting mismatches with `ENTER_WIRE_MISMATCH = 102` before joining) and queues lazy commands until `K::ready` when started on demand. Saved EOS peers live in `eospeers` (`id:alias` CSV).
- **Sessions.** `EOS_P2P_AddNotifyPeerConnectionRequest` accepts only `EOS_ProductUserId`s currently present in the active lobby. Foreign P2P packets and non-relay loopback datagrams are dropped and counted (`foreign`, `local_foreign`).
- **Fallback.** Route selection is automatic (`detect_sdk()` in `src/s2r_steam.cpp`), with `neteoswait=30` (default `30` s) for EOS init timeout. If `EOSSDK-Win64-Shipping.dll` is missing, credentials are unset (`< 1 ms` fast-fail), or EOS Connect fails within `neteoswait`, NOLA logs `eos.config` / `eos.fail` and falls back cleanly to IP.
- **Stop.** Leave/destroy lobby, close P2P sessions, release `EOS_HPlatform`, call `EOS_Shutdown` synchronously on shutdown/hot-reload.
- **Dev PCs.** Two instances on one PC cannot share the same `DeviceID` login simultaneously; either pass distinct device display names/temp credentials or connect directly over loopback IP via `nola join 127.0.0.1` (`netpeer=127.0.0.1`).

## 3. Files

- `src\s2r_eos_abi.h`: clean-room EOS C-API ABI header (`#pragma pack(push, 8)`, `EOS_Bool = int32_t`, `EOS_ECT_DEVICEID_ACCESS_TOKEN = 10`, `EOS_DuplicateNotAllowed = 24`).
- `src\s2r_eos.h`, `src\s2r_eos.cpp`: EOS Link (dynamic DLL loader, `bcrypt` CSPRNG join codes, `DeviceID` login + 60-min `AuthExpiration` refresh, lobby/scan state machine, `KEY_WIRE` validation, multi-peer P2P loopback shim). Zero `x0`, `UObject`, or `std::thread` dependency.
- `src\s2r_eos_x0.cpp`: `x0` glue (`eos_pump_frame`, `eos_host_open`, `eos_join_code_or_puid`, `eos_scan`, `eos_probe_code`, lazy `K::ready` command queue, `nola_eos_c_*` C bridge for `s2r_steam_x0.cpp`).
- `src\s2m_console.cpp` + `src\s2m_console_logic.h`: unified `nola peer` CLI (`eos|steam|ip` `list|scan|join|add|remove|clear|invite|code|id|restart|reconnect`) and `eospeers`/`steampeers` persistence.
- `tests\eos\fake_eos_sdk.cpp`, `eos_test.cpp`, `check_abi.cpp`, `smoke_real_dll.cpp` (built from the Ninja graph in `tests\test_build.py`): ABI layout static assertions, fake-SDK offline test suite (registered as `eos` in `tests\suites.tsv`, run with `tests\run_tests.py --only eos`), and optional real-DLL smoke test.

## 4. Status line and logs

`eos <state> self code peer(puid) port sent recv foreign nopeer send_err last_err sess_ok sess_rej ticks`
States: `loading_sdk`, `logging_in`, `creating_lobby`, `hosting`, `waiting_for_code`, `joining`, `joined`, `failed`.
All log lines emit canonical `<mod>.<event> k=v` logfmt (`eos.*`, `net.*`).

## 5. Open unknowns (live verification needed)

1. Whether `EOS_P2P` sustained throughput over Epic TURN relays holds 65–75 KB/s cleanly during 4–5 player combat and 6 MB save transfers without relay throttling.
2. Whether shipping an EOS ClientSecret in an open-source repo is acceptable under Epic's rate-limit/abuse rules (or whether release builds inject credentials at CI build time + allow user-supplied `eos.ini`).
3. GPL-3.0 licence compatibility if distributing `EOSSDK-Win64-Shipping.dll` directly in release zips vs downloading on install.
