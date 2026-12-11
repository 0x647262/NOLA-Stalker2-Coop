# NOLA: Requirements and how to play

[← Back to the overview](README.md)

**You need**
- S.T.A.L.K.E.R. 2: Heart of Chornobyl on Windows 10 or 11, game build 26123434 (with the Cost of Hope DLC). Other builds are not supported; a game update can break NOLA until it is updated.
- Every player on the same NOLA version.
- **Automatic transport detection (no `net` flag needed):** NOLA automatically detects Steam (`steam_api64.dll`) or EOS (`EOSSDK-Win64-Shipping.dll`) by DLL presence and falls back cleanly to IP/LAN. Steam Friends works out of the box on Steam builds (every player is a Steam friend of the host with the Steam overlay on), while direct LAN/IP (`nola join <ip[:port]>`, `nola scan`, or a VPN such as Radmin) stays available at the same time.

**Install (drop-in zip — no installer script)**
1. Close the game.
2. Extract the NOLA zip directly into your S.T.A.L.K.E.R. 2 install root (for example `C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl\`), merging the `Stalker2\` folder.
   - If you already have other UE4SS mods installed, keep your existing `Stalker2\Binaries\Win64\ue4ss\Mods\mods.txt` and add `NolaNative : 1` to it.
3. Start the game. NOLA automatically creates its per-user state and settings folder at `%LOCALAPPDATA%\Stalker2\Saved\NOLA\` on first launch (and migrates any legacy `C:\nola_bridge\` files automatically).

**Quick start**
1. Start the game. With drop-in hosting on by default (`hostdefault=1`, `steaminvite=0`), co-op saves stay isolated in `SaveGamesNOLA\` (`coopsaves=1`, `coopsavedir=SaveGamesNOLA`) on both host and joiners, your game is ready to host as soon as you load in, and the main menu adds **Join co-op** (set `hostdefault=0` if you prefer the separate **Host co-op** menu entry).
2. **Host:** load any world (Continue, Load or New Game). Your session is ready in the background — press **Home** whenever you want to open the Steam invite overlay (or let friends click Join Game in Steam).
3. **Joiners:** pick **Join co-op** in the main menu (or accept a Steam invite). For direct LAN/IP, run `nola join <ip[:port]>`, `nola peer scan`, or `nola peer add <ip>` in the UE4SS console (`nola peer reconnect` recovers/rejoins a stalled session).
4. **Playing solo:** just play normally without inviting anyone.

**Playing with other mods**
- Cosmetic, texture, audio, lighting, HUD, and QoL mods work out of the box when host and clients share the same `~mods`.
- For item, balance, weapon, armor, stash, vendor, or quest mods, see the [Mod support guide](docs/MOD_SUPPORT.md) for zero-rebuild syncing via `python tools/sync_modpack.py` and ZoneKit subsystem isolation.

**One pak, one copy**
- NOLA ships a single compressed `Stalker2\Content\Paks\~mods\zzzzzz_Nola_P.pak` (`~4.2 MB`, schema v2: every NOLA prototype node lives inside it, including the NPC-copy and loot-body prototypes). If an older install left `zzzzzzz_NolaNpcCopy_P.pak` (7 `z`s) next to it, **delete it**: the 7-`z` name mounts later and shadows the current NOLA prototypes. `python tools/sync_modpack.py` removes it automatically when it rebuilds the pak.

**Uninstall**
- Delete `Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\` and `Stalker2\Content\Paks\~mods\zzzzzz_Nola_P.pak` (plus any legacy `zzzzzzz_NolaNpcCopy_P.pak`) and remove `NolaNative : 1` from `mods.txt`, or delete `dwmapi.dll` + `ue4ss\` if you have no other UE4SS mods. Your solo saves are never touched.

---

[← Back to the overview](README.md)
