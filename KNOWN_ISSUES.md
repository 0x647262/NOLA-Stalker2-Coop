# NOLA: Known issues

[← Back to the overview](README.md)

- **Game patch:** v1.6.x needs the STALKER 2 patch Update 2.1 (Steam build 26123434). On older game builds use v1.2.0; on newer builds the co-op entries may be missing until NOLA is updated.

- **Items a joiner picked up after the host's last save** come back as fresh items without their upgrades when the host reloads.
- **Weapon upgrades** carry over when items are put into a box or dropped (v1.1). A joiner's money and items are kept on rejoin (v1.3.0), but upgrades have not been verified after a join or reload.
- **NPC stance, cover, and animations:** calm/combat weapon-down facing, `cw >= 1` wounded/knockdown recovery, NPC floor snapping, and mutant montage rate/position sync fixes are implemented and offline-verified; edge-case animation stutter or transient cover transitions during live play can still occur on high jitter.
- **Compass:** nearby enemies get no direction marker on the compass (not fixed yet).
- **One huge hit** (for example a grenade at close range) can kill a joiner outright, without the downed state.
- **The host going silent** is not tested in game, so what a joiner sees then may not be right yet.
- **Running enemies and mutants:** on a joiner's PC the legs now follow the body more often, but fast running can still slide a little, and dogs less well than humans.
- **An extra body** of another player can sometimes be seen after a very long jump (a long teleport).
- **Messages:** the NOLA message box borrows the game's tutorial box, so a game tutorial hint can replace a NOLA message.
- **Quitting the game while Steam is running** used to crash the game on exit (no data is lost). A fix has been included since v1.0 but has not been confirmed in game yet.
- **Dead bodies:** a body that was already emptied before the host reloaded can become lootable again after the reload.
- **Cover:** enemies in cover show the cover animation in most checks, but can stand up briefly when changing cover or during high packet loss.
- **Dead enemies:** about 1 in 8 dead enemies lay upright on a joiner's screen in a test.
- **First mission:** the cave fire, a few journal lines and a sound from the host's story do not reach the joiner.
- **Graphics settings:** if a joiner's hair or object detail setting is lower than the host's, enemies look coarser on that PC. Set them the same.
- **Dropped items:** after a host reload, an item restored on the ground can be removed again by a later save and load.
- **Dropped items from a height:** an item that falls more than 15 m after it was dropped (for example off a tall building) is put back where it was dropped instead of staying where it landed (`idropfall`). Raise `idropfall` if you do this on purpose.
- **Enemies that are already firing** when a player goes down may keep firing for a moment. Not confirmed in game.
- **Late quest triggers:** a quest trigger that a joiner enters in an area the host has not loaded can fire up to 10 minutes late, when the host loads the area. It is dropped if the joiner moves more than 50 m away first.
- **Not yet checked live in v1.6.x:** host-only story quests, all calm/wounded NPC sync edge cases, the bar cutscene dialog, waiting for players before a mission dialogue, the medic heal for joiners, hiding joiners during the host's dialogues, quest pickups collected by the host, loot spawn points, the Home rescue for downed players, enemies ignoring downed players, the quest-conversation pull (`dlgpull`), bubble pops from the other player's shots, mutant voices for joiners, quest triggers that wait for the host to load the area, and copying normal saves into co-op (see the changelog).
- **Mutant abilities:** only roars and psy strikes that play an animation and are aimed at a joiner reach that joiner's PC (`nabil`). Abilities with no animation (a cat's sound tricks, auras, berserk, blink) and grabs (the Burer's weapon pull and throw) are not relayed yet, a psy strike's effect is applied when its animation starts, and the line-of-sight test is an approximate visibility trace between the two bodies. The Controller's psy strike is relayed only if the damage relay carries its damage effect; check a live `npc.dmg_host type= src=` line during a strike on the stand-in.
- **Looted containers after loading an older save:** NOLA keeps one list of looted containers for the whole campaign, so a container looted after that save stays empty.
- **Crate drops:** an item from a broken crate that the host took before a joiner arrived can still lie on the ground for that joiner.
- **Traders:** each player buys and sells with their own money against their own copy of the trader's stock.
- **No crouch-walk animation** on the partner: the game has none for other characters, so a crouched partner slides along with still legs.
- **Throwing the bolt** on the partner uses the rifle grenade-throw motion.
- **Grenade throw on the partner** has not been tested in a live session yet.
- **Movement smoothing over the Steam relay** is in, but the remaining delay there was not measured (testing used LAN).
- **Third-party mods with custom `.uasset` animations or interactables:** Mods that add brand-new weapon fire/reload `AnimSequence` assets or custom interactable Blueprint delegate names fall back to stock puppet animations because 4 NOLA tables are derived from cooked `.uasset` exports rather than `.cfg` files (see [Mod support](docs/MOD_SUPPORT.md#62-uasset-only-table-limits-4-tables)).
- **Four or five players and long play sessions** have not had proper testing yet.

If something breaks, please say what you were doing. Back up your saves before you try it.

---

[← Back to the overview](README.md)
