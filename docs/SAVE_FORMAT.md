# Save file format and player-field coverage

[← Back to the overview](../README.md) · [Sync architecture](SYNC_ARCHITECTURE.md) · [Developing](../DEVELOPING.md)

This page describes the part of a S.T.A.L.K.E.R. 2 save (`.sav`) that NOLA reads and writes, which player fields a joiner's record restores and which stay the host's, and how to add a field safely. The code is `src/s2m_savefile.{h,cpp}` (parser, patches, coverage table), `src/s2m_wsplice.cpp` (splice and fresh-mode patches), `src/s2m_strip.cpp` (world-package strip) and `tools/savediff.{py,cpp}` (comparison tool).

Scope: saves of game patch 2.1. The parser accepts raw versions `0xBB` (`kVersion`) and `0xBE` (`kVersionU21`, `g_acceptU21`) and rejects every other version with `ParseErrCode::BadVersion`; component `0x6b8` gains its array from `0xBC` (`kVersion6b8Arr`). Saves of older game builds were not tested against this parser.

Facts marked **(external)** were measured by the S.T.A.L.K.E.R. Save Editor project on their saves and are repeated here with credit (see [Credits](#credits)). Everything else was read from this repository's code and tests. Nothing here was checked against a save from a game build other than patch 2.1.

---

## 1. The container

| Layer | Layout | Source |
|---|---|---|
| File | `u32` raw size, then the compressed stream, then `u32` CRC-32 of every byte before it | `file_split` / `file_wrap`, `crc32` (reflected polynomial `0xEDB88320`) in `src/s2m_savefile.cpp` |
| Stream | Oodle blocks: quanta of up to `0x40000` bytes, each with a two-byte block header (`CC 06` and `8C 06` seen) | **(external)** |
| Raw | the decoded save: `raw size` bytes starting with the `u32` save version | `Names::parse`, `parse` |

- `file_split` refuses a file shorter than 12 bytes (`kMinSavBytes`) or whose trailing CRC differs. `file_wrap` writes the same framing back.
- NOLA does not parse the block headers. The whole stream goes to Oodle through `s2m_oodle::codec()` (in the game process) or through `tests/savefile/oodle_codec.h` (offline tools, which load an externally supplied `oo2core` DLL and call `OodleLZ_Compress` with compressor `8`).
- **(external)** The header bytes: the low nibble of the first byte is `0xC`, bit `0x80` restarts the decoder, bit `0x40` marks a stored block; the low 7 bits of the second byte are the decoder type (`6`), bit `0x80` a per-block checksum. A block without the restart bit depends on the dictionary of the block before it, so a decoder cannot start there. Real saves carry `0C 06` and `8C 06` headers between quanta, not only at the start.
- A rewritten save must keep the raw size field equal to the decoded length and recompute the CRC. `patch_pos`, `patch_quick` and `splice` work on the decoded raw; the caller encodes and wraps it.

---

## 2. The raw layout NOLA reads

### 2.1 Header and name tables

- Byte `0..3`: save version (see above). Byte `5..8`: offset of the name table (`kOffNameTable = 5`), which runs to the last byte of the raw (it is the save tail).
- The table is a list of **groups**. Each group is `u16` type count, then per type a `u16` name count and that many names (`u16` length, bytes). Group `0` holds FNames (`Rd::fname`), group `1` holds SIDs (`Rd::sid`, `Rd::sidName`).
- A name reference in the body is `u8 type` + `u16 index` (3 bytes). Names are save-local: the same SID has a different index in another save, so every cross-save operation goes through the name string (`Names::get` adds a missing name to the tail table).
- **(external)** The index in an item's compact key is an index into this save-local table, which in their samples begins with `GunAK74_ST`. Their notes found one compact key shared by two different handles in one pair of saves, so a key does not identify an object by itself.

### 2.2 Sections

Sections are found by a `u16`-length-prefixed name (`find_section`). The parser requires this order:

1. `struct FUnitModel`: the units; unit 0 must be `Player` (the unit section comes before the item section).
2. `struct FModelItem`: item count, then one slot per index (presence byte `0` or `1`, then the record).
3. `struct FModelItemContainer`: starts exactly where the item section ends. Container count, a pair list, then one slot per index.
4. `struct FModelGrenade`: starts exactly where the container section ends.

A violated adjacency raises `Unk` and the save is treated as unreadable (`parse_expected` returns the error and its `ParseErrCode`).

### 2.3 Handles

| Kind | Handle | Source |
|---|---|---|
| Item | `0x30000000 \| index` (`kItem`) | `kItem`, `kIdx = 0x07ffffff` |
| Container | `0x38000000 \| index` (`kCont`) | `kCont` |
| None | `0xffffffff` (`kNone`) | `kNone` |

**(external)** Handle behaviour in their pairs of saves of one session: the game fills gaps and reuses freed handles instead of growing the range (the highest handle was identical in both saves); a bought item took a recycled handle of a destroyed object, a looted one a free handle below the maximum, and an item moved to the player kept its record and changed owner and grid cell. A container's owned-handle list keeps emptied slots as `FF FF FF FF`.

### 2.4 What `s2m_savefile` reads

| Block | Fields read | Where |
|---|---|---|
| Item record | sid, grid size (`gx`, `gy`), owner handle, stack count, weight word, flags `b40`/`b41`/`b60`, data type, then the typed data below | `item()` |
| Item data type `0` (weapon) | handle ref, optional weapon state (cartridge, rounds in the chamber, loaded ammo sid, magazine count), attachment sids, upgrade sid lists `A` and `B` | `data_weapon`, `weapon_state` |
| Item data type `1` (worn gear with a condition) | handle ref, condition word (`ItemView::cond`, the bits of a float), two sid lists (`set48`, `set98`), one sid | `data_type1` |
| Item data types `2`..`12` | parsed for layout only (`data_type2`, `poly`, a handle ref); an unknown type or polymorphic subtype raises `Unk` | `item_data` |
| Container | money, owned-handle list (`arr110`), grid cells (handle, `x`, `y`), grid size `gw`/`gh` | `container()` |
| Player unit head | position (three floats at `Unit::atPos`), eight vitals words (`Unit::u148`, at `atU148`), unit sid; the rest of the head is skipped by layout | `unit_head()` |
| Component `0x668` | effects, parsed for layout only | `comp668` |
| Component `0x678` (equipment) | four hand refs (`Unit::hand`), the inventory container ref (`Unit::inv`), 17 worn slots as (`u8` slot kind, `u32` handle) | `comp678` |
| Component `0x6a8` (quickslots) | a `u32`, four sid refs, a `u8`; the sids are in sid type `0` | `comps`, `quick_read` |
| Components `0x660`, `0x670`, `0x680`..`0x6c8` | a presence byte each; the present ones are parsed for layout only | `comps()` |
| Unit tail | flags and counters, parsed for layout only | `tail()` |

**(external)** The condition of worn armor is a float `0x27` bytes into its object record, with the handle repeated at `+0x23` (checked there on four independent armor records in one corpus and on one equipped exoskeleton; they say this confirms the field shape, not that every armor, weapon or game version shares it). `data_type1` in this repository reads a handle ref followed by the condition word, which has the same shape; the absolute offset was not re-measured here.

**(external)** The layout of game 1.0.x saves differs from the current one: the container id comes before the sub-container list, grid cells are 6 bytes (`x`, `y` as `u8`) instead of 8, object records use a 2-byte name index instead of a 3-byte type key (every later field three bytes earlier), and the names form one table of about 35 000 entries instead of several. Their 15 saves of December 2024 were read-only for that reason. `s2m_savefile` has no reader for that layout; whether a 1.0.x save carries a raw version this parser rejects was not checked.

### 2.5 What NOLA does with it

| Operation | Function | Effect |
|---|---|---|
| Parse | `parse`, `parse_expected`, `character` | Builds `Parsed` and the player's `Char` (position, vitals, money, worn slots, quickslots, owned items). |
| Quickslot read | `read_quick` | The four quickslot sids of the player unit; false if the save does not parse or has no `0x6a8` component of the expected size. |
| Position patch | `patch_pos` | Writes the three floats at `Unit::atPos`. Used for the join spawn (`overridePos`, see [Sync architecture §6](SYNC_ARCHITECTURE.md#6-join-time-spawn-placement-lshold-override_pos--v2-splice-overridepos)). |
| Quickslot patch | `patch_quick` | Writes the 12 sid bytes in place and appends names the save lacks to the tail name table, then re-parses and reads the slots back. On any failure it restores the bytes and returns a reason in `why`. `why` is `unchanged` or `patched` on success. |
| Splice | `splice` | Puts a donor character into a host world (joiner keeps own gear); `same_char`, `same_char_spliced` verify the result. |
| Strip | `s2m_strip::strip` | Removes co-op puppet data and synthetic markers from the host's save before it is used as a world package (see [Sync architecture §5.7](SYNC_ARCHITECTURE.md#57-host--companion-compass-marker-cleanup-srcs2m_pcompasscpp-srcs2m_stripcpp)). |

`patch_quick` runs in `s2m_wsplice::run_raw` for the host-player load (`fresh`) right after `patch_pos`, when the client holds a quickslot record (`s2m_vault::own_quick_for_load`). A spliced load (`fresh=false`) keeps the donor's own quickslots and needs no patch. The result is logged as `lshold.quick act=patched|none|fail why=... slots=a,b,c,d` immediately before `lshold.apply`: `act=none why=unchanged` (already equal), `no_record` (nothing to write), `splice_donor` (spliced load) or `act=fail why=<reason>` (the save is left as it was).

---

## 3. Player-field coverage

After a joiner loads the host's world (`lshold.apply mode=host_player`), the player block of the loaded save is the host's. NOLA then restores only the fields of `meta::EnvPlayer` (`src/s2m_vault_meta.h`) from the joiner's record. `s2m_savefile::coverage()` lists every field the parser reads as **carried** (a record field restores it) or **host** (left to whatever the host's save holds), each with a reason. The `savefile_unit` suite (`tests/savefile/test_savefile_qi.cpp`, `coverage_tests`) fails when:

- a row has no members or no reason, a carried row names something that is not a `meta::EnvPlayer` member, or a host row names a carrier;
- the rows for `Char` or for the data members of `Unit` differ from the members of those structs (adding a member to `Char` also fails the build through structured bindings);
- a member has two rows.

| Type | Members | Owner | Record field(s) | Reason |
|---|---|---|---|---|
| `Char` | `pos` | carried | `x`, `y`, `z` | Spawn position, written into the loaded save or set after spawn. |
| `Char` | `u148` | carried | `hp`, `bleeding`, `radiation`, `hunger`, `sleepiness`, `thirst` | Vitals; restored through the game's setters, the save's eight-word block is not patched. The block has eight words for six vitals; which words carry which vital is not documented here. |
| `Char` | `inv` | host | | Id of the player's inventory container: the host save's own is reused. |
| `Char` | `money` | carried | `money` | Container money, restored from the record. |
| `Char` | `hand` | carried | `active_hand_slot` | `hand[0]` is the worn slot held in the hand. |
| `Char` | `slots` | carried | `worn` | Worn equipment slots: slot kind plus item. |
| `Char` | `slotSids` | carried | `worn` | Sorted view of `slots`. |
| `Char` | `quick` | carried | `quick` | Four quickslot sids (patched into the save before load, see §2.5). |
| `Char` | `gw`, `gh` | host | | Backpack grid size: the record keeps no grid. |
| `Char` | `nArr` | carried | `pack` | Length of the container item list; follows the restored pack. |
| `Char` | `ids` | carried | `pack`, `worn` | Ids of every item the character holds. |
| `Char` | `items` | carried | `pack`, `worn` | Item bodies are rebuilt from the count and `enc_sid`. |
| `Unit` | `sidT`, `sidI` | host | | Unit class sid, always `Player`. |
| `Unit` | `u148` | carried | the six vitals | Mirrors `Char.u148`. |
| `Unit` | `hand` | host | | Only `hand[0]` (`Char.hand`) reaches the record; `hand[1..3]` stay the host's. |
| `Unit` | `inv` | host | | Mirrors `Char.inv`. |
| `Unit` | `slotK`, `slotV` | carried | `worn` | Mirrors `Char.slots`. |
| `Cont` | `money` | carried | `money` | Mirrors `Char.money`. |
| `Cont` | `sidT`, `sidI` | host | | Container class sid. |
| `Cont` | `arr110` | carried | `pack` | Item list of the player's container. |
| `Cont` | `grid` | host | | Item cell positions: the record keeps none, the game places restored items. |
| `Cont` | `gw`, `gh` | host | | Mirrors `Char.gw` and `Char.gh`. |
| Region | `unit_head` | host | | Unit header words, handles and tables around position and vitals: layout known, meaning not decoded. |
| Region | `stats_2c8` | host | | 23-word player stats block, not decoded. |
| Region | `comp668` | host | | Effects and effect stats: spliced saves take the donor's, host-player keeps the host's. |
| Region | `comp678_head` | host | | Equipment component words before the hand refs. |
| Region | `comp6a8_head` | host | | The word before the quickslots and the byte after them. |
| Region | `comp670`, `comp690` | host | | Unit components parsed for layout only. |
| Region | `comp6b0`, `comp6b8`, `comp6c0`, `comp6c8`, `tail` | host | | Unit components after the quickslots plus the unit tail flags and counters, not decoded. |

Record fields that are not parser fields (`taken_mine`, `qshare_mine`, `player_mod_blobs`, `player_mod_kv`, `seq`, `ckey`) belong to other modules and are not listed here. A player field that is in neither list (a field the parser does not read) comes from the host's save like the "host" rows.

---

## 4. Comparing saves: `tools/savediff.py`

```powershell
uv run --no-project python tools/savediff.py [--oodle <oo2core.dll>] A.sav B.sav
uv run --no-project python tools/savediff.py [--oodle <oo2core.dll>] --joiner JOINER.sav HOST.sav
```

- A file is a `.sav` container or an already decoded raw. Containers need the Oodle DLL: `--oodle`, the `NOLA_OODLE_DLL` environment variable, or `.tools\repak\bin\oo2core_9_win64.dll`. Steam's game exe embeds Oodle statically and ships no standalone DLL, so supply one.
- The first run compiles `tools/savediff.cpp` into `tests\.build\savediff` with the MSVC build tools (the same parser as the DLL).
- The two-file form prints the version, sizes, name-table totals, the sections present, the player fields (`Char`), an item multiset difference, and byte regions of the unit block (head, position, vitals, the components, the tail), so an unexplained byte change shows up even where no field is decoded.
- `--joiner JOINER HOST` prints one line per coverage row with the joiner's value, the host's value and `RECORD` (the joiner's record restores it) or `HOST` (the host's value stands), then a summary of what a joiner would take from the host.

---

## 5. Real-save test suite: `savefile_corpus`

`tests/savefile/test_savefile_corpus.cpp` runs on every `.sav` in one folder and needs real saves, which are not in the repository:

| Variable | Meaning |
|---|---|
| `NOLA_SAVE_CORPUS` | A folder of `.sav` files kept outside the repo (host, joiner or single-player saves of patch 2.1). |
| `NOLA_OODLE_DLL` | Path to an externally supplied `oo2core` DLL. |

```powershell
uv run --no-project python -I tests\run_tests.py --only savefile_corpus
```

Per world save the suite runs: parse, `read_quick`, a self-splice, strip (idempotent, character kept), a `patch_quick` round trip through an Oodle encode and decode, and adjacent-pair splices in both modes (`fresh=false` and `fresh=true` with the donor's quickslots). Files that are not world saves (settings, the campaign index, unknown versions) are listed and skipped; with no usable save the test exits `77` and the runner shows SKIP. With the variables unset the suite is skipped.

The other real-save suites (`savefile_be`, `wsplice_be`, `strip_be`) use fixed names under `%NOLA_OFFLINE_DIR%\testsave\`; see `tests/README.md`.

`savefile_unit` needs no saves: it carries the synthetic checks, the quickslot patch tests and the coverage table test.

---

## 6. Adding a field: the controlled-pair method

Never infer a field from one save. Every new field (a vital, a quickslot-like block, an item property) goes through the same steps:

1. **Pair.** Save A in a known state (manual save, note the file's SHA-256). Change exactly one thing in game and save B into a new slot. Do not touch anything else between the two saves (no pickups, no quest steps, no upgrades).
2. **Diff.** `tools/savediff.py A.sav B.sav`. Only the field you changed, its handle or name-table entries, and the unavoidable container metadata may differ. Classify every other difference before going on; do not ignore any.
3. **Parse.** Add the field to the parser (`Char` and the unit or item structure) so `savediff` prints it; keep the layout checks (`parse_expected` must fail loudly on a shape it does not know).
4. **Write into a copy.** Write the field into a copy of A, never into a live slot, and verify the same way `patch_quick` does: re-parse the written raw, confirm the structure offsets did not move, read the field back, and undo on any mismatch.
5. **Load, save, read back.** Load the copy in game, confirm the game accepts it, save again as C, then read the field from C with `savediff.py`. The value and the handles must survive the game's own re-save. Until this step passes the writer is unconfirmed.
6. **Record.** Only then add a record field: an optional TLV tag in `src/s2m_vault_meta.h` (older builds skip unknown tags), the capture and the restore, and a coverage row (the test fails without one). Extend the corpus suite if the field can break the splice or the strip.

Use the same method to settle an open item above, for example which words of the eight-word vitals block carry which vital.

---

## Credits

The container framing, the block header bits, the item handle behaviour, the armor condition anchor and the 1.0.x layout differences are measurements by the [S.T.A.L.K.E.R. Save Editor](https://github.com/Dmitriy-DE/S.T.A.L.K.E.R.-Save-Editor) project (Dmitriy-DE, GPLv3), published in its `docs/knowledge/S2_FORMAT.md` and `docs/knowledge/RESEARCH.md`, measured on their saves. This page repeats their measurements, not their code. The save-load guide for mods that the sync layer relies on is GSC's [Save_Load_system_for_mods.pdf](https://cdn.stalker2.com/guides/Save_Load_system_for_mods.pdf) (see [Mod support §5](MOD_SUPPORT.md#5-zonekit-umodworldsubsystem-mod_metatsv--built-in-survival-vitals)).

---

[← Back to the overview](../README.md) · [Sync architecture](SYNC_ARCHITECTURE.md) · [Developing](../DEVELOPING.md)
