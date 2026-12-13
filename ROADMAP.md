# NOLA: Roadmap

[← Back to the overview](README.md)

## V1 (released: v1.0 – v1.6.1; v1.6.x in development)
Drop-in default hosting (`hostdefault=1`, `hostcoopsave=1`, `steaminvite=0` — isolated `SaveGamesNOLA\` host/client stores, press **Home** to invite, single **Join co-op** button in the main menu), automatic Steam / EOS / LAN-IP transport detection (`nola join <ip[:port]>`), tuned Steam SDR save transfers (with `wp_cache` instant hash-hit transfers), binary quantized NPC replication with distance tiers (`<40m / <80m / <120m / >=120m`), up to 5 players, a shared world with host-run NPCs, physics props, shared stash locking, count-based artifacts, Wwise detector/guitar audio sync, shared drops, bodies, locks, quest items, and PDA waypoints (`pwpsync`), a story that follows the host, per-player characters with join-time `overridePos` spawn placement beside the host, downed and revive, friendly fire, loading together, **17 built-in languages** with runtime community overlays, **zero-rebuild modpack & mod-author overlays** ([Mod support](docs/MOD_SUPPORT.md)), ZoneKit `UModWorldSubsystem` co-op isolation, async 4-tier logfmt diagnostics, and `Stalker2PerfFix`-compatible Tier-1 performance CVars.

## v1.6.x (in progress)
- Bring over the rest of v1.6.0 and v1.6.1: team marks ([issue #85](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/85)), per-save looted containers ([issue #106](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/106)), pausing item sync in solo play ([issue #83](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/83)) and the adaptive NPC motion smoothing.
- Sync mutant abilities that play no animation (such as a cat's sound tricks) to joiners.
- Live tests of everything new in v1.6.x with both players on the same build.

## V2 (planned)
- Remove the legacy `hostcoopsave=0` toggle in favor of NOLA-isolated co-op saves and ship a release save-migration helper script to convert normal saves into NOLA host saves.
- Cross-store Epic Online Services (EOS) P2P & lobby transport ([docs/EPIC_DESIGN.md](docs/EPIC_DESIGN.md)).
- Enemy direction markers on the compass.
- A fix for the occasional extra body after very long teleports.
- Full live verification of swapping host and joiner roles with a joiner's own save.
- A fix for NPC copy parking.
- Proper 3, 4 and 5 player long-session live tests.
- Keep weapon upgrades on restored items across joins and reloads.
- Shared trader stock.

## Ideas (studied, not promised)
- Voice chat on one key (close range and radio).
- Harder enemies when more players are in the Zone.
- A settings page in the game and a connection indicator.
- Travelling together and regrouping.
- Companions that take orders.
- Moving the A-Life around when players are far apart.

---

[← Back to the overview](README.md)
