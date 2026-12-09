# NOLA: Roadmap

[← Back to the overview](README.md)

## V1 (released: v1.0 – v1.5.2+)
Drop-in default hosting (`hostdefault=1`, `hostcoopsave=0`, `steaminvite=0` — load your normal save and press **Home** to invite, single **Join co-op** button in the main menu), automatic Steam / EOS / LAN-IP transport detection (`nola join <ip[:port]>`), tuned Steam SDR save transfers, up to 5 players, a shared world with host-run NPCs, physics props, shared stash locking, count-based artifacts, Wwise detector/guitar audio sync, shared drops, bodies, locks and quest items, a story that follows the host, per-player characters with join-time `overridePos` spawn placement beside the host, downed and revive, friendly fire, loading together, **17 built-in languages** with runtime community overlays, **zero-rebuild modpack & mod-author overlays** ([Mod support](docs/MOD_SUPPORT.md)), ZoneKit `UModWorldSubsystem` co-op isolation, 4-tier logfmt diagnostics, and `Stalker2PerfFix`-compatible Tier-1 performance CVars.

## V2 (planned)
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
- Shared map waypoint and teammate markers on the PDA map.
- A settings page in the game and a connection indicator.
- Travelling together and regrouping.
- Companions that take orders.
- Moving the A-Life around when players are far apart.

---

[← Back to the overview](README.md)
