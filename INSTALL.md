# NOLA: Requirements and how to play

[← Back to the overview](README.md)

**You need**
- S.T.A.L.K.E.R. 2: Heart of Chornobyl on Windows 10 or 11, game build 26123434 (with the Cost of Hope DLC). Other builds are not supported; a game update can break NOLA until it is updated.
- Every player on the same NOLA version.
- **Unified connection (`net=auto`, default):** Steam Friends works out of the box on Steam builds (every player is a Steam friend of the host with the Steam overlay on), EOS is auto-detected when `EOSSDK-Win64-Shipping.dll` is shipped, and direct LAN/IP (`nola join <ip>` / `nola scan`, or a VPN such as Radmin) stays available at the same time.

**Quick start**
1. Close the game. Run the NOLA installer on every PC (it asks for administrator rights only when needed and installs the unified `net=auto` setup automatically — no Steam-vs-IP choice needed).
2. Start the game. The main menu now has **Host co-op** and **Join co-op**.
3. The host picks Host co-op and then loads a world (Continue, Load or New Game).
4. The others pick Join co-op. With Steam Friends, the host presses the Home key in the world to open the invite window (or friends use Join Game in Steam). For direct LAN/IP, joiners can run `nola join <host IP>` or `nola scan` in the console (or pre-seed `netpeer` in `flags.txt`).
5. To play solo, ignore both entries.

The installer keeps a backup of every file it replaces. Running it again lets you uninstall and puts everything back. It never touches your saves. The download contains full install notes.

---

[← Back to the overview](README.md)
