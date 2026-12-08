# NOLA: Requirements and how to play

[← Back to the overview](README.md)

**You need**
- S.T.A.L.K.E.R. 2: Heart of Chornobyl on Windows 10 or 11, game build 26123434 (with the Cost of Hope DLC). Other builds are not supported; a game update can break NOLA until it is updated.
- Every player on the same NOLA version.
- **Unified connection (`net=auto`, default):** Steam Friends works out of the box on Steam builds (every player is a Steam friend of the host with the Steam overlay on), EOS is auto-detected when `EOSSDK-Win64-Shipping.dll` is shipped, and direct LAN/IP (`nola join <ip>` / `nola scan`, or a VPN such as Radmin) stays available at the same time.

**Install (drop-in zip — no installer script)**
1. Close the game.
2. Extract the NOLA zip directly into your S.T.A.L.K.E.R. 2 install root (for example `C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl\`), merging the `Stalker2\` folder.
   - If you already have other UE4SS mods installed, keep your existing `Stalker2\Binaries\Win64\ue4ss\Mods\mods.txt` and add `NolaNative : 1` to it.
3. Start the game. NOLA automatically creates its per-user state and settings folder at `%LOCALAPPDATA%\Stalker2\Saved\NOLA\` on first launch (and migrates any legacy `C:\nola_bridge\` files automatically).

**Quick start**
1. Start the game. The main menu now has **Host co-op** and **Join co-op**.
2. The host picks **Host co-op** and loads a world (Continue, Load or New Game).
3. The others pick **Join co-op**. With Steam Friends, the host presses **Home** in the world to open the invite window (or friends use Join Game in Steam). For direct LAN/IP, joiners can run `nola join <host IP>`, `nola scan`, or `nola peers add <host IP>` in the UE4SS console.
4. To play solo, ignore both entries.

**Uninstall**
- Delete `Stalker2\Binaries\Win64\ue4ss\Mods\NolaNative\` and `Stalker2\Content\Paks\~mods\zzzzzz_Nola_P.pak` (and remove `NolaNative : 1` from `mods.txt`, or delete `dwmapi.dll` + `ue4ss\` if you have no other UE4SS mods). Your solo saves are never touched.

---

[← Back to the overview](README.md)
