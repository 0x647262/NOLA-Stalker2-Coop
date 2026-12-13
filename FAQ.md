# NOLA: FAQ

[← Back to the overview](README.md)

**Is it safe for my saves?**
Co-op saves default to their own `SaveGamesNOLA\` folder on both host (`hostcoopsave=1`) and joiners (`coopsaves=1`), seeded once from your normal saves on first setup (`csaveseed=1`) so solo campaigns are kept separate (set `hostcoopsave=0` in [Settings](FLAGS.md) only if you want hosting to read/write normal `SaveGames\` directly). Either way, NOLA is still in active development: back up your saves first.

**Do all players need the DLC?**
The mod was built and tested on the build that includes the Cost of Hope DLC. Setups without it have not been tested.

**Can I use it with other mods?**
Yes! Cosmetic, texture, lighting, audio, HUD, and QoL mods work out of the box when every player has the same `~mods`. For mods that change gameplay data (weapons, armor, balance, stashes, vendors, or quests), NOLA includes a **zero-rebuild 5-layer runtime overlay system** (`python tools/sync_modpack.py` for whole modpacks, in-pak `NOLA/` overlays, and stackable `mod_data\<ModName>\` patches for mod authors) plus **ZoneKit `UModWorldSubsystem` co-op isolation** (`vaultmodsub` / `vaultmodsub_deny`). NOLA also detects and yields cleanly to `Stalker2PerfFix`. See the full [Mod support guide](docs/MOD_SUPPORT.md).

**Why only the Steam version?**
The Steam build (Update 2.1, build 26123434) is the primary development and testing target. NOLA auto-detects Steam (`steam_api64.dll`) or EOS (`EOSSDK-Win64-Shipping.dll`) by DLL presence and falls back to direct LAN/IP (`nola join <ip[:port]>`); full cross-store EOS support is designed in [docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md).

**Is V1 final?**
No. The current version is v1.6.x, which is still in development (see the [Changelog](CHANGELOG.md)). What is shipped and what is planned next is in the [Roadmap](ROADMAP.md).

---

[← Back to the overview](README.md)
