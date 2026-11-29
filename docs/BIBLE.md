# RS64AP Build Bible

The single reference for building the Archipelago randomizer for
[Star Wars: Rogue Squadron 64 Recompiled](https://github.com/MikeSemicolonD/RogueSquadron64Recomp).
It covers the design, the two halves of the build (the apworld and the in-game client mod), the data
both halves share, the order to build it in, and what still has to be proven.

Status markers used throughout:

- **[DECIDED]** agreed design, build it this way.
- **[PROPOSED]** a default picked to keep moving; change it freely.
- **[SPIKE Sn]** depends on a fact about the game nobody has checked yet; see [Spikes](#11-spikes).

**Build status (2026-11-28, v1.0.0).** Everything in this document is built and confirmed in play on Windows:
passes, ships (N-1 included), completions, medals, upgrade pickups, objectives, bonus missions, every item and
DeathLink. The Linux client builds and passes the automated tests but hasn't been run with the Linux recomp. The
decision log (section 16) records what play confirmed.

Facts about the game cite the recomp repo's docs and sources by path (snapshot: commit `222947ee`,
2026-11-26, host API v12). Addresses are KSEG0 (`0x80......`).

---

## Contents

1. [Overview](#1-overview)
2. [Game facts the design rests on](#2-game-facts-the-design-rests-on)
3. [Items](#3-items)
4. [Locations](#4-locations)
5. [Goal, start and options](#5-goal-start-and-options)
6. [Logic](#6-logic)
7. [The apworld](#7-the-apworld)
8. [The client mod](#8-the-client-mod)
9. [Shared data and IDs](#9-shared-data-and-ids)
10. [Repository layout and build](#10-repository-layout-and-build)
11. [Spikes](#11-spikes)
12. [Milestones](#12-milestones)
13. [Testing](#13-testing)
14. [Out of scope](#14-out-of-scope)
15. [Open decisions](#15-open-decisions)
16. [Decision log](#16-decision-log)

---

## 1. Overview

**What the player experiences.** They make a new pilot, connect to the Archipelago server, and land
on SELECT LEVEL with one or two missions open and a ship that can fly them. Finishing missions,
earning medals and grabbing upgrade pickups sends checks out into the multiworld. Mission passes,
ships and upgrades arrive from it. They win by finishing The Battle of Calamari or a set number of
missions.

**What gets built.**

| Part | Language | Job |
| --- | --- | --- |
| `apworld/rs64` | Python | Generates seeds: items, locations, regions, rules, options, slot data |
| `client/` (native mod) | C++ | Runs inside the recomp: talks to the AP server, enforces what the player owns, detects checks |
| `data/` | JSON | One table of missions, craft, upgrades and IDs that both halves are generated from |

**Core principle: Archipelago owns progress, the game owns performance.** Everything the vanilla
game would *unlock* (missions, bonus levels, craft, upgrades) is derived from items received and
written over the game's own values. Everything the player *achieves* (completions, medals,
pickups, objectives) is read from the game and sent as checks. The client never tries to catch
every vanilla unlock path (medals, passcodes, debrief rewards); it overwrites the result. See
[8.4 Enforcement](#84-enforcement-derive-dont-intercept).

---

## 2. Game facts the design rests on

### 2.1 Missions (level ids)

Ids from `src/main/discord_presence.cpp`. Ships from play (2026-11-27): the default ship is the one the first flight
uses; replay ships are the ones vanilla adds after a completion. The probe's craft masks (2026-11-28) confirm every
default ship and Hoth as Snowspeeder only. Objective counts are in `data/rs64ap.json`.

| Id | Mission | Kind | Default ship | Replay ships | Upgrade pickup |
| ---: | --- | --- | --- | --- | --- |
| 0 | Ambush at Mos Eisley | campaign | X-wing | A, V, Falcon, TIE, N-1 | |
| 1 | Rendezvous on Barkhesh | campaign | X-wing | A, V, Falcon, TIE, N-1 | |
| 2 | The Search for the Nonnah | campaign | A-wing | X, V, Falcon, TIE, N-1 | yes |
| 3 | Defection at Corellia | campaign | Snowspeeder | none | yes |
| 4 | Liberation of Gerrard V | campaign | X-wing | A, V, Falcon, TIE, N-1 | |
| 5 | The Jade Moon | campaign | X-wing | A, V, Falcon, TIE, N-1 | yes |
| 6 | Imperial Construction Yards | campaign | Snowspeeder | none | |
| 7 | Assault on Kile II | campaign | Y-wing | Falcon, TIE, N-1 | yes |
| 8 | Rescue on Kessel | campaign | X-wing | Y-wing | |
| 9 | Prisons of Kessel | campaign | X-wing | A, V, Falcon, TIE, N-1 | yes |
| 10 | Battle Above Taloraan | campaign | A-wing | X, Falcon, TIE, N-1 | yes |
| 11 | Escape from Fest | campaign | Snowspeeder | none | yes |
| 12 | Blockade on Chandrila | campaign | X-wing | A, V, Falcon, TIE, N-1 | yes |
| 13 | Raid on Sullust | campaign | Y-wing | Falcon, TIE, N-1 | yes |
| 14 | Moff Seerdon's Revenge | campaign | X-wing | A, V, Falcon, TIE, N-1 | yes |
| 15 | The Battle of Calamari | campaign (final) | V-wing | X, A, Falcon, TIE, N-1 | |
| 16 | Beggar's Canyon | bonus | T-16 Skyhopper | none | |
| 17 | The Death Star Trench Run | bonus | X-wing | none | |
| 18 | The Battle of Hoth | bonus | Snowspeeder | none | |
| 20 | CHICKEN (AT-ST passcode level) | not in AP | | | |

The pickup column comes from the recordings README, which lists 10 levels whose run collects or
passes its level's upgrade. There are only 8 upgrade bits, so some levels must share an upgrade
type, or a pickup gives something other than an upgrade bit. **[SPIKE S4]**

### 2.2 Craft

`enum PlayerCraft` (`docs/reference/data-structures.md`, `gGameSettings+0x01`):

| Id | Craft | Hangar mask bit |
| ---: | --- | --- |
| 0 | X-wing | `0x001` |
| 1 | Y-wing | `0x002` |
| 2 | A-wing | `0x004` |
| 3 | V-wing | `0x008` |
| 4 | Snowspeeder | `0x010` |
| 5 | Millennium Falcon | `0x020` |
| 6 | TIE Interceptor | `0x040` |
| 7 | T-16 Skyhopper | `0x080` |
| 8 | Naboo N-1 Starfighter | `0x100` |

- `getAvailablePlayerCraftFlagsConsiderUnlocks(level)` is the hangar's mask;
  `getAvailablePlayerCraftFlagsIgnoreUnlocks(level)` is the icon list on SELECT LEVEL. Bits above
  `0x7F` come only from the level's default craft (`1 << table[level]`, table at `0x8009EC50`)
  (`mods/any-craft/src/any_craft.c`).
- Both functions carry a base `[[patches.hook]]` (mod-level craft rules, `rogue_squadron.toml`),
  so a `.nrm` `RECOMP_PATCH` of them is refused (`docs/guides/modding.md`, "Functions the game
  already patches"). The `any-craft` mod does this and is not shipped in `mods/platforms.json`.
  The client therefore gates craft at the hangar's own RAM mask instead (see 8.4).
- The hangar accepts A/Start only when the craft's bit is in the allowed mask at `0x800CD6D8`; a
  refused press plays the deny sound (`mods/multiplayer-native/src/session/ghost_lobby.cpp`, line
  ~1750). Bay → craft table `0x800CC3F8`, current bay `0x800CD6E4`.
- Naboo N-1: no flag bit. It is unlocked by a key, the CRC `0x050FE09C`, in
  `gGameSettings+0x28` and save body `+0xAC`; the hangar and model loader decrypt the ship with it.
- Falcon / TIE Interceptor: cheat bits `0x4` (FARMBOY) / `0x8` (TIEDUP) in `gActiveCheatFlags`
  (`0x80130B58`), or medal unlocks in the unlock word. Which missions offer them once unlocked is
  **[SPIKE S1]**.

### 2.3 Upgrades

Pilot unlock word (`account_data+0x0C`) and in-mission settings word `0x80130B4C`
(`gGameSettings+0x0C`), upgrade mask `0x0001FE00` (`tools/web/save-editor/save_editor.js`,
`mods/multiplayer-native/src/net/net_core.h`):

| Bit | Upgrade |
| --- | --- |
| `0x00200` | Advanced Lasers |
| `0x00400` | Advanced Concussion Missiles |
| `0x00800` | Seeker Concussion Missiles |
| `0x01000` | Advanced Proton Torpedoes |
| `0x02000` | Seeker Proton Torpedoes |
| `0x04000` | Seeker Cluster Missiles |
| `0x08000` | Advanced Bombs |
| `0x10000` | Advanced Shields |

- A pickup ORs its bit into `0x80130B4C` (`npcPowerUpUpdate` `0x800EBDB0`–`0x800EBE4C`). The game
  saves the bits to the pilot when the mission succeeds and reverts them otherwise
  (`docs/guides/multiplayer.md`).
- `unlockMissleUpgradeOnLevelCompletion` exists: at least one upgrade is granted on finishing a
  mission, not picked up. **[SPIKE S5]**

### 2.4 Mission state, objectives, medals, save

From `docs/reference/data-structures.md`:

- `gGameSettings` `0x80130B40` (0x30): `+0x00` current level, `+0x01` craft, `+0x0C` unlock /
  config word, `+0x18` cheat flags, `+0x28` Naboo key.
- `gMissionState` `0x80130B10` (0x28): `+0x00` numLives (default 3), `+0x02`/`+0x03` secondary
  weapon count / max, `+0x05` completedObjectiveFlags, `+0x06` hiddenObjectiveFlags, `+0x07`
  numMissionObjectives.
- `account_data` (0x14 per pilot, base `0x8013A5D4`): `+0x05` current_level (SELECT LEVEL lists
  campaign levels up to `min(this, 15)`), `+0x06` level_medals (2 bits × 19 levels: none / bronze /
  silver / gold), `+0x0C` unlock word.
- Save: 256-byte EEPROM image, two checksummed copies. The repo's save editor in
  `tools/web/save-editor` understands it.
- Cheat bits that bypass logic: `0x1` GAMEFLO! (all missions), `0x4` FARMBOY (Falcon), `0x8`
  TIEDUP (TIE), `0x10` HALIFAX? → `!YNGWIE!` (Naboo), `0x8000000` WOISTHAN (Trench Run),
  `0x10000000` DEADDACK (Hoth), `0x2000000` CHICKEN (AT-ST level).

### 2.5 Front-end facts

From `ghost_lobby.cpp` and `docs/engine/modding-host-api.md`:

- Mission select: cursor `0x800CDAC1`, screen state `0x800CDAC4`, **unlocked mask `0x800CDAD0`**,
  result `0x800CDACC`. `RS64_HOOK_MISSION_SELECT_INIT` fires before its init call with `a2` =
  highest level shown and `a3` = start level. `RS64_HOOK_MISSION_CONFIRMED` gives `s0` = the
  confirmed level.
- Pad: the pressed-buttons word `0x8013A960 + 4*port` can be edited in `RS64_HOOK_MENU_INPUT` /
  `RS64_HOOK_MISSION_SELECT_TICK` / `RS64_HOOK_CRAFT_SELECT_TICK`.
- Game state ids (`state_id()`): `menu.main`, `menu.select_game`, `menu.level_select`, `mission`,
  and others. `in_cutscene()` is non-zero during cinematics.

---

## 3. Items

### 3.1 Pool **[DECIDED]**

| Group | Count | Classification | Notes |
| --- | ---: | --- | --- |
| Mission passes | 19 | progression | One per mission, bonus missions included |
| Ships | 9 | progression | X-wing, Y-wing, A-wing, V-wing, Snowspeeder, Falcon, TIE Interceptor, T-16, Naboo N-1 |
| Upgrades | 8 | useful | One per upgrade bit, not progressive |
| Self-Replenishing Secondary Ammo Upgrade | 1 | useful | +1 secondary every 15 s of mission time, up to the craft's max |
| Medal Leniency | 19 | filler | One per mission: that mission's medal requirements a third easier. Placed first when filler slots are filled, as many as fit |
| Filler | rest | filler | Only applied during an active mission |
| Traps | 0 | | None |

Starting missions and starting ships come out of the pool as precollected items.

### 3.2 Names

- Passes: `<Mission name> Pass`, e.g. `Ambush at Mos Eisley Pass`, `The Battle of Hoth Pass`.
- Ships: `X-wing`, `Y-wing`, `A-wing`, `V-wing`, `Snowspeeder`, `Millennium Falcon`,
  `TIE Interceptor`, `T-16 Skyhopper`, `Naboo N-1 Starfighter`.
- Upgrades: the names in [2.3](#23-upgrades).
- Item groups: `Mission Passes`, `Campaign Passes`, `Bonus Passes`, `Ships`, `Upgrades`.

### 3.3 Filler **[DECIDED]**

Received filler waits in a persistent queue and is applied only when the player is in an active
mission: state `mission`, after `RS64_HOOK_MISSION_READY`, not `in_cutscene()`, not paused. One
item per second so each gets its own message.

| Item | Effect | Weight |
| --- | --- | ---: |
| Extra Life | `numLives += 1` (cap 9) | 3 |
| Secondary Refill | secondary count = max (`gMissionState+0x02` = `+0x03`) | 2 |
| Hull Repair | restore the player craft's health | 1 |
| Temporary Invincibility | 15 s of no damage to player 1, by zeroing damage in `RS64_HOOK_PLAYER_DAMAGE`; a received DeathLink still kills | 2 |

**Medal Leniency [DECIDED].** Owned for a mission, the debrief after it reads an eased copy of the medal table
(pointer `0x800D03DC`, `0x24` bytes per level: three `0xC` records of f32 minutes, then u16 kills, accuracy,
friendlies, bonuses). The time limit is ×1.5; kills, accuracy and friendlies are ×⅔ (rounded down); bonuses are
unchanged. The client copies the whole table, eases that level, points the game at the copy on the first front-end
frame after the mission, and restores it at the next mission select or mission. The recomp's mod levels swap the
same pointer at `postLevelStatScreen`. Whether that first front-end frame comes before the debrief scores the
mission still needs an in-game check (the `[rs64ap] probe leniency` log line).

Whether lives carry between missions changes how Extra Life feels **[SPIKE S8]**. Hull Repair needs
the craft health field **[SPIKE S8]**; drop it if that takes too long.

---

## 4. Locations

### 4.1 Sets

| Set | Per mission | Total | Default | Option |
| --- | --- | ---: | --- | --- |
| Mission complete | 1 | 19 | always | none |
| Medals | 3, always (cumulative) | 57 | all three tiers | `medal_checks` (bronze / silver / gold, default silver) sets the best tier that can hold useful items; tiers above it are excluded locations, filler only **[DECIDED]** |
| Upgrade pickups | 0–1 | 10 | on | `upgrade_pickups` (encouraged) **[DECIDED]** |
| Objectives | 1–4 per mission | 49 | off | `objective_checks` **[DECIDED]**; objective n = flag bit n-1, counts in `data/rs64ap.json` |

- **Medals are cumulative.** At `silver`, earning gold sends bronze and silver; earning silver
  sends bronze and silver. A later, better run sends the missing tiers. This assumes
  `level_medals` keeps the best medal ever earned **[SPIKE S7]**; if it keeps the latest, the client
  tracks the best itself.
- **Bonus missions** have medals too (`level_medals` covers 19 levels).

### 4.2 Names

`<Mission name> - Complete`, `- Bronze Medal`, `- Silver Medal`, `- Gold Medal`,
`- Upgrade Pickup`, `- Objective <n>`.

### 4.3 Item / location budget

Worst case for items: one starting mission and one starting ship:
18 passes + 8 ships + 8 upgrades + Self-Replenishing Secondary Ammo Upgrade = **35** non-filler items.

| Settings | Locations | Spare for filler |
| --- | ---: | ---: |
| No pickups | 76 | 41 |
| With pickups (default) | 86 | 51 |

Every setting has 57 medal checks; `medal_checks` only changes how many of them are excluded (filler only):
38 at bronze, 19 at silver, none at gold.

The minimum always fits, which is why `medal_checks` has no off. Each extra starting mission takes
one pass, and sometimes one ship, out of the pool. The apworld still asserts
`locations >= items` in `create_items` and fills the gap with filler.

---

## 5. Goal, start and options

### 5.1 Goal **[DECIDED]**

- `goal: calamari` (default): complete The Battle of Calamari.
- `goal: missions`: complete `missions_required` missions (1–19, default 10), any mix of campaign
  and bonus.

Completion is reported with `StatusUpdate(CLIENT_GOAL)` when the goal's condition becomes true,
checked by the client against its own sent-location set.

### 5.2 Start **[DECIDED]**

- `starting_missions` passes are precollected, drawn from `starting_mission_pool`.
- For each starting mission, if no ship owned so far can fly it, one ship from its allowed set is
  precollected (random). Two starting missions can therefore share one starting ship.
- With `goal: calamari`, Calamari is never a starting mission.
- The starting ship is the mission's default ship (`default_only`), or any ship it allows (`any_listed`).

### 5.3 Options

| Option | Values | Default | Status |
| --- | --- | --- | --- |
| `goal` | `calamari`, `missions` | `calamari` | DECIDED |
| `missions_required` | 1–19 | 10 | DECIDED |
| `starting_missions` | 1–3 | 2 | DECIDED |
| `starting_mission_pool` | `campaign`, `any` | `campaign` | DECIDED |
| `medal_checks` | `bronze`, `silver`, `gold` | `silver` | DECIDED |
| `upgrade_pickups` | on / off | on | DECIDED |
| `objective_checks` | on / off | off | DECIDED |
| `upgrades_for_gold` | 0–8 | 4 | DECIDED |
| `ship_logic` | `default_only`, `any_listed` | `default_only` | DECIDED |
| `death_link` | on / off | off | DECIDED, works in play |
| `death_link_trigger` | `every_life`, `game_over` | `every_life` | DECIDED |

Standard AP options (`start_inventory`, `local_items`, `exclude_locations`, ...) come from
`PerGameCommonOptions`.

---

## 6. Logic

### 6.1 Regions

```
Menu ──► Hangar ──► <Mission 0> … <Mission 18>
```

- `Menu` → `Hangar`: free.
- `Hangar` → `<Mission N>`: `Has(<N> Pass) & HasAny(*ships[N])`, where `ships[N]` depends on `ship_logic`
  **[DECIDED]**:
  - `default_only` (default): the default ship only. Guaranteed by vanilla.
  - `any_listed`: the default ship plus the replay ships. Only safe once the game is confirmed to offer replay ships
    on a mission's first visit **[SPIKE S3]**.
- Ships that open no mission under the chosen `ship_logic` are classified useful, not progression. Under
  `default_only` those are the Falcon, the TIE Interceptor and the N-1.
- With one starting mission, one of its checks is guaranteed (`local_early_items`) to hold a pass for another
  mission the starting ship can fly, so tight solo settings still generate.
- All of a mission's locations live in its region.


### 6.2 Location rules

| Location | Extra rule beyond region access |
| --- | --- |
| Complete | none |
| Bronze | none |
| Silver | none **[DECIDED]** |
| Gold | `HasFromList(*UPGRADES, count=upgrades_for_gold)` **[DECIDED]** |
| Upgrade Pickup | none |
| Objective n | none |

Bronze counts as reachable together with the mission. It isn't automatic, but it's close.

### 6.3 Goal rule

Events are separate locations (no ID) in the mission's region, with the same rule as its
`- Complete` location:

- `calamari`: event location `The Battle of Calamari - Victory` holds the locked event `Victory`;
  completion condition `Has("Victory")`.
- `missions`: each mission gets an event location `<Mission> - Cleared` holding a locked
  `Mission Cleared` event; completion condition `Has("Mission Cleared", count=missions_required)`.

### 6.4 Writing rules

Use the core rule builder (`rule_builder`: `Has`, `HasAny`, `HasAll`, `HasFromList`, combined
with `&` / `|`, assigned with `self.set_rule`), not lambdas. It caches, serializes and explains
itself to players (`docs/rule builder.md` in Archipelago).

---

## 7. The apworld

### 7.1 Layout

```
apworld/rs64/
  archipelago.json      {"game": "Star Wars Rogue Squadron", "minimum_ap_version": "0.6.8", "world_version": "1.0.0", "authors": [...]}
  __init__.py           RS64World
  items.py              item table, groups, filler weights
  locations.py          location table
  options.py            option classes + RS64Options dataclass
  regions.py            create_regions
  rules.py              rule-builder rules
  data.py               generated from data/rs64ap.json — do not edit
  docs/en_Star Wars Rogue Squadron.md
  docs/setup_en.md
  test/
```

- `minimum_ap_version`: `0.6.8`, the latest stable release in November 2026 and the first with everything used
  here (the rule builder). The spec says most worlds only need the minimum.
- Game name: `Star Wars Rogue Squadron` **[DECIDED]**, with no colon: AP names the game-info doc
  `en_<game>.md`, and a colon is not allowed in Windows file names. It must match the client's `Connect` packet
  exactly and can't change after release.
- A packaged `.apworld` also needs `version` / `compatible_version` (7) in its manifest; `tools/package.py`
  adds them.

### 7.2 World class

| Method | Does |
| --- | --- |
| `generate_early` | Validate options. Pick starting missions and ships. `push_precollected` them. |
| `create_regions` | Menu, Hangar, 19 mission regions; add locations per enabled set; add event locations. |
| `create_items` | Build the pool minus precollected; pad with filler from `get_filler_item_name`. |
| `set_rules` | Entrance and location rules from section 6; set the completion condition. |
| `fill_slot_data` | See 7.3. |
| `get_filler_item_name` | Weighted pick from the filler table. |

### 7.3 Slot data

```json
{
  "world_version": "1.0.0",
  "goal": 0,
  "missions_required": 10,
  "medal_checks": 1,
  "upgrade_pickups": 1,
  "objective_checks": 0,
  "death_link": 0
}
```

The client refuses to play a slot whose `world_version` major differs from its own.

---

## 8. The client mod

### 8.1 Form

A **native mod** (DLL / `.so`) using the host API, plus a `roguesq_menu.json`. Native, not `.nrm`,
because it needs networking, files and threads (`docs/engine/modding-host-api.md`). No `.nrm` is
needed if craft gating works through the hangar RAM mask **[SPIKE S3]**. If it doesn't, a small
companion `.nrm` with `RECOMP_FORCE_PATCH` is the fallback; it must carry the base hook's
mod-level behaviour itself.

- Exports `rs64_mod_init` and `uint32_t recomp_api_version = 1`; listed in `mod.json`
  `native_libraries`. Checks `table->size` and requires host API ≥ 12.
- Mod id `rs64ap`. Off by default (`enabled_by_default: false`).
- Template: `mods/native-demo` for the skeleton, `mods/multiplayer-native` for networking, the
  pilot-page flow, mission select and hangar hooks.

### 8.2 Threads

- **Network thread**: owns the AP client library and the socket. Never touches RDRAM.
- **Game thread**: every hook handler. Never blocks or sleeps (host API rule).
- Two lock-protected queues between them: `inbox` (received items, messages, deathlinks, connection
  state) and `outbox` (location checks, status updates, deathlinks). The game thread drains `inbox`
  once per `RS64_HOOK_FRAME`.

### 8.3 AP client library **[SPIKE S11]**

1. **APCpp** (C++, high-level: `AP_Init`, item / location callbacks, DeathLink support built in).
2. **apclientpp** (header-only C++14, needs nlohmann/json and asio; supports SSL).

Must handle `wss://` to archipelago.gg on Windows and Linux. Use `items_handling = 0b111` (remote,
own-world and starting-inventory items all sent to the client).

### 8.4 Enforcement: derive, don't intercept

The client keeps an **AP state**: received passes, ships, upgrades, Naboo flag. On every
`RS64_HOOK_FRAME` in menus, and at `RS64_HOOK_MISSION_INIT`, it writes the game's values from it:

| Game value | Written as |
| --- | --- |
| Pilot `current_level` | 15 with goal calamari, 16 with goal missions: SELECT LEVEL builds every campaign entry either way, and only 15 plays the ending and credits after Calamari |
| Mission-select unlocked mask `0x800CDAD0` | not written yet: the client blocks A/Start on a mission with no pass or no flyable ship instead (the fallback below), until S2 shows whether the mask can gate entries out of order **[SPIKE S2]** |
| Bonus-level visibility (cheat bits WOISTHAN / DEADDACK and the Beggar's Canyon bit) | set only for owned bonus passes **[SPIKE S2]** |
| Cheat bits GAMEFLO!, FARMBOY, TIEDUP, HALIFAX?, CHICKEN | cleared; FARMBOY / TIEDUP set only when Falcon / TIE received |
| Naboo key `gGameSettings+0x28` / save `+0xAC` | `0x050FE09C` when N-1 received, else 0 |
| Pilot unlock word (`kUnlockMask` `0x7FFE00`) | exactly the received upgrades, plus the all-craft bit `0x80000` so the hangar offers every craft a level allows; the other level/craft unlock bits cleared |
| `0x80130B4C` upgrade bits, during a mission | exactly the received upgrades, every mission frame (reverts pickups) |
| Hangar allowed mask `0x800CD6D8` | vanilla mask AND received ships, at `CRAFT_SELECT_INIT` and each `CRAFT_SELECT_TICK` **[SPIKE S3]** |

This makes vanilla unlock paths harmless without hooking each one: medal unlocks, debrief rewards,
`unlockMissleUpgradeOnLevelCompletion` and passcodes all get overwritten on the next frame.

**Fallback gating for missions.** If `0x800CDAD0` doesn't gate entries, in
`RS64_HOOK_MISSION_SELECT_TICK` read the cursor (`0x800CDAC1`) and clear A/Start from the pressed
word while it sits on an unowned mission. Show `NO MISSION PASS` on the status line.

**Save writes.** The game persists unlocks via `setUnlockBitAndPersist` / its save dispatcher. Writes
from enforcement are in-memory and get saved whenever the game saves next; that's fine, because
enforcement runs again after every load. Never touch the EEPROM image directly.

### 8.5 Check detection

| Check | Source | When it's sent |
| --- | --- | --- |
| Complete | `RS64_HOOK_RESULT_SUCCESS` sets `pending_complete[level]` | At `RS64_HOOK_MISSION_END` if still pending, or at debrief **[SPIKE S9]** |
| Medal | `level_medals` diff against last-sent, per level | On `STATE_CHANGED` out of the debrief, and on connect |
| Upgrade pickup | `RS64_HOOK_POWERUP_COLLECT` (`s1` = pickup, `s1+4` its DAT record) | Immediately; keyed by `(level, DAT record)` from the data table |
| Objective n | `completedObjectiveFlags` diff each mission frame | Immediately **[DECIDED]**, even if the mission later fails |

- `pending_complete` is cleared by `RESULT_FAIL`, abort or restart.
- On every (re)connect, the client re-sends all locations it can derive from the save (medals,
  completions it recorded locally). Location checks are idempotent on the server.
- The client sends nothing while the multiplayer mod is in a session (`get_flag("mp_lobby_state")`
  non-zero) and shows `AP PAUSED IN CO-OP`.

### 8.6 Receiving items

- Passes, ships, upgrades: add to AP state; enforcement picks them up next frame. Safe in menus and
  in missions. An upgrade received mid-mission is live at once.
- Filler: append to `filler_queue`; drained as in [3.3](#33-filler-proposed).
- Every received item shows a message (8.8).

### 8.7 Persistence

`mod_data_dir("rs64ap")` + `save_slot()` → `pilot_<slot>.json`:

```json
{
  "seed_name": "…", "slot_name": "…", "server": "archipelago.gg:12345",
  "received_index": 42,
  "sent_locations": [640000, 640001],
  "pending_filler": ["Extra Life"],
  "pending_complete": []
}
```

- An AP pilot is bound to one seed. Connecting a pilot to a different seed is refused: `PILOT BOUND
  TO ANOTHER SEED`.
- `received_index` lets the client skip items it already applied when the server replays
  `ReceivedItems` on reconnect. AP state itself is rebuilt from the full item list every connect,
  so it can't drift.
- The password is not stored.

### 8.8 UI

**Connect flow** (copy the multiplayer lobby):

1. Main menu `ARCHIPELAGO` entry: a `main_menu` action with `"transition": "account"` and
   `page: "ap_connect"`. Choosing a pilot opens the page instead of mission select
   (`docs/guides/adding-menus-and-buttons.md`).
2. `ap_connect` page: `SERVER`, `SLOT`, `PASSWORD` rows edited through `add_key_handler` +
   `text_input`; `CONNECT` action; status label from a text source (`CONNECTING`, `CONNECTED`,
   `BAD SLOT`, ...).
3. `exit_when: ap_ready` (an `add_condition`) continues to mission select with the pilot loaded.

M2 can skip the page: read server and slot from the mod's `config_schema` via `config_string`
(editable in the F6 Mods window).

**Messages:**

- In a mission: `run_rule_line("message 3 RECEIVED ADVANCED SHIELDS FROM BOB")`.
- In menus: a status line on an extra font slot, as the lobby does on mission select (`y = -0x7C`)
  and craft select (`y = -0x70`).
- Menu font is uppercase and limited **[SPIKE S12]**: upper-case, strip or transliterate anything
  outside the charset, truncate long names from other games.

**Mission select hint:** owned passes vs missions with no flyable ship, e.g. `NO SHIP FOR THIS
MISSION` on the status line.

### 8.9 DeathLink (M8)

- Send: when player 1's hull reaches 0 in a mission (not on a lives decrement: a crash restarts the
  mission, and an abort costs a life without a death), cause = `<slot> was shot down over <mission>`.
  With `death_link_trigger: game_over`, only the death on the last life sends (the lives counter still
  reads 1 on that frame).
- Receive: queued like filler; applied by calling `applyPlayerCraftDamage` with lethal damage through
  `call` from a mission hook.
- Never send a death caused by a received DeathLink.

---

## 9. Shared data and IDs

### 9.1 One source of truth

`data/rs64ap.json` holds missions, craft, upgrades, allowed ships per mission, pickup DAT keys,
objective counts, and all names and IDs. `tools/gen_data.py` writes `apworld/rs64/data.py` and
`client/src/generated/rs64ap_data.h`. Neither generated file is edited by hand; CI fails if they're
stale.

### 9.2 ID scheme **[DECIDED]**

Base `640000` (`64` for RS64; AP IDs only need to be unique within a game).

**Items** `640000 + n`:

| Range | Items |
| --- | --- |
| 1–19 | Mission passes, `n = level + 1` |
| 101–109 | Ships, `n = 101 + craft id` |
| 201–208 | Upgrades, `n = 201 + bit index − 9` |
| 251+ | Other useful items (251 Self-Replenishing Secondary Ammo Upgrade) |
| 301+ | Filler (304 Temporary Invincibility) |
| 400–418 | Medal Leniency, `n = 400 + level` |

**Locations** `640000 + level × 100 + slot`:

| Slot | Location |
| --- | --- |
| 0 | Complete |
| 1 / 2 / 3 | Bronze / Silver / Gold |
| 10 | Upgrade Pickup |
| 20–29 | Objective 1–10 |

IDs never change once released; new location kinds take unused slots.

---

## 10. Repository layout and build

```
RS64AP/
  README.md
  docs/BIBLE.md               this file
  data/rs64ap.json            shared table
  apworld/rs64/               Python world
  client/
    CMakeLists.txt
    mod.json / roguesq_menu.json
    src/                      mod sources
    src/generated/            from tools/gen_data.py
    third_party/              AP client lib + deps (submodules)
  probes/                     spike mods (native-demo copies that log facts)
  tools/
    gen_data.py
    package.py                .apworld + client zip
  .github/workflows/          lint, apworld tests, client build (Windows, Linux)
```

**Building the client.** Out of tree, against the recomp's public headers, the way
`mods/native-demo` builds standalone (`cmake -S <mod> -B build`). CMake takes
`-DRS64_RECOMP_DIR=<path to a RogueSquadron64Recomp checkout>` and adds its `include/`. The recomp
is a build-time path or submodule, never copied into this repo.

**Licensing [DECIDED].** The recomp is GPL-3.0 (its `LICENSE` and README; an earlier note here said it had none,
which was wrong). The client is a plugin loaded into that process and built against its GPL header, so `client/` is
**GPL-3.0-or-later**. The apworld runs inside Archipelago (MIT) and only talks to the client over the network, so it
and the rest of the repo are **MIT**, the norm for Archipelago worlds. Bundled client dependencies (apclientpp,
wswrap, websocketpp, asio, nlohmann/json, OpenSSL 3, zlib) are all GPL-3.0-compatible; `client/NOTICE.md` lists them.

**Release artifacts:** `rs64.apworld`, `rs64ap-client-<os>.zip` (the mod folder to drop into the
game's `mods/`), a template YAML.

---

## 11. Spikes

Each spike is a throwaway probe (a `native-demo` copy in `probes/` that logs), answers one question,
and writes its answer into `data/rs64ap.json` or this file. Drive the game with `ROGUESQ_BOOT_TARGET`
and replay the repo's recordings with `ROGUESQ_LS_REPLAY`
(`docs/engine/debug-trace-env-vars.md`).

| Id | Question | How | Blocks |
| --- | --- | --- | --- |
| S1 | Vanilla allowed craft per level with every craft unlocked (Falcon, TIE, N-1 included) | Call both craft-mask functions for levels 0–18 with all cheat bits + Naboo key set; log masks | Logic (M1 final) |
| S2 | Does writing `0x800CDAD0` (and `a2` at `MISSION_SELECT_INIT`) gate entries non-contiguously? How are bonus levels listed? | Write masks, look | M2 |
| S3 | Does ANDing `0x800CD6D8` at craft-select init / tick refuse craft cleanly? | Write mask, try picking | M3 |
| S4 | Every power-up per level: DAT record, upgrade bit; does it spawn if the bit is already owned? | Log `POWERUP_COLLECT` over the 7 recordings that collect; set bits and check spawns | M4 |
| S5 | What does `unlockMissleUpgradeOnLevelCompletion` grant, on which level? | Log the unlock word across a completion | M4 |
| S6 | `numMissionObjectives` and flag semantics per level; hidden objectives | Log `gMissionState+0x05..0x07` across recordings | M6 |
| S7 | When is `level_medals` written (debrief / save)? Best-ever or latest? Is a medal written on failure? | Log the account across debriefs | M5 |
| S8 | Do lives carry between missions? Where is player craft health? | Log `numLives` across missions; player struct | M7 |
| S9 | Is `RESULT_SUCCESS` final, or can a success request be undone? Abort / restart paths | Log result hooks and state changes | M2 |
| S10 | Does per-frame enforcement fight the game's own save writes, or the passcode screen? | Enforce while entering passcodes and saving | M2 |
| S11 | AP client library builds as a native mod and reaches `wss://archipelago.gg` on Windows + Linux | Minimal connect probe | M2 |
| S12 | Menu font charset | Render every byte 0x20–0x7F in a label | M8 |

All spikes were answered by 2026-11-28, through play and the rs64ap-probe mod. The answers are in
`data/rs64ap.json` and the decision log (section 16); the **[SPIKE Sn]** markers above show where each one applied.

---

## 12. Milestones

| M | Deliverable | Done when |
| --- | --- | --- |
| M0 | Spikes S1, S2, S3, S9, S11 | Answers recorded |
| M1 | apworld: all items, locations, options, logic; generates | Tests in 13.1 pass |
| M2 | Client: config connect, mission passes (enforcement + gating), Complete checks, goal | A solo seed can be won with completion checks only and passes forced on |
| M3 | Ship gating at the hangar; starting ships | Can't launch with an unowned ship |
| M4 | Upgrades enforced; pickup checks | Pickup sends its check and doesn't grant the upgrade |
| M5 | Medal checks | Bronze/silver/gold send correctly, cumulatively |
| M6 | Objective checks | Each objective sends once |
| M7 | Filler queue | Filler applies only in active missions, survives a restart |
| M8 | Connect page, messages, DeathLink | Playable without editing config |
| M9 | Release: docs, template YAML, CI artifacts; optional Universal Tracker / PopTracker support | Tagged release |

M2 is the first playable build.

---

## 13. Testing

### 13.1 apworld

Using Archipelago's `WorldTestBase`:

- Generation succeeds for every combination of `goal`, `medal_checks`, `upgrade_pickups`,
  `objective_checks`, `starting_missions` 1–3, `starting_mission_pool`; 50 seeds each, solo.
- Minimum settings (bronze, no pickups, 1 starting mission) generate with no forced failure.
- Every starting mission is reachable with the precollected items alone.
- `goal: calamari` never starts on Calamari.
- Item count ≤ location count in every combination.
- IDs in `data.py` match `data/rs64ap.json` (generation is reproducible).

### 13.2 Client

- **Replays**: the recordings in `tools/debug/recordings/` drive missions with fixed inputs. Use the
  pickup-collecting ones for M4 and the completions for M2/M5.
- **Local server**: Archipelago's `MultiServer.py` on localhost with a generated test seed; a second
  text client watches checks arrive.
- **Manual checklist per milestone**: connect, reconnect mid-mission, quit and relaunch, a pilot
  bound to another seed, server restart, passcodes typed.

---

## 14. Out of scope

- Traps **[DECIDED]**.
- The CHICKEN AT-ST level and the Tatooine race passcode (not in the pool; their cheat bits are
  cleared).
- Co-op Archipelago (client pauses during multiplayer sessions).
- Android and web builds (Android maybe later; web can't load native mods).
- Mod levels from other mods.
- Ranks (not used; "ranks" was another word for medals).

---

## 15. Open decisions

None for 1.0. Settled 2026-11-28: `starting_missions` 2; gold needs `upgrades_for_gold` upgrades, silver has no
extra rule; objectives send as soon as they're done, even if the mission then fails; Hull Repair and Secondary
Refill apply as soon as they arrive in a mission (wasted at full hull or ammo, by design); `ship_logic` stays
`default_only` by default (`any_listed` asks more of the player).

---

## 16. Decision log

| Date | Decision |
| --- | --- |
| 2026-11-29 | Replenishing Secondaries renamed "Self-Replenishing Secondary Ammo Upgrade" (same item ID 640251, so existing seeds keep working). World 1.0.2. |
| 2026-11-29 | Messages outside missions now show on the mission select and hangar status line (the extra font slot), one at a time for 3 s, before the lock reason; a lock still blocks the confirm. Subtitles a mission didn't get to carry over to the menus. Messages are shorter for the 39-character line: "Found X" (own world), "X from P", "X to P" (found for another player), the starting items' bare names; the server's duplicate "found their" line is dropped. |
| 2026-11-29 | Item messages never showed in play: they're subtitles (the recomp's `message` action), and a new pilot has subtitles off (DISABLE_SUBTITLES, bit 4 of gGameSettings+0x10, set in both probe dumps; tickSpeechSubsystem skips setActiveVoiceLine while it's set). The client clears that bit while one of its messages is due and restores the player's setting afterwards and at mission end. |
| 2026-11-29 | The 1.0.1 credits fix didn't work in play: mainGameLoop (disassembled from a probe RAM dump) decides from gMissionState, not the account. After the debrief it plays the ending cinematic and the credits when the level was Calamari and `gMissionState+0x1F` (session progress, loaded from the account's current_level) was under 16, or when `gMissionState+0x25` is set: the debrief sets it when it newly earns the campaign's all-bronze/silver/gold unlock, which the client's clearing of those bits would make happen after every mission. The client now clears +0x25 every frame and, with goal missions, keeps +0x1F at 16 or more. Client 1.0.2. |
| 2026-11-29 | In play, item subtitles in missions stopped after the first. The client paced them every 90 frames (1.5 s with 60 FPS gameplay) while each lasts 3.5 s through one carrier voice line, so they overlapped. They now wait on mission time until the previous one has finished, and a line run_rule_line refuses is logged and retried. Client 1.0.2. |
| 2026-11-29 | In a multiworld, a medal sent only the tiers below it (silver sent bronze, gold sent bronze and silver). The debrief's scan can run before its medal is final, and the periodic scan ran only on MENU_FRAME, which doesn't fire at mission select or in the hangar (probe: menu_frames=0 there), so the top tier waited for a trip to the main menu. The client now scans every level's medals at mission select (on entering it, then twice a second) and in the hangar too. Client 1.0.2. |
| 2026-11-29 | The ending and the 4½-minute end credits play after Calamari only while it's the pilot's furthest mission (`current_level` 15; probe runs: progress 15 played them, 16 went straight from the debrief to SELECT LEVEL). The client wrote 15 every menu frame, so every Calamari win rolled them. It now writes 16 with goal missions (Calamari is one mission of many) and keeps 15 with goal calamari, where they're the victory screen. |
| 2026-11-29 | Rescue on Kessel can also be flown with the Y-wing (in play): it's now that mission's replay ship, so `any_listed` counts it. World 1.0.1. |
| 2026-11-29 | In play, a TIE Interceptor without the Millennium Falcon couldn't be reached in the hangar: the carousel reaches the TIE from the Falcon's stop, which it skips while the Falcon's unlock byte (0x800CD6CD) is 0. The client now sets that byte when either ship is owned; the Falcon still can't launch without its item, through the allowed mask. |
| 2026-11-28 | 1.0.0. Bonus missions and every upgrade pickup confirmed in play (pickups are applied by the game after the mission ends, as in vanilla). All option defaults kept; Hull Repair and Secondary Refill keep applying on arrival; `ship_logic` default stays `default_only`. The Linux client is released untested in play. The client refuses seeds from another major apworld version, so 0.x seeds need regenerating. |
| 2026-11-28 | DeathLink confirmed in play both ways against DeathLinkipelago, along with Extra Life and Secondary Refill filler. New option `death_link_trigger`: `every_life` (default, as before) or `game_over`, which sends only the death on the last life, so players linked with other DeathLink games aren't sent back through every life. Play logs show the last-life death with the lives counter at 1, then 0 and a game-over result (3). Received deaths still always kill. |
| 2026-11-27 | Mission passes are individual items, 19 of them, bonus missions included; one or more given at start. |
| 2026-11-27 | Ships are individual items; the starting ship matches the starting mission so it can be finished. |
| 2026-11-27 | Naboo N-1 is in the ship pool. |
| 2026-11-27 | T-16 Skyhopper is its own item (only Beggar's Canyon uses it). |
| 2026-11-27 | Upgrades are individual "useful" items, not progressive. |
| 2026-11-27 | Filler allowed, applied only during active missions. |
| 2026-11-27 | No traps. |
| 2026-11-27 | Locations: mission complete (always); objectives optional, off by default; upgrade pickups optional, encouraged; medals bronze/silver/gold, default silver, no off. |
| 2026-11-27 | No rank checks. |
| 2026-11-27 | Goal: The Battle of Calamari or X missions completed. |
| 2026-11-27 | Game name `Star Wars Rogue Squadron` (no colon). |
| 2026-11-27 | Licenses: `client/` GPL-3.0-or-later (follows the recomp), everything else MIT. |
| 2026-11-27 | `minimum_ap_version` 0.6.8. |
| 2026-11-28 | DeathLink out didn't fire in play: a crash restarts the mission from its checkpoint (mission start runs again and re-read the lives), so the drop in lives was never seen. A death is now player 1's hull reaching 0 (`0x80137E7C`), which also keeps aborts (a life lost, no death) from sending. Verified end to end against a local server with `deathlink_tester.py` listening. The probe now logs `mission_init`, `hull_zero` and `lives` to check this in play. Objective checks confirmed in play (Prisons of Kessel, Jade Moon, Chandrila: each objective's check fires when that objective completes, in any order). |
| 2026-11-28 | Objective checks enabled. Play logs (Mos Eisley, Barkhesh, Nonnah) show objective n is flag bit n-1: objectives start hidden and are revealed as the mission's events happen (Mos Eisley: probes first, then bombers), and a hidden bit past the count (Nonnah `0x04`) clears without an objective. The client ignores done bits at or past the count. Generation also guards one-mission starts whose ship flies nothing else (Beggar's Canyon with the T-16) by placing a pass and its ship early. 11,520-seed stress run clean. |
| 2026-11-28 | First probe run (`probe.py collect`, all 19 missions). Objective counts: Mos Eisley 4, Barkhesh 1, Nonnah 2, Corellia 4, Gerrard V 3, Jade Moon 3, Construction Yards 3, Kile II 3, Rescue on Kessel 2, Prisons of Kessel 2, Taloraan 2, Fest 4, Chandrila 2, Sullust 2, Seerdon's Revenge 4, Calamari 2, Beggar's Canyon 1, Trench Run 2, Hoth 3 (49 in all), now in `data/rs64ap.json`. Several missions start with hidden-objective bits set, some at or past their count (Nonnah: 2 objectives, hidden `0x04`), so objective n isn't simply bit n-1: `objective_checks` stays locked until play logs show each objective's bit. `ConsiderUnlocks` craft masks equal every mission's default ship; `IgnoreUnlocks` gives the vanilla list without Falcon/TIE/N-1 and confirms Hoth is Snowspeeder only. An abort ends with result 0 and costs a life, and lives carry over between missions (3, 2, 1, then back to 3), so Extra Life lasts. |
| 2026-11-28 | Game-data collection moved out of the AP client into `probes/rs64ap-probe` (a log-only mod writing `mod_data/rs64ap-probe/probe.log`) and `tools/probe.py`. `collect` uses the recomp's own boot-target navigation (`ROGUESQ_BOOT_TARGET=abort:0` + `ROGUESQ_NAV_ABORT_LOOP=16`, then `abort:16-18` with the bonus passcodes via `ROGUESQ_CHEATS`) to enter and abort every mission unattended, giving objective counts (S6) and craft masks (S1). Objective order, hidden flags and medal writes come from normal play with the probe on (`parse`). `parse --write` fills `data/rs64ap.json`. |
| 2026-11-28 | Auto-reconnect only when the settings' server (and slot) match the pilot's last server; otherwise the ARCHIPELAGO page waits for CONNECT, which then records the new server. The page continues to mission select only after CONNECT or that auto-reconnect, so FORGET PILOT SEED is reachable. |
| 2026-11-28 | Medal checks now arrive ~6 s after Complete (debrief scan); the N-1 launches on a first visit. Pilot files record the game's pilot ID and initials: a pilot deleted and recreated in the same slot is unbound (old file kept as `.bak`). On connect the server's checked set replaces the file's; checks the room lacks are re-sent, and a diverging item list resyncs from the first difference (re-hosting the same seed). The goal is reported on every connection. |
| 2026-11-28 | First full seed played (goal: 5 missions): passes, ships, pickups, completions, medal tiers incl. filler gold, Leniency and Invincibility items all arrived. Medal checks only went out after the pilot was reloaded (Gerrard V: 3 min, Jade Moon: 10 min after Complete), so the debrief's medal store is still unknown; the `probe medal` log will locate it. The client now builds with zlib (the server warned about uncompressed connections) and reports version 0.6.8. |
| 2026-11-28 | Medal checks confirmed in play: a silver on Raid on Sullust sent bronze and silver, about 1.5 min after Complete (the game writes the medal after the debrief). The client now also scans during the debrief (`RS64_HOOK_DEBRIEF_PAD`) and logs each medal change (`probe medal`). The hangar now offers only the ships the seed's logic counts for the mission (`ship_logic`), so no mission is launched in a ship that can't win it. |
| 2026-11-28 | In play, any owned regular ship launched on a mission's first visit (the V-wing on Sullust, which isn't even a Sullust replay ship): the all-craft unlock bit opens the hangar wide. The N-1 didn't: the hangar carousel skips its stop unless `0x800CD6CF` is set (Falcon: `0x800CD6CD`). The client now sets both for owned ships and adds owned replay ships to the hangar's allowed mask; untested in-game. |
| 2026-11-28 | All three medal tiers are always checks, and a medal sends every tier below it. `medal_checks` now only sets the best tier that can hold useful items; higher tiers hold filler. A completion with no medal still sends Complete: the client reads the mission result byte (`0x80130B14` = 1), because scripted mission ends skip the success hook. Medals are read from the live best-medal array (`0x80130B1C`) as well as the pilot record. |
| 2026-11-27 | New items: Replenishing Secondaries (useful, 1 per 15 s), Temporary Invincibility (filler, 15 s, damage-hook method), Medal Leniency per mission (filler, a third easier). No Wingmen Health item. |
| 2026-11-27 | Per-mission default and replay ships recorded from play. `ship_logic` option: `default_only` (default) until replay ships are confirmed launchable on a first visit, then `any_listed` is available. |
