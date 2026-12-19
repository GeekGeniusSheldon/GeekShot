# Flag names: what the game keeps, for trackers and achievements

The game names its flags by hash only: its files keep a MurmurHash3 of each name (x86, 32 bits, seed 0), never the
name. Longshot ships the names found for those hashes, the name list of the
[Modding API Spec](https://git.magicbean.dev/MagicBeanDev/Longshot/wiki/Modding-API-Spec)'s 9.2, and the community
extends it: [`game/modapi/flag-names.tsv`](https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/game/modapi/flag-names.tsv). It is what `game.flags` takes
([reference](reference.md#flags)) and what [`Longshot.exe mod data`](tools.md#data) names your game's flags with.

The list holds names only: no address, no value and no position from the game's files. Each name in it hashes to an
entry of the game's own flag list (build 1.1.1); a name that does not is left out, however likely it looks. Names that
carry a number of the game's files, a placement's id, are left out too: a mod makes them at run time
([chests and Gold Skulltulas](#chests-and-gold-skulltulas)).

## The file

One flag a line, tab-separated, sorted by name; lines starting with `#` are notes.

| Column | What it holds |
|---|---|
| `name` | The flag's name, as the call its kind names takes it. |
| `kind` | What the game keeps (below), in lower case: it says which call reads the flag. |
| `category` | What the flag is about, to find the ones a mod needs (below). |
| `meaning` | What is known of it, in a few words: read from its name unless it says more (an enum's values are its own); empty when the name says it all. |

| Kind | Read with | Gives |
|---|---|---|
| `bool` | `flags.get`; `flags.has` and `flagChanged` too | 0 or 1 |
| `int`, `uint` | `flags.get`; `flags.has` and `flagChanged` too | a whole number |
| `enum` | `flags.enumValue` (the value's name), `flags.enumValues` (their order); `flags.get`, `has` and `flagChanged` give the value's hash | a step, such as `"Complete"` |
| `boolexp` | `flags.evaluate` | a rule over other flags that the game works out when asked; `get` and `has` do not find it |
| `string` | `flags.text` | a text, such as an equipped item's name |
| `float` | `flags.getFloat` | a floating-point number in the game's own units |
| `boolarray`, `intarray`, `uintarray`, `enumarray` | `flags.getArray`; an `enumarray`'s names `flags.enumArray`, their order `flags.enumValues` | a list of switches (0 or 1), numbers or an enum's values, its length fixed for the run |
| `struct` | — | a group: its members are the names below it (`DungeonInfo.<dungeon>.IsGetMap`); an array of structs keeps each member as an array, slot `i` of each the same record (`PoeBigInfoData.FenceId`, `.IsCompleted`) |
| the others (float arrays, `vector3`...) | — | kept by the game, not read by the API yet |

A name the player's game does not have (another build, or a line that is wrong) is refused with `UnknownNameError`.
`flags.has(name)` checks the kinds `get` reads (bool, int, uint, enum). It returns false for floats, strings, BoolExps
and arrays. `flags.exists(name)` checks for any supported kind. `flags.kind(name)` returns `boolean`, `integer`,
`natural` (uint), `enumeration`, `floatingPoint`, `text` (string), `boolExp`, `booleanArray`, `integerArray`,
`naturalArray` or `enumerationArray`. For a missing flag or an unsupported kind such as a float array, `exists` returns
false and `kind` returns null. The same applies before the game makes its flags, except that a BoolExp is known once the
game's list is read.

`getFloat` returns the game's raw value. In [one reported boss rush](https://git.magicbean.dev/MagicBeanDev/Longshot/issues/4017),
`DreamWorld_BossRushBestTime` held 216000 for 30 minutes, consistent with 120 units per second. The conversion
for rematches (`DreamWorld_TimeTrial.<foe>.BestTimeFrame`) is unverified. Check the corresponding
`HaveRecordedTime` switch before displaying a rematch record. See [reading a flag](scripting.md#reading-a-flag).

`flagsChanged`'s `prefix` ([the game's moments](game-events.md#flagschanged)) watches the names of this list beginning
with it (`"IsGet."`), the bool, int, uint and enum ones the game has.

## Categories

| Category | What its flags tell | Examples |
|---|---|---|
| `quest` | Where a quest or errand stands: the story's steps (`Step_*`, an enum each, `Complete` at the end), the side errands (`Step_SubEvent_*`), and the game's own rules over them (`*_IsCompleted_Exp`, a boolexp) | `Step_SageOfForest`, `Step_SubEvent_GetSwordBigGoron`, `SubEvent_GetScarecrow_IsCompleted_Exp` |
| `minigame` | A minigame's state: played, cleared, its prizes (`Step_MiniGame_*` and `Step_Minigame_*` too) | `Step_MiniGame_FrogTenors`, `MiniGame_BombchuBowling_ClearFirstTime`, `MiniGame_Fishing_IsCatchLoach` |
| `record` | A best time, score, size or count kept across tries | `MiniGame_DampeRace_BestTime_Second`, `MiniGame_HitTarget_BestScore`, `MiniGame_Fishing_RecordFishSize_Adult` |
| `chest` | Chests: each opened, by its placement's id ([below](#chests-and-gold-skulltulas)), and a room's chests all opened | `IsTreasureBoxOpen`, `GerudoTrainingGround_Room01_AllTBoxOpen` |
| `skulltula` | Gold Skulltulas: each defeated, by its placement's id ([below](#chests-and-gold-skulltulas)), and the token rewards | `IsGoldSkullDead`, `Step_GatheringTokenGold` |
| `enemy` | Enemies defeated: how many of each kind (`DefeatedEnemyNum.<enemy>`, a count: [kills by type](#kills-by-type)), whether one ever was (`HaveDefeatedEnemy_<enemy>`) | `DefeatedEnemyNum.Enemy_Poe_Big`, `HaveDefeatedEnemy_Enemy_DungeonBoss_Ganon` |
| `dungeon` | A dungeon's rooms (`DungeonRoomStep.<dungeon>.DungeonRoom<NNN>.ClearRoom`), its map, compass and boss key (`DungeonInfo.<dungeon>.*`), its switches and doors | `DungeonInfo.ForestTemple.IsGetBossKey`, `DungeonRoomStep.IceCavern.DungeonRoom005.ClearRoom` |
| `item` | Items: obtained once (`IsGet.<item>`), their scene played (`HavePlayedGetEvent.<item>`), how many held (`PouchData.<item>.StockNum`), shops' sales | `IsGet.Item_NayruLove`, `PouchData.Item_Token_Gold.StockNum` |
| `place` | Places Link has been to (`IsVisitLocation.<place>`), warp points | `IsVisitLocation.LonLonRanch` |
| `player` | Link and his horse: life, rupees, equipment, the horses' records | `PlayerStatus.Life`, `PlayerStatus.MaxLife`, `PlayerStatus.EquipWeapon` |
| `event` | Scenes and talks played once (`HavePlayedEvent.*`, `HaveTalked.*`), the fairy's hints, the tutorials | `HavePlayedEvent.Dm_Deku_BossIn`, `HaveTalked.Npc_Hylia_022_Shop_Child` |
| `system` | The game's machinery: options, menus, the save's caption, timers for messages | `OptionData.VoiceLanguage`, `Sequence_IsChildhood` |
| `world` | Everything else of an area: doors, switches, people's moods, things broken or moved | `Zorariver_BrokenRock_Broken`, `GoronCity_IsDaruniaAngry` |

The categories are a help for finding flags, made from the names' shapes: a flag of one category may say something of
another (a minigame's prize is an item too).

## Finding flags

- **On your PC**: `Longshot.exe mod data --lists flags --out flags.json` writes every flag of your game with its kind,
  and with this list's name, category and meaning where the list has its hash (`hash` is always there). The file is made
  from your game: keep it on your PC ([data](tools.md#data)).
- **In the list**: search the file, by category or by a word of the name (`Fishing`, `BestTime`, `Poe`). A mod
  copies the names it uses into its own code; it cannot read this file at run time.
- **In the game**: [`flagChanged`](game-events.md#flagchanged) tells a mod the moment a flag it names changes, which is
  how to see when a flag of the list turns on, in your mod's dev run (for the kinds `get` reads).

## Kills by type

The game keeps one counter for each kind of enemy, `DefeatedEnemyNum.<enemy>` (an `int`, read with `flags.get`):
that is the way to count the enemies Link has defeated, by type. The list names all 134 of them, every member of the
game's `DefeatedEnemyNum` (`DefeatedEnemyNum.Enemy_Poe_Big`, `DefeatedEnemyNum.Enemy_Keese`, the bosses as
`DefeatedEnemyNum.Enemy_DungeonBoss_<boss>`...), in the `enemy` category; `HaveDefeatedEnemy_<enemy>` says only
whether one ever was. Not checked in a game run yet: whether an enemy that comes back (a map loaded again, a respawn)
counts again when it is beaten a second time.

```ts
const keese = flags.get("DefeatedEnemyNum.Enemy_Keese");
```

## Chests and Gold Skulltulas

A chest's flag and a Gold Skulltula's are named by their placement's 64-bit id, in decimal:
`IsTreasureBoxOpen.<id>` and `IsGoldSkullDead.IsGoldSkullDead_<id>`. The id is the game's own, from its map files, so
the list does not hold them: a mod makes the names from the ids it reads at run time ([`content.read.placements`](reference.md),
16 hex digits), or asks `flags.placement(id)`, which reads the same placement's done flag.

```ts
/** A placement's id as content.read.placements gives it, "0x" and 16 hex digits, in the flags' decimal. */
const decimal = (id: string) => BigInt(id.startsWith("0x") ? id : "0x" + id).toString();
const opened = (id: string) => flags.get("IsTreasureBoxOpen." + decimal(id)) === 1;
```

## Achievements: examples

A mod reads flags under `state.read`. Each check below is what an achievement's "unlocked" can be; read them in play,
not every frame (once a second is plenty), and for the kinds `get` reads ask `flags.has` first for a name that a build
might lack.

```ts
import { flags } from "longshot/game";

/** The name's flag, or null when this build lacks it. */
const get = (name: string) => (flags.has(name) ? flags.get(name) : null);

// A quest done: its step reads "Complete" at the end.
const dogHome = flags.enumValue("Step_SubEvent_FindRichard") === "Complete";

// A step reached or passed: the enum's values in order.
const steps = flags.enumValues("Step_Meet_GreatFairy");
const past = (step: string) => {
  // (both -1 while the game's list is still read, in its first frames: not passed)
  const now = steps.indexOf(flags.enumValue("Step_Meet_GreatFairy") ?? ""), at = steps.indexOf(step);
  return now >= 0 && at >= 0 && now >= at;
};
const fairyGift = past("GetFairyBreath");

// The game's own rule, worked out when asked (null in the game's first frames).
const scarecrow = flags.evaluate("SubEvent_GetScarecrow_IsCompleted_Exp") === true;

// A count: ten Big Poes defeated.
const poeHunter = (get("DefeatedEnemyNum.Enemy_Poe_Big") ?? 0) >= 10;

// A record: the gravekeeper's race in a minute or less (its best time, kept in three flags).
const min = get("MiniGame_DampeRace_BestTime_Minutes"), sec = get("MiniGame_DampeRace_BestTime_Second");
const raceRecord = get("MiniGame_DampeRace_IsClearLeastOnce") === 1 && min !== null && sec !== null
  && min * 60 + sec <= 60;

// A collection: every place of a list visited.
const PLACES = ["IsVisitLocation.LonLonRanch", "IsVisitLocation.ZoraDomain", "IsVisitLocation.GerudoValley"];
const traveller = PLACES.every((p) => get(p) === 1);
```

A record's flags are the game's own: whether a best time keeps the best or the last try, and in what unit, is what its
name says; check it in a run (`flagChanged`) before an achievement depends on a threshold.

## Side quests and minigames

The errands and minigames that have no item of their own, and the flags of the list that tell them. Each name is in
the game; when it turns on is read from its name (and its enum's values), not yet watched in a game run.

| Side quest or minigame | Flags |
|---|---|
| Waking the ranch owner with a Cucco | `Talon_AfterWakeUp`; `HavePlayedEvent.HyruleCastle_Taron_WakeUp` |
| The lost dog brought home | `Step_SubEvent_FindRichard` (`Complete`); `SubEvent_FindRichard_IsCompleted_Exp`; `SubEvent_FindRichard_GetHeartPiece` |
| A castle guard angered | `HavePlayedEvent.HyruleCastle_ImperialSoldier_Retaliation` |
| Finding the ranch's super Cuccos | `Step_Minigame_FindOutCucco` (`Complete`); `IsClear_Minigame_FindOutCucco` |
| The ocarina game at the forest's stump | `Step_Minigame_SkullKidSession` (`Complete`); `Minigame_SkullKidSession_IsGetHeartPiece`; `Minigame_SkullKidSession_MaxRallyCount` |
| The village's lost Cuccos brought back | `Step_Minigame_CatchCucco` (`Complete`); `MiniGame_CatchCucco_IsCompleted` |
| The Cuccos' swarm | `Cucco_IsAngry`; `HavePlayedEvent.DmF_SY_CuccoAngry` |
| The mountain-top Great Fairy's gift | `Step_Meet_GreatFairy` (`GetFairyBreath`, then on); `Meet_GreatFairy_IsAfter_GetFairyBreath_Exp` |
| The gravekeeper's race | `Step_MiniGame_DampeRace`; `MiniGame_DampeRace_IsClearLeastOnce`; `MiniGame_DampeRace_BestTime_Minutes`, `_Second`, `_MilliSecond` |
| The horse race at the ranch | `Step_MiniGame_HorseRace` (`Complete`); `MiniGame_HorseRace_IsNewRecord`; `MiniGame_HorseRace_BestTime_Minutes`, `_Second`, `_MiliSecond` |
| The frogs' songs | `Step_MiniGame_FrogTenors` (`Complete`); `MiniGame_FrogTenors_SongClear`; `MiniGame_FrogTenors_InsectRepellent_ClearAfter` |
| The running man's race | `Step_SubEvent_RunningRace` (`Complete`); `SubEvent_RunningRace_BestTime_Minute_RunningMan`, `_Second_RunningMan`, `_MilliSecond_RunningMan` |
| The fishing pond owner's hat | `IsGet.Item_Hat_FishingPondOwner`; `HavePlayedEvent.Minigame_Fishing_SinkHat` |
| The rare loach | `MiniGame_Fishing_IsCatchLoach` |

Not found yet: a flag for the dying soldier's last words, King Zora's thanks to a Link in the Zora Tunic, the Goron
city's boulder maze opened without bombs (its chests are there, by placement: `chest`), and the Gossip Stones' rumours
heard one by one.

## Extending the list

A name goes in when it hashes to an entry of the game's flag list: the name's MurmurHash3 is one of the `hash`es
`mod data --lists flags` writes (in a dev run, `flags.has(name)` is true too, for the kinds `get` reads). Add its line
in name order, with its kind (the `kind` `mod data` gives that hash, in lower case), a category and what is known of
it; not a name that carries a placement's id. A name found by trying many words against
many hashes needs more than its hash (one 32-bit match in thousands of tries can be chance): its meaning has to fit
what the flag holds, or a struct member has to match on its own too. `game/crates/modtool/tests/flag_names.rs` checks the file's form
and that no two names share a hash.

## Credits

Names found by Longshot contributors in the game's code and texts, each checked against its hash; the save editors'
public lists, checked the same way: Bomb Flower (https://github.com/dazemc/bomb-flower, MIT License, Copyright (c)
2026 dazemc) and Traiver's save editor (https://github.com/Traiver/OOT-SW2SE, MIT License, Copyright (c) 2026
Traiver); and names an older game of the same engine shares, from marcrobledo/savegame-editors
(https://github.com/marcrobledo/savegame-editors, MIT License, Copyright (c) 2017-2023 Marc Robledo) and
MrCheeze/totk-tools (https://github.com/MrCheeze/totk-tools, no licence: only names were taken).
