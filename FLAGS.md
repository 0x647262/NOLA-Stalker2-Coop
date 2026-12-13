# NOLA: Settings (flags)

[← Back to the overview](README.md)

NOLA keeps its settings in one small text file. You can open it, switch features off, or change a few numbers (like how long you can bleed out). This page explains the settings that are safe and useful for players.

You never have to touch this file to play. The defaults are the ones NOLA was tested with.

## The settings file

- **Where it is:** `%LOCALAPPDATA%\Stalker2\Saved\NOLA\flags.txt` (created automatically per Windows user; set env var `S2_BRIDGE` to override. Existing files in legacy `C:\nola_bridge\` are migrated automatically on first launch).
- **How to edit it:**
  - In-game from the UE4SS console: `nola config list` (shows player options), `nola config list all`, `nola config diff` (changed or host-overridden options), `nola config get <key>`, `nola config set <key> <value>` (updates live and saves to `flags.txt`), `nola config reset <key>` (restores default and removes from `flags.txt`).
  - Or edit `flags.txt` in Notepad while the game is closed — only add lines you want to override (every default is embedded inside `main.dll` from `data/flags.tsv`).
- **Format:** one `key=value` per line, no spaces and no quotes. Values in `flags.txt` and `nola config set` may only contain `[A-Za-z0-9._-,:]` (no `/`, `;`, or spaces).
- **Values:** most settings are **1 = on** and **0 = off**. Some are numbers (seconds, a scale, a distance) or a word (like `auto`, `info`, or a comma-separated list).
- **To reset to defaults:** delete or rename `flags.txt` (the DLL falls back to built-in defaults). Your saves are never touched.

## Do all players need the same settings?

Mostly it does not matter, because **the host decides**. These settings are sent from the host to everyone who joins, and they **follow the host automatically** while you are in the host's game. They are marked with 🔗 in the tables below. Your own value comes back when you leave the session. So for a 🔗 setting you only need to change it on the **host's** PC.

For the settings without 🔗, each PC uses its own file. Most of them only matter on one side (for example the connection lines are for the player who joins by IP). If you are not sure, the simplest safe rule is: **everybody uses the same file and the same NOLA version.**

For this to work, `hostcfg` must stay on (see "Don't change" below).

If you change a 🔗 setting on a joiner (in `flags.txt` or the console), the log warns and the console marks it `[host-controlled]`: the host's value replaces yours while you are connected.

## Connecting

NOLA automatically detects active Steam (`steam_api64.dll` / `SteamAppId` / `steam_appid.txt`) or Epic Online Services (`EOSSDK-Win64-Shipping.dll`) and falls back cleanly to IP/LAN (the old `net` flag has been removed). On Steam, you can also spin up cross-store EOS on demand (`nola peer eos host`, `nola peer code`, or `nola peer join <6-char-code>`). Direct IP connect (`nola join <ip[:port]>`, `nola peer scan`, or `netpeer`) stays available alongside Steam and EOS at all times, and `nola peer reconnect` captures your current session, resets the transport, and re-hosts or re-joins cleanly.

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `netpeer` | `127.0.0.1` (optional list) | Optional pre-seeded LAN/VPN host IP(s), separated by commas, for example `192.168.0.10,192.168.0.11,26.1.2.3` (manage live from the console with `nola peer list`, `nola peer scan`, `nola peer add <addr>`, `nola peer remove <#|addr>`, `nola peer join <#>`). Join co-op tries each one until a host answers; hosting ignores it, so every player can use the same list. Not needed for Steam Friends or EOS codes. | Not an on/off switch. Leave unset or pass one or more comma-separated addresses. |
| `netlisten` | `0` | LAN/IP only: the UDP port this PC listens on. `0` = `7779` on the host, `7778` on a joiner. | Not a switch. Change it only if another program uses the port; the other PC's `netpeerport` must match. |
| `netpeerport` | `0` | LAN/IP only: the UDP port of the other PC. `0` = `7778` when you host, `7779` when you join. | Not a switch. Set it to the other PC's `netlisten` if that was changed. |
| `steamice` | `2` | How Steam connects the PCs. `2` = directly over private (LAN) addresses, otherwise through Valve's relay, so no public IP is shared. `0` = always through Valve's relay. `4` or `6` = also allow a direct connection over public addresses, which shows your public IP to the other player. `-2` = leave Steam's own setting. Other values fall back to `2`. | `0` keeps every connection on the relay, which can add delay on a LAN. |
| `eospeers` | *(empty)* | Saved Epic Online Services peer PUIDs (`<32-hex-puid>:<alias>`, CSV). Managed via `nola peer add eos <puid> [alias]` and probed via `nola peer scan eos`. | Empty = no pre-saved EOS friends; 6-char join codes (`nola peer code` / `nola peer join <CODE>`) still work. |
| `eosrelay` | `1` | EOS P2P relay mode: `1` = allow Epic TURN relays + direct ICE punch (`EOS_ERC_AllowRelays`), `2` = force TURN relays (`EOS_ERC_ForceRelays` for strict IP privacy). | `0` (`NoRelays`) disables relay fallback and breaks strict NAT connections. |
| `steampeers` | *(empty)* | Pinned Steam peer IDs (`<steamid64>:<alias>`, CSV). Managed via `nola peer add steam <id> [alias]`. | Empty = shows only currently visible Steam friends in `nola peer list`. |
| `hostdefault` | `1` | Drop-in hosting by default: your co-op save is host-ready automatically (press **Home** in-game to invite), and the main menu shows a single **Join co-op** button. | Restores the legacy **Host co-op** + **Join co-op** menu buttons and only hosts when you click **Host co-op**. |
| `maxclients` | `4` | How many other players the host accepts. The host plus 4 joiners is 5 players in total. | Use a smaller number for a smaller session. For example `2` means the host plus 2 friends. 4 is the most. |
| `netbin` 🔗 | `1` | Uses quantized binary NPC replication across NOLA's 3-lane scheduler (`P0` urgent control/audio, `P1` gameplay/movement `T_NPCB`/`T_STR`, `P2` bulk quest/vault) with stationary-NPC sleep and settled-corpse throttling. | Falls back to text `NN`/`NL` NPC replication (`0`). |
| `iohz` 🔗 | `30` | Host/client network sync cadence in Hz (`30` Hz default). | Lowering reduces tick rate; `30` keeps NPCs and player hits responsive. |
| `steaminvite` | `0` | Steam only: when `1`, automatically opens the Steam invite overlay as soon as hosting starts. Default `0` so normal play is never interrupted — press **Home** in-game to invite friends. | Leave `0` to open the invite overlay manually with **Home**; set `1` to pop it open automatically on host start. |
| `steamjoin` | `1` | Steam only: "Join co-op" looks for your Steam friends' hosted games. | "Join co-op" no longer finds Steam hosts. Leave this on if you use Steam. |
| `joinport` | `1` | When you join, you are moved next to the host. | You stay where your own game loaded you, maybe far from the host. |
| `joinm` | `10` | Distance in metres. If you are already closer to the host than this when you join, you are not moved. | A bigger number means you are moved less often. A smaller number moves you even when you are quite close. |
| `cpp_port`, `cpp_net`, `cpp_session`, `cpp_world`, `cpp_npc`, `cpp_pop`, `cpp_items`, `cpp_bodies`, `cpp_damage`, `cpp_lock`, `cpp_quest`, `cpp_save`, `cpp_travel` | `1` | ⚠️ **Don't change.** These switch on the parts of the mod that do the real work (the connection, the shared world, NPCs, items, damage, quests, saves, travel). | Co-op stops working or breaks in strange ways. |
| `natnpc` | `1` | ⚠️ **Don't change.** This is how the host's NPCs and enemies appear and move on the joiners' PCs. | Joiners no longer see the host's NPCs and enemies properly. |
| `hostcfg` | `1` | ⚠️ **Don't change.** This is the thing that sends the host's settings (the 🔗 ones) to the joiners. | Joiners keep their own values, so the game can play differently for each player. |
| `joinmenu` | `1` | ⚠️ **Don't change.** The "Join co-op" entry in the main menu (and "Host co-op" when `hostdefault=0`). | You can no longer join (or start with `hostdefault=0`) a co-op game from the menu. |
| `menurole` | `1` | ⚠️ **Don't change.** Makes the game remember if you picked Host or Join, so it behaves the right way for that role. | The game can behave as the wrong role, and co-op breaks. |

## Shared world

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `doors` 🔗 | `1` | When one player opens or closes a door, it moves for the others too. | Doors are no longer copied. Each player sees their own door state. |
| `doorrot` | `1` | Copies swinging door rotation angles from the host so doors stay lined up between players. | Only open/closed door triggers are copied, not the exact swing angle. |
| `lockbrk` 🔗 | `1` | A padlock that one player breaks is broken for the others too. Uses dynamic UE reflection at runtime (no static `s2u_lockbrk.tsv` table needed). | Each player has to break the padlock themselves. |
| `dobj` 🔗 | `1` | Breakable objects (props you can smash) that one player breaks are broken for the others too (including pre-destruction hooks). | Smashed objects are not copied. Each player sees them broken only on the PC where they were smashed. (This works together with `dobjgen`, which also needs to stay `1`.) |
| `ien` 🔗 | `1` | Switches, levers and other things you can use are copied between players. | They are no longer copied, so one player can switch something and the others do not see it. |
| `pwpsync` | `1` | Syncs custom PDA map waypoints across players (`sWP`). | Players keep their own PDA custom waypoints locally. |
| `pcompass` | `1` | Shows each other player as a marker on your HUD compass at any distance. | No teammate markers on your compass. |
| `pcompmark` 🔗 | `30` | HUD compass marker icon ID for connected teammates. | Uses the selected marker icon ID (`0`–`35`). |
| `pmapmark` | `0` | Optional dedicated PDA world-map marker icon ID for teammates (`0` = off, `1`–`35` = icon). | `0` (default) = HUD compass marker only, no extra PDA map marker. |
| `anomsync` 🔗 | `1` | When a player triggers an anomaly, it also goes off for the other player. | Anomalies only react to the players on the PC where they are. |
| `anompeerr` 🔗 | `2500` | Anomaly hits and bubble pops within this many cm of the other player are shared with them, even when they happen far from you. | `0` = only anomalies around your own character are shared. |
| `anomshotpop` 🔗 | `1` | When the other player shoots a bubble that only your game has loaded, it pops for you and the pop is sent back to them. | Such bubbles stay intact on your side. |
| `anomroamlock` 🔗 | `1` | On a joiner, a wandering anomaly (a lightning or fire ball) that mirrors the host's ball has its own movement held off while the host's position stream drives it, and only while the host advertises that it relays the ball's activations. | `0` = the ball's own movement keeps running and the copy only follows the host's position, so the two can fight. |
| `idrop` 🔗 | `1` | An item that one player drops on the ground lies on the ground for everybody. | Dropped items stay only on your own PC. |
| `idropmax` | `200` | Most dropped items NOLA keeps track of at once. Over the limit, the drop farthest from every player is forgotten; if all of them are near a player, the new drop stays only on the PC that dropped it. | Not a switch. Lower values forget old drops sooner. |
| `idropfall` | `1500` | A dropped item that falls more than this many cm below where it came to rest is put back there and held still. After three put-backs it stops being sent. | Not a switch. Raise it if you drop items from high places on purpose. |
| `idropslide` | `10` | Seconds a dropped item may keep moving before NOLA treats it as sliding. | Not a switch. Works with `idropslidegap`. |
| `idropslidegap` | `0.5` | A sliding item's position is sent at most once every this many seconds. | Not a switch. Lower values follow a sliding item more closely but send more. |
| `idropdelta` | `1` | The host sends only the dropped items that moved, plus the full list every 5 s and whenever a drop appears, disappears or settles. | The host sends the full list of drops every time, which uses much more bandwidth when many drops are moving. |
| `idroptomb` | `1` | After the other player picks up an item you dropped, a leftover copy of it that shows up within about 3 m for the next 2 minutes is removed from your game. | `0` turns this off, so a leftover copy can stay on the ground. |
| `ground` 🔗 | `1` | When one player picks up an item lying on the ground, it disappears for the other players. | The same item can be picked up again by the other player. |
| `lootshare` 🔗 | `1` | A dead body has one shared list of loot, so every player sees the same items on it. | Each player can see a different list on the same body. |
| `sharedstash` 🔗 | `1` | Shared player stash with 1-at-a-time locking, so everyone shares the hub stash safely without item duplication. Legacy `sstash` defaults to `0`. | Turns off the locked shared stash. Each player uses their own stash. |
| `artdetmult` 🔗 | `1.25` | Artifacts that exist only on your PC are moved away by this many times the longest detector range, so no detector finds them. | Not a switch. Lower values can let a detector pick up such an artifact. |
| `artsync` 🔗 | `3` | Artifact synchronization mode across anomaly fields. `3` (default) = authoritative spawner + field artifact sync (tracks individual field artifacts, detector reveal/flee, and client-only field suppression). `2` = legacy count-based spawner tracking over `#AL`. `0` = fully independent per-player artifacts. | Not just an on/off switch: set `0` so every player can loot artifacts independently, `2` for shared counts, or `3` for full field parity. |
| `artperplayer` 🔗 | `0` | When `1` (with `artsync=2`), each anomaly field spawns one artifact per connected player instead of a single shared spawn. | `0` = standard single-spawn shared field count. |
| `emsync` 🔗 | `1` | Emissions follow the host. | Each PC runs its own emission schedule. |
| `wxfollow` | `1` | Joiners: when the host's weather changes, yours changes to match. | Your weather can be different from the host's. |
| `nopause` 🔗 | `1` | Opening the pause menu does not freeze the game, so nobody can stop the world for everybody else. | The game pauses on your PC when you open the menu, like in solo play. |
| `sleepsync` 🔗 | `1` | When one player goes to sleep, the other goes along. If the other player refuses or does not answer, the sleeper is put back. | Each player sleeps on their own. |
| `sleepmode` 🔗 | `1` | How the other player goes to sleep. `1` = at once. `2` = they must lie down in a bed themselves (they get a short time to do it). | Not an on/off switch. Only `1` and `2` mean something. |
| `wshot` | `1` | The host sends NPC gunshots to the joiners. | Joiners do not get those shots. |
| `wvoice` | `1` | NPC voice lines are sent to the joiners and played there. | Joiners do not hear those voices. |
| `vsub` | `1` | The host's NPC dialogue subtitles (speaker and line) are shown in the top-right corner while that NPC's voice line plays. Follows the game's subtitle setting when it can be read. | No relayed subtitles are shown. |
| `pamvoice` | `1` | The roars, screams, howls, growls and barks of the host's mutants are played on the joiners' copy of the mutant. | Joiners do not hear mutant roars. |
| `wvstop` | `1` | When the host's NPC is cut off mid-line, the joiner's copy of that voice line stops too. | The relayed line plays to its end. |
| `wvown` | `0` | When `1`, a relayed voice line is muted or stopped if your own copy of that NPC is already speaking. | `0` (default): relayed lines always play. |
| `wsfx` | `1` | Joiners: the relayed NPC shots and voices are played on your PC, with the gun sound and a muzzle flash. `2` also adds the bullet trace. | You do not hear or see them. |
| `padetbeep` | `1` | Plays Wwise audio when a remote player's artifact detector beeps. | You do not hear other players' artifact detector beeps. |
| `padetanombeep` | `1` | Plays Wwise audio when a remote player's anomaly detector beeps. | You do not hear other players' anomaly detector beeps. |
| `paguitar` | `1` | Plays Wwise audio when a remote player plays the campfire guitar. | You do not hear other players' guitar music. |

## Story and quests

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `qsync` 🔗 | `1` | ⚠️ Quest progress follows the host. Everybody's journal shows the host's mission. Other quest settings depend on this one. | Each player's quests go their own way, and the other quest features stop making sense. I would not turn it off. |
| `choice` 🔗 | `1` | Story choices stay with the host. A joiner who tries one is stopped and follows the host's choice, so nobody ends up on another path. | Joiners can make story choices that the host did not pick, and the players can split onto different paths. |
| `lead` 🔗 | `1` | ⚠️ When one player starts a story conversation or scene, the other player follows it and cannot start a different story conversation at the same time. | Both players can start story conversations at the same time, which can leave the story in different places. |
| `ldblk` 🔗 | `1` | While one player is in a story conversation, the other player cannot talk to people nearby. Traders stay free. Needs `lead=1`. | The other player can talk to other people during your conversation. |
| `qcatch` | `1` | If one player is behind in a mission, the missing steps are completed for them after a short wait. | A player who is behind stays behind. |
| `qshare` 🔗 | `1` | A quest item picked up by one player is given to the other players too (once, no copies). | Only the player who picked it up gets the quest item. |
| `qdrop` 🔗 | `1` | Drop a quest item by holding **D** on it in the inventory (enabled for both host and clients). | You cannot drop quest items. |
| `cine` 🔗 | `1` | The host's cutscenes and scenes are announced to everyone. Friendly fire is also paused during a cutscene. | Joiners are not told about the host's scenes. |
| `cjoin` 🔗 | `1` | Before a story scene starts, a player who is far away is moved next to the other player (far means more than about 15 m). | Players who are far apart stay where they are when the scene starts. |
| `cjloopwin` | `600` | Seconds. A story scene start that fires again within this time is treated as a looping sequence (a flyby, an ambient loop), so only its first start moves the far player next to the other one. | Every repeat of a looping sequence teleports the far player again. |
| `dlgpull` 🔗 | `1` | When the host starts a quest conversation (main or side quest, not a trader or small talk), a player who is far away is moved next to the host. Needs `cjoin=1`. | Only main-story scenes bring far players to the host. |
| `talkgate` | `1` | A dialogue with no locked camera counts as a conversation only when the host is talking to someone: he pressed interact on a nearby NPC, or the conversation window is open. Radio, PDA and scripted comment lines don't pull the other player and don't hide their character. | Every quest dialogue line counts, including radio comments, so the other player is pulled and hidden for each one. |
| `gatherdlg` 🔗 | `1` | Before the host starts a conversation for a mission already in the journal by pressing the talk key, the host waits until every player in the world is within about 15 m. A toast in the top-right corner shows who is missing and how far away they are. Pressing the talk key again after 10 s starts the conversation anyway, and the wait ends by itself after 30 s. Traders (including traders who also host a mission conversation) are never held, and other players are never held. | The host starts a mission conversation at once, wherever the others are. |
| `ftfollow` 🔗 | `1` | When one player uses a guide's fast travel, the other is taken along. **Not tested in game yet**, see [Features](FEATURES.md). | Each player fast travels on their own. |

## Your character

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `coopsaves` | `1` | ⚠️ Keeps both host and joiner co-op saves isolated in their own `SaveGamesNOLA\` folder (`coopsavedir=SaveGamesNOLA`), so your normal solo saves are never touched. | Co-op saves would share your normal solo save slots, so a co-op game can get mixed with your solo saves. Please don't. |
| `coopsavedir` | `SaveGamesNOLA` | Subfolder name under `%LOCALAPPDATA%\Stalker2\Saved\` for NOLA's isolated Host and Client co-op stores (`coopsaves=1`). | Set to a custom folder name if you want a separate co-op save root. |
| `clientarchgap` | `90` | Local-only (`hc=0`): minimum interval (seconds) between background Client solo backup autosaves in `SaveGamesNOLA\Client\`. | Lower values update the backup ring more often; higher values reduce save-hitch frequency during long sessions. |
| `puparmor` | `1` | Copies each remote player's worn armor onto their puppet, so you see the suit they are wearing. | Remote players keep the default puppet look instead of updating to match their armor. |
| `puplist` | `0` | Off until the parts list is proven on a live session. When on, each player sends the body parts its armor really uses, and the other PC dresses that player's character from that list, so suits with a built-in helmet (and modded suits) look the same on both PCs. A list with no face or head part is ignored and the table is used. | The other PC picks parts from its own armor table, which can leave a helmet or face out. |
| `pupparts` | `1` | After the other player's character is dressed, NOLA checks that the head, arms and body are all there. It shows parts that are hidden and dresses the character again once if parts are missing. | The other player can show up without a head or arms until they reload. |
| `pacustom` | `1` | Enables extended custom puppet animation wire slots (`x0..xz`, `y0..yz`) for mod-supplied 1P→3P overlays. | Disables custom mod puppet animation slots (vanilla slots only). |
| `csave`, `csmenu`, `csexit`, `cswc` | `1` | ⚠️ **Don't change.** Part of the co-op save system, and the fix for the false "corrupt save" popup. | Saving in co-op can go wrong, and the false "file is corrupted" popup can come back. |
| `n7` 🔗 | `1` | ⚠️ **Don't change.** This is how a joiner keeps their own character (gear, health, quick slots) in the host's world. | Joiners may not keep their own character. |
| `sxjoin`, `wsplice`, `wspair`, `wstrip`, `wspos`, `wpkg` | `1` | ⚠️ **Don't change.** These put the joiner's character into the host's world when they join. | Joining can fail or leave you with the wrong character. |

## Combat and survival

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `friendlyfire` 🔗 | `1` | Players can hurt each other, both ways (host to joiner and joiner to host). | Players cannot hurt each other. |
| `ffscale` 🔗 | `1.0` | How strong friendly fire is. `1.0` = full damage, `0.5` = half, `2.0` = double. | `0` = no damage between players (the same as `friendlyfire=0`). |
| `downaggro` 🔗 | `1` | While a player is down, enemies (humans and mutants) stop attacking them and pick the other player or nobody. They go back to normal as soon as the player is revived. | Enemies keep attacking players who are down, as before. |
| `downrescue` | `1` | While you are down and stuck, hold **Home** for 5 s to be moved beside the nearest standing player (you still need to be revived). | Holding Home does nothing while you are down. |
| `dmgin` | `1` | A joiner's bullets hurt the host's enemies. | A joiner's bullets stop hurting enemies. |
| `meleesync` | `1` | A joiner's knife and melee hits hurt the host's enemies. | A joiner's melee hits stop hurting enemies. |
| `ndlos` | `1` | Joiners: runs a local line-of-sight check when you are far from the host (beyond 120 m) and blocks remote NPC shots that pass through solid walls on your PC (prevents unloaded-building wallbangs). | Remote NPC bullet damage from the host is applied without checking local line of sight. |
| `lifeguard` 🔗 | `1` | ⚠️ The "downed" system. At low health you drop to the ground instead of dying, and a teammate can pick you up. | There is no downed state, you die in the normal way. Friendly fire and the other downed settings below stop working. |
| `downhp` 🔗 | `15` | The health level at which you go down. | Not a switch. A lower number means you have to be closer to death before you go down. |
| `downsecs` 🔗 | `300` | How many seconds you can stay down (the bleed-out time). `0` = no timer: you stay down until a teammate revives you. | Not a switch. Set `0` to disable the bleed-out timer, or another number of seconds (for example `30`). |
| `downdie` 🔗 | `1` | When `downsecs` runs out, you die. | With `0`, you stand up on your own after `downsecs` instead of dying. |
| `reviveitem` 🔗 | `1` | A teammate stands close, holds **F** with a medkit, and you get up. | With `0`, a teammate only has to stand close to you for `revivesecs` seconds, with no medkit needed. |
| `reviveradius` 🔗 | `300` | How close the helper must be, in centimetres. `300` is about 3 metres. | Not a switch. A bigger number lets the helper stand farther away. |
| `revivesecs` 🔗 | `3` | Used only when `reviveitem=0`: how many seconds the helper must stand close. | Does nothing while `reviveitem=1`. |
| `revivehp` 🔗 | `30` | The health you get back when you stand up. | Not a switch. A bigger number means you stand up healthier. (If `reviveheal=1`, the medkit's own healing is used instead.) |
| `reviveheal` 🔗 | `1` | The healing of the medkit your friend used is applied to you when you get up. | You get up with `revivehp` health instead. |
| `reviveextra` 🔗 | *(empty)* | Extra item SIDs, separated by commas, that also count as a revive medkit (on top of `revive_items.tsv`), for example items added by mods. | Only the listed revive items work. |
| `difficulty` 🔗 | `Medium` | Scales a joiner's weapon damage against the host's NPCs like the game's difficulty: `Easy` ×1.3, `Medium` ×1, `Hard` ×0.75 (`diff_weapon_mult_main.tsv`). Set it to the host's game difficulty. | Not a switch. Unknown names count as ×1. |
| `revholdsecs` 🔗 | `0` | Native revive hold time override (seconds) for holding **F** on a downed partner (`0` = use the game's default duration). | Leave `0` for the native Stalker 2 heal duration, or set a smaller/larger hold time. |
| `downnoweap` | `1` | While you are down, you have no weapon in your hands. | You keep your weapon in your hands while down. |
| `downcam` | `1` | While you are down, the camera is low, near the ground. | The camera stays at the normal height. |
| `bothdie` 🔗 | `1` | ⚠️ If one player dies, or all players are down, the others die too and the game goes back to the last save. This is the "everybody down means game over" rule. | A death does not drag the other players down with it. |
| `bothdown` 🔗 | `1` | When all players are down at the same time, it is game over at once (without waiting for the bleed-out). Needs `bothdie=1`. | Downed players keep bleeding until their own time runs out. |
| `dieload` 🔗 | `1` | Joiners: if you die, the "load save" buttons on the death screen are blocked. Only the host loads, and everybody follows. | Joiners can click "load" on their own death screen. |

## Loading and sessions

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `lsgate`, `lshold` | `1` | ⚠️ **Don't change.** A joiner waits on the loading screen until the host's world is ready. | The joiner no longer waits for the host's world, and joining can go wrong. |
| `loadswap` | `1` | Host: when you load a save, the lists of looted containers, picked-up artifacts and broken objects, and the world's mod data, are put back to that save's own copies at the start of the load, instead of after the world is up. | `0` = the current lists stay while the save loads, so a container looted after that save can stay hidden until the world is up. |
| `lshostskip` | `0` | Host only: when `1`, the host's own "press any button" loading screen is skipped automatically on a host load while a peer is connected. Default `0`: the host presses a key itself. | `0` (default) = after a host load with a peer connected, the host has to press a key to leave the loading screen, and joiners wait on theirs until it does (up to 120 s, `lsholdwait`). |
| `uitut` | `1` | NOLA's session messages (someone joined, someone left, connection lost) show in the game's tutorial-style box. | The messages stop using that box. |
| `leashm` | `350` | Joining: a joiner whose own last position is within this many metres of the host spawns there; farther away, they spawn beside the host. Also the starting distance of the co-op travel leash. | Not a switch. A smaller number puts joiners beside the host more often. |
| `buildchk` | `1` | At startup NOLA checks that the game exe matches the version it was built for. On a mismatch it shows a message and turns itself off for that session (no hooks are installed). | NOLA starts on any game version, at your own risk. |
| `fwarsafe` | `1` | Guards the game's faction-war cleanup against a known crash. | The guard is off and the crash can happen again. |
| `csaveseed` | `1` | The first time co-op opens an empty Host save folder, NOLA copies your normal campaigns into it once. Your normal saves are never changed. | The co-op Host save list starts empty. |

## Menu, language and performance

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `lang` | `auto` | UI language for NOLA's built-in menu/status strings (`auto` follows the game's language across 17 built-in locales: `en`, `uk`, `ar`, `cs`, `fr`, `de`, `it`, `ja`, `ko`, `pl`, `pt`, `ru`, `sr`, `zh-hans`, `zh-hant`, `es`, `tr`, plus optional community overlay files at `%LOCALAPPDATA%\Stalker2\Saved\NOLA\texts\<tag>.tsv`). | Not an on/off switch. Leave on `auto`, or set a specific tag such as `en`, `pt-br`, or `zh-hans`. |
| `perfcvar` | `1` | Local-only (`hc=0`): applies 9 safe Tier-1 UE5 parallel render/FX/audio CVars once per world load for smoother co-op frame pacing. Automatically yields (does nothing) if `Stalker2PerfFix` (`version.dll` + `Stalker2PerfFix.ini`/`.log`) is installed. | `0` = leaves stock UE5 CVars untouched. |
| `nolatitle` | `1` | The small NOLA logo in the main menu. | The logo is hidden. |
| `nolatitleimg` | `1` | The picture of the logo. | The logo is hidden (same as `nolatitle=0`). |

## Mods and ZoneKit isolation

See [Mod support](docs/MOD_SUPPORT.md) for the full guide to modpacks, overlays, and ZoneKit subsystems.

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `modstrict` 🔗 | `0` | When `1`, shows a prominent warning banner if host and client mod manifests (`~mods`, `ue4ss\Mods\` including `pack_data\` and `mod_data\`, and `mods.txt`) differ. | `0` (default) = log-only notice (`session.mod` / `session.mod_diff`) on mod mismatch. |
| `vaultmodsub` 🔗 | `1` | Host-controlled (`hc=1`): isolates per-player ZoneKit `UModWorldSubsystem` state (for example Backpacks PoNR `#2022` and `MWS_MCM_C`) on clients by suppressing host `.sav` `OnSaveDataLoaded` overwrites and persisting each client's own subsystem blobs in the co-op Vault / `Host\NolaMeta\nola_<hguid>.sav`. | `0` = clients load the host's `.sav` subsystem blobs directly (per-player ZoneKit mod state is overwritten by the host). |
| `vaultmodsub_deny` 🔗 | `PIR_ModWorldSubSystem_Main_C,PIR_ModWorldSubSystem_StashRework_C` | Host-controlled (`hc=1`): comma-separated **class-name or path-segment substrings** for world-scoped `UModWorldSubsystem` classes that should keep the host's `.sav` state instead of per-client Vault isolation (also configurable via `mod_meta.tsv`; `MWS_MCM_C` is `profile`-scoped in `data/mod_meta.tsv`). **Syntax rule:** no `/`, `;`, or spaces (only `[A-Za-z0-9._-,:]`). | Leave empty (unless defined in `mod_meta.tsv`) to isolate all `UModWorldSubsystem` classes, or list comma-separated substrings for world-scoped mods. |
| `alifeclgate` | `1` | Enables the Client-side native A-Life UID denylist (`0x704a76` / `0x221f7d8`) so host-suppressed ambient NPCs do not stream in locally on clients. | Disables native Client UID gating (relies solely on post-spawn A-Life hiding). |

## Diagnostics and debug

| Setting | Default | What it does | What happens if you turn it off |
|---|---|---|---|
| `logasync` | `1` | Offloads session log (`ue4ss\logs\nola.log`) and UE4SS warning/error mirror writes onto a dedicated batched background sink (`AsyncLogSink`) with non-blocking watchdog flushing to eliminate game-thread log stalls. | `0` = flushes log writes synchronously on the calling thread. |
| `logkeep` | `20` | Maximum number of timestamped `nola-<epoch>-<id>.log` session files retained in `ue4ss\logs\`. `0` disables automatic cleanup. | `0` = keep all historical session logs indefinitely. |
| `logue4ssall` | `0` | Also mirrors `Info`/`Debug` lines into `UE4SS.log` (by default only `Warn`, `Error`, `boot.log_file`, and `boot.hot_log` mirror to `UE4SS.log` while full NOLA output goes to `ue4ss\logs\nola.log`). | `0` (default) = keeps `UE4SS.log` clean and writes full NOLA session telemetry to `ue4ss\logs\nola.log`. |
| `nlogdebug` | `0` | Writes extra keyed diagnostic lines to the session log for bug reports (the same switch toggled by `nola log debug` / `nola log off` in the UE4SS console). | Normal, quieter logging (recommended unless you are troubleshooting a bug). |
| `nloglvl` | `info` | Minimum log severity written to the session log (`ue4ss\logs\nola.log`): `debug`, `info`, `warn`, `error`, or `silent` (`off`). Toggled in console via `nola log <mode>` (legacy alias: `logging`). | `info` (default) writes `Info`, `Warn`, and `Error` lines while suppressing `Debug` traces. |
| `tphost` | `0` | Host: when `1`, allows a connected joiner to run `nola debug tphosttome` in the console to teleport the host to their position. | `0` (default) = host refuses remote teleport requests from joiners. |
| `flightrec` | `0` | Opt-in binary flight recorder (memory-mapped ring under `%LOCALAPPDATA%\Stalker2\Saved\NOLA\nola_debug\`, Ctrl+F11 dump). | `0` (default) = off, zero disk/memory overhead. |
| `hotreload` | `0` | Opt-in developer DLL hot-reload stub (requires restart after setting in `flags.txt`). | `0` (default) = off. |

### Internal diagnostics (not player-facing)

These are `internal`-scope entries in `data/flags.tsv`, the table whose defaults are embedded in `main.dll`. They are hidden from `nola config list` (use `nola config list all` to see them) and exist for field debugging; they are listed here because they are the switches a bug report may ask for.

| Setting | Default | What it does |
|---|---|---|
| `nattalk` | `1` | Host marks ambient A-Life humans that expose a dialogue interaction (bit 20 of the NPC sync flags) so a client spawns a talkable `Nola_NpcTalkCopy` instead of a plain puppet. `0` = no talk marking, ambient humans stay non-interactive on clients. |
| `tgtpose` | `1` | Hit-proxy posing: `0` off, `1` mirror the puppet clip on the proxy's own AnimInstance, `2` legacy leader pose (an A/B switch only — the engine refuses physics state on a leader-posed mesh). |
| `tgtbones` | `1` | Logs proxy-puppet head, hand and thigh socket deltas every `10 s`. |
| `tgtchan` | `1` | Applies per-channel collision responses to hit-proxy meshes; `0` = the collision profile name is only resolved and logged, never applied. |
| `tgthbprof` | *(empty)* | Explicit fallback collision profile for a hit proxy when no live human NPC mesh can be read. |
| `gatherdlgr` | `1500` | Distance in cm a player may be from the host before a mission conversation waits for them (`gatherdlg`). |
| `gatherdlgo` | `10` | Seconds a mission conversation is held before a second press of the talk key starts it anyway. |
| `gathermax` | `30` | Seconds after which the wait for a missing player ends by itself and the next press starts the conversation. |
| `vendsvc` | `medic` | Comma-separated vendor kinds (`medic`, `technician`, `bartender`, `trader`) whose dialogue a joiner keeps. For every other vendor kind a joiner's dialogue jumps straight to the trade or upgrade window (`vendtrade`). The medic's free heal needs the dialogue answers to stay visible. |
| `cinehide` | `1` | During the host's own dialogue, joiners' characters are hidden (on the host, and on the other joiners' screens) and placed beside the host when the scene ends. `0` = they stay visible where they are. |
| `cinedlgoff` | `1.0` | Seconds the host's dialogue signal stays on after the dialogue widget or quest dialogue ends, so a brief gap between lines does not end the scene. |
| `cjrearm` | `4` | Seconds the host's scene signal must stay off before a new scene pulls joiners in again (`cjoin`). |
| `syncslew` | `900` | Largest time-of-day correction in game seconds applied in one step when a joiner's clock drifts from the host's; `0` = correct in a single jump. |
| `syncslewgap` | `3` | Seconds between time-of-day correction steps (`syncslew`). |
| `wxconfirm` | `5.5` | Seconds a smooth weather switch has to take effect before the weather is forced (minimum 2). |
| `doorang` | `8` | Degrees a door must turn away from its closed pose to count as open. |
| `doorfast` | `1` | Re-reads nearby closed doors between full door scans so an opening is sent sooner; closings still wait for the full scan. |
| `doorfr` | `1500` | Radius in cm for the fast door re-read (`doorfast`). |
| `doorfsec` | `0.1` | Seconds between fast door re-reads (`doorfast`). |
| `farhand` | `3` | Seconds the far body of a distant player stays up and moving after far mode ends, until the near puppet is placed; `0` hides it at once. |
| `avanimd` | `0` | When `1` (with `nsmooth` and `nsip` on), a remote player's animation state and facing follow the same delay as the interpolated position. |
| `pasprintany` | `1` | A sprint with no sprint clip for the weapon family uses the rifle sprint clip instead of the run clip. |
| `alifeclhold` | `0` | Joiners only: keeps native units within 95 m of the local player online. |
| `qsceneblind` | `90` | Longest, in seconds, an open host video scene whose player was never observed keeps joiners frozen and hidden; `0` uses `qscenecap`. |
| `thrfresh` | `1` | Seconds after a throw ended during which a receiving player who never saw its flight still plays the landing or explosion; `0` = off. |
| `thrnpc` | `5000` | Host only: grenades thrown by NPCs within this many cm of a joiner are shown to that joiner (flight and explosion effects only; damage is unchanged); `0` = off, NPC grenades stay invisible and silent on joiners. |
| `natphantom` | `1` | Summoned clones and psy phantoms are marked on the host and removed on joiners the moment they die or vanish; `0` treats them as ordinary mutants. |
| `nabil` 🔗 | `1` | Bit mask. When a mutant roars, or a psy-striking human such as Faust strikes, at a joiner's stand-in on the host, the host tells that joiner. `1` = the joiner applies the non-damage effects the ability's variants share (concussion, psy points, camera shake, slow-down) if they are in range and not downed or spawn-protected, and, for a psy strike or a roar that cannot see through walls, can be seen from the caster. `2` (or `3`) = also the damage effects (left out by default because the stand-in's damage already reaches the joiner through the damage relay). `0` = nothing is sent. Host setting. |
| `nateqhold` | `1` | The host keeps publishing an armed NPC's weapon slot through the short zero reading during idle animations; `0` publishes the raw slot. |
| `natfixlook` | `1` | The host also sends the look of fixed rows (vendors, unique NPCs), so a joiner's fallback copy of one is dressed correctly. |
| `natfdq` | `0` | When `1`, quest NPCs found dead that the host never saw alive are listed for joiners too. |
| `natgiveup` | `30` | Seconds before a joiner retries a copy it gave up on; `0` = never. |
| `pahitnd` | `1` | Host: a player's puppet flinches when an NPC hits that player. |
| `qhostpick` 🔗 | `1` | The host collects the scripted quest pickups listed in `s2u_qpick.tsv` itself; a joiner's take of them is not hidden, saved or shared. |
| `clsid` | `Nola_LootBody` | Class used when a client spawns its local loot body (`Nola_RemoteTarget` is the automatic fallback when that prototype is missing). |

Retired keys that old `flags.txt` files may still carry (`net`, `hostcoopsave`, `pupanimfix`, `qbkeypulse`, `qcondre`) are ignored and log `flags.deprecated key=<k> action=ignored` once per session. Any other key NOLA does not know (a typo, or a key retired earlier such as `ionly1`) is ignored too and logs `flags.unknown key=<k>` once per session, with the closest known key when there is one.

## If something goes wrong

- **Reset all settings:** Close the game and delete or rename `%LOCALAPPDATA%\Stalker2\Saved\NOLA\flags.txt`. Built-in defaults apply immediately and your saves are never touched.
- **Still stuck?** [Open an issue](https://github.com/Joaovitor404silva/NOLA-Stalker2-Coop/issues/new) and tell us which line you changed. Please see the [README](README.md) for what to include.

---

[← Back to the overview](README.md)
