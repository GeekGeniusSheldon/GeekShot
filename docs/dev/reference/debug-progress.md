# The Progress and Collectibles pages

Two pages of the Insert menu's Cheats page, shown while the Debug tools are on: **Progress** (each part of the story and
each side quest done or not done at once, or a chapter's step, a switch, a chest at a time; a page for each part, its
flags by the room, cutscene or talk the game sets them in) and **Collectibles** (the
Gold Skulltulas, pieces of heart and chests of each area, each found or not). They edit the save being played; the
Progress window ([progress.md](../../modding/progress.md)) tells what is done and left in it.

| Part | Where | What it does |
|---|---|---|
| The catalog | `game/crates/debug-progress` (pure Rust, tested without the game) | what the pages list, made from the player's RomFS: [`extract`](#the-catalog), the groups' table (`groups.rs`), a group's state and the changes that make it done or not done (`plan.rs`) |
| The game side | `game/crates/api/src/services/progress_host.rs` | `longshot/progress-host`: the catalog made on a thread and kept in the cache, the values read, the changes made |
| The pages | `game/mods/debug-progress` (TypeScript, `system/debug-progress`) | the two pages, drawn in the menu's slots `debug_progress` and `debug_collectibles` |
| The menu | `game/mods/menu/src/layout.ts` | the Cheats page's two links, and the two pages as slot pages (`slot`) |

## Two catalogues

The Progress window's catalogue (`game/crates/progress`, `data/catalogue.tsv`) and this one are kept apart, as they
answer different questions:

- **The window's** is a checklist, written by hand: about 500 things a player can do, each with how the save tells it is
  done and what it takes. Marking one done is for a save slot's file with the game closed, only forward, and only once
  the line can be got.
- **This one** is for changing a save while it is played, both ways, and down to one switch. A part done or undone has
  to move every switch the game sets for it (some 1,100 for the parts, of which the window's lines name about 100), so
  it is read from the player's own files, not listed by hand; nothing of it could ship in the repository.

Both read the same flags, so neither can be out of date with the save. What both write down by hand, the story's and the
quests' chapters and the steps they end at, is held together by a test
(`the_parts_agree_with_the_progress_windows_catalogue`, `groups.rs`): a chapter renamed, added or split in one fails until
the other says the same.

## The catalog

Nothing the pages show is written in the code but the groups' table (`groups.rs`: the story's order, each group's
chapters, areas and rewards, by name): every flag, name, chest, collectible and text comes from the player's own files,
read once per game version and language.

- **Which flags there are:** `GameData/GameDataList.Product.<n>.byml.zs`, the last by name (slot 0's keys only).
- **Their names:** the strings of every file under `Event/EventFlow` and `Logic` (about 2,700), hashed (murmur3, as the
  game hashes a flag's name) and matched against the list. About a quarter of the Bools and nearly half of the Enums get
  one; the story's chapters (`Step_<chapter>`, Enums) are among them.
- **Where the game uses each flag** (`uses.rs`, read in the same pass): a logic file (`.ainb`, named for its room's
  prefab: `ForestTemple_Level_Room_12_Prefab_<hex>`) names a flag in a node's `GameDataName` input; a node that sets it
  (`TriggerGameDataSet...`) is followed up its `IsDrive` input to what drives it (a chest's logic, Link entering the
  room or reaching a spot, an event, a switch, a lock), up to 6 nodes back. An event flow names it in its strings: a
  cutscene's (`Dm_<area>_<id>`), a talk's (`Npc_<who>`), another event's (`flows` lists them). A prefab's copies are
  one place (`GerudoFortress_Common_Level_CarpenterSet_01_7087`: `GerudoFortress_CarpenterSet_01`). A flag's `home` is
  where it is set (its own area's places first: the first part of its name; the place most of those sets are in),
  else a room of its area that reads it, else a flow that names it (a cutscene before a talk before another event),
  else a logic that reads it; `by` what sets it there, `also` up to four other places. The pages group a part's flags
  by `home`, not by the words of their names (a flag "Appear Treasure Chest" sits with its room, not with the chests):
  the areas seen (`IsVisitLocation.<area>`, set by the title card) first, its chests, its rooms in order (by number or
  letter), its other places, cutscenes and events, its talks in one section, the flags no file uses, the boss's last.
- **The areas' title cards:** `IsVisitLocation.<area>` for each row of `RSDB/Location`.
- **The chapters that wait for another:** `RSDB/Challenge`'s `DependFlagName` (the game moves such a chapter from
  `NotReady` to `Ready` when the other is complete; a group done or undone moves it the same way).
- **Chests and collectibles:** every map, `Banc/<area>/*.bcett.byml.zs`: its `Obj_TBox...` actors, each with what it gives
  (`Drop__OverwriteDropActor`, else `Drop__DropActor`; `gives`: one of the Inventory editor's items, an amount of rupees
  or ammunition by the game's words for it, a business scrub's seed, a piece of heart, its dungeon's small key (`Item_Dungeon_SmallKey_<area>`,
  given as the game's own event gives it: the keys held and the keys ever got, and taken back from both, also a key
  already used), or its `IsGetMap`, `IsGetCompass` or
  `IsGetBossKey`) and its "opened" switch `IsTreasureBoxOpen.<placement id>` (the
  one chest model with none has its placement's Bool64); its Gold Skulltulas and pieces of heart lying in the world, each
  its placement's Bool64. A Gold Skulltula has two such entries, its placement's and one 2 above or below it, which the
  game sets together: it is taken when either is set, and a change writes both (`twin`). A chest matters to the story when it gives one of the Inventory editor's items or a dungeon's
  key, map or compass. The game's 36 pieces of heart are the maps' `HeartPieceAnchor` markers: one beside each piece
  lying in the world, each heart chest, and each reward (a mini-game's, a scrub's, the frogs'), whose
  `HeartPieceAnchor_GameDataPath` names the reward's Bool switch; Collectibles counts the three kinds.
- **The prizes no chest gives:** a mini-game's or a reward's switch and what it gives (the cuccos' bottle, the scales,
  the quivers, bullet, bomb, stick and nut bags, the Skulltula House's wallets and Stone of Agony), a table in
  `groups.rs` (`PRIZES`) read from the event flows that hand them over; only the items the Inventory editor gives.
- **The words:** the text archive of the player's language (`Mals/<code>.Product.<n>.sarc.zs`): each chapter's quest log
  (`ChallengeMsg/Info_<chapter>.msbt`: its title, each step's words and what to do next), the items' names
  (`ActorMsg/PouchContent.msbt`, ...) and the areas' (`LocationMsg/Location.msbt`, by folder; a group that
  is its area, a dungeon's, is named as it). The pages' own words (labels, states, help) are English for now; the menu's
  links to them are translated.

The game makes it on a thread of its own the first time the pages ask for it (the menu open with the Debug tools on),
its files read on 8 threads (about a second; a reader waits rather than read more than 32 files past the one taken next,
so a slow file holds few in memory), and keeps it in the game folder's `cache/debug-progress/catalog-<code>.json`, its first
line the key it was made for: the path and the contents of every file the extract reads (`sources`; read as they are on
the same threads and hashed, not unpacked), the Inventory editor's items and the
catalog's `VERSION` (raise it with any change to what the extract finds), so a game update or a mod that changes a map
makes it again, also when the file keeps its size. A later start, or another language, reads its own file. A catalog is whole or none: an event flow, a
logic file, a table or a map that cannot be read or understood fails it, naming the file, and nothing is kept.

`catalog()` gives the script its catalog in one call, which a callback's 5 ms of CPU must hold: the flags as columns
(`name`, `kind` as one letter each, `home`; an object for each of some 3,000 flags made the call cost about 15 ms on the
3900X, against 2 ms as columns), a chest's gifts as whether it has any (`gives: true`), and no keys. What sets each flag
and its other places (`by`, `also`) are `uses(flags)`, which a section of the pages asks for its own flags when the
player opens it.

## Values and changes

`values()` reads every listed flag as `game.flags` does (a Bool64 from the save's sorted list, read whole), a
chapter's as its step's index, and each group's state, and the edits waiting and why the last one was refused. A change asked counts
as made until its edit is made or refused, a save is loaded, or 30 s have passed; a flag changed again while its first change waits shows
the last one asked.

A group's state goes by its chapters, as the quest log does: done when they are at the step it ends at or past it,
whatever its switches, since a dungeon finished in play leaves some of its switches never set (the Forest Temple about a
dozen of its 92). A group with no chapter goes by its switches and the chests that matter. It is not done when it is as a
new game has it: a chapter that waits for no other at `Ready` (the game moves it there as a save is first loaded), and
the 33 switches that start on (GameDataList's `DefaultValue`: a fire that burns, a spike that stands) on or off. Anything
between is part done.

The pages never poll. The acquire phase's step (`progress_host_step`, after the Mods tab's) looks every 15 frames while
a page of a holder of `progress.host` watches (`watch(true)`, counted) and the Insert menu is open with the Debug tools
on: its first look starts the catalog, and each fires `progressHost.changed` when the state (ready, reading, a save
played, the Debug tools), an edit's outcome or a value moved since the holders were last told or read them; once more
as the Debug tools are turned off, to tell it. The values it reads there are outside the scripts' budget; nothing is
read with the menu shut. The mod watches while the menu says one of its two slot pages is on screen
(`system/menu:slotShown`): its pages are mounted from its start, whether or not their slots are drawn, so their own
effects cannot tell.

### Edits

Each change (`set`, `group`) is one **edit** (`game_core::edits`): its writes and its gifts together, queued and made
at Link's next update, one an update, beside the Debug tools' actions, on the save and the inventory as they are then.
It is made whole or not at all: refused (`values().refused` says why) when another save is played by then, when an item
it gives cannot be read or given (a bottle to take back with none empty), or when one of its flags is not in the save
(everything is looked up before the first write); turning the Debug tools off, a save or a map loading, an input
recording, or no save, drops the edits waiting (when the Debug tools go off, what those already made left to put
right, below, is still put right). The gifts are made first, then the flags. A gift the game does not take all
the same leaves the switch that stands for it as it was; the rest of the part is made, and what was not taken is counted
(`values().missed`) and said on the page. When it takes none of an edit's gifts (a row's one, a part with one reward), the
edit is refused. A change picked while another waits is planned on the values shown, as if that
one were made, so it goes with it: an edit names those it was planned on (a row: the one its flag's value is from; a row with
gifts: that one too, and those of the switches its gifts were planned on, what another switch still gives or how many of an upgrade's
prizes are ticked; a whole part: all that wait) and is refused when one of them was not made, or not all of it. (A bottle ticked with no room for it and
unticked at once would otherwise take one Link had before.) With `gifts` false (the pages' "Give and take items
too" off) an edit is its flags alone. A gift
is resolved when it is made, not when it is asked, so two quick changes to one item never read a stale count:

| Kind | Written through |
|---|---|
| Bool | the game's Bool setter (`GameData::set_bool_queued`): the live value and the save's copy, taken at its next update |
| Enum (a chapter's step) | the game's Enum setter (`set_enum_queued`), the step's name's hash |
| Int | the game's Int adder (`add_int_queued`), the difference from the value it will have, in parts (`flags::int_parts`) when that is past the 32 bits the adder takes |
| Bool64 | in place (`set_bool64`), the value and the byte the save is written from (the value alone is lost at the next load): no setter of the game's is known for the kind. Only an entry the game's list has |
| A gift (an item had, an amount, an upgrade's next size, an item with the upgrade that comes with it, pieces of heart, a dungeon's small key) | the inventory as the Inventory pages change it, at the edit's update: an item had only when it is not had already (and taken only when it is), an amount within its cap, the upgrade's tiers held then, a weapon with its bags and what they hold ([below](#what-comes-with-an-item)), a small key to the keys held and the keys ever got |

A group done moves its chapters on to the step it ends at (never back from a later one), sets its switches, opens its
chests that matter and the overworld chests that give one of its rewards (but for a switch the game's data has no entry of, left as it
is), gives what each switch that changes stands
for and its rewards (each once: a reward a chest of the same edit gives is not given again; a counted reward, a bottle,
only as the part becomes done or a done part is undone); not done, it undoes the same (never on from an earlier step), back to
where a new game starts: a chapter that waits for no other at `Ready`, or at the step the game's opening leaves it at
(`groups::OPENING`: the Deku Tree's `Step_Meet_DekuTree` at `Step01`, as the repository's new game `kokiri-start` has it;
a part reads not done there too), and the switches that start on switched on again.
Done leaves those as they are, since the game itself ends some of them off and some on. Not done takes back what the edit
gave, and what [came with it](#what-comes-with-an-item). The Three Spiritual Stones move the Door of Time's chapter between its
Step02 and Step03 as each stone's chapter is done.

A chest's or a collectible's row ticked gives what it holds, and unticked takes it back: its item (as the Inventory
pages give it), its amount (rupees, ammunition, a Gold Skulltula's token, in the Inventory pages' steps), a piece of
heart (`edits::heart_move`: four make a heart, Link's most life 4 more in quarters, in his life component and the
flag, as the game copies the first over the second each frame; one taken from none takes a heart back and leaves
three), or its dungeon's key, map, compass or boss key. A prize's switch ticked
gives its prize the same way, an upgrade's (a quiver, a bag) the next size up, and unticked takes it (the biggest size
held) back. Only as the switch turns: ticking a row already ticked gives nothing. Edits are made only while the Debug
tools are on.

A placement's Bool64 has an entry in the game's data from the start (seen in saves at the start of the game, with no map
of the placement's loaded yet); a save keeps the ones that are set. One with no entry (none in an unmodded game, as far
as seen) is not written, and its row says it is not in this save.

Progress's search field finds the parts, side quests and flags a word is in (their names, the title of the section
their row is under, the names of the items a prize gives), from an index made a slice a frame (`SEARCH_STEP` things) so the script stays within its time. A part's page and
another flags' page have the same field over their own rows (`pageScope`, `scoped`: the index's things on the page, each
under its section there), and Collectibles one over its rows (`collectiblesIndex`: an unnamed placement too, which
Progress's index leaves out), of the kinds picked. Each page keeps its own query.

Changes are made only while a save is played (`state().play`: the game in play or paused).

The menu's Progress and Collectibles links show only while `system/debug-progress` runs (layout.ts `withMod`, looked at each
frame the menu is open): switched off in the Mods tab or stopped by its faults, the links go, and a page of it open says
so, its Back leaving it.

### What comes with an item

The game gives more than a chest's one item, and keeps more of it than its count. An item taken back takes all of that with
it:

- **The Bow, the Slingshot and the first Bomb Bag** (`groups::LINES`) bring the first size of an upgrade and what it holds: a
  quiver and 30 arrows, a bullet bag and 30 seeds, 20 Bombs. Taken back, every size goes, with its ammunition (the
  Bombchus too), whichever prizes are still ticked: a quiver is of no use without the Bow. Given again, the item comes with
  the size those prizes say (`plan::line_of`: the first, and one more for each ticked), so the order of the ticks changes
  nothing. A prize's own row moves its upgrade one size.
- **Bombs need the Goron's Bracelet** (`groups::NEEDS`): with no strength the item button takes none out of the bag. Whatever
  gives a Bomb Bag (the first one's chest, a prize, a bundle of Bombs or Bombchus) gives the bracelet too. It goes with the
  bag, unless the story gave it (`Step_Get_StoneOfFire` at `DodongoCavernOpne` or past it) or another switch that is on
  still gives Bombs: Dodongo's Cavern set to not done leaves it then too.
- **What two switches give** (a Deku Shield, in four chests) stays while one of them is still on (`plan::stays`).
- **A bundle** (Deku Sticks, Deku Nuts, Arrows, Bombs, Bombchus) comes with the smallest bag when Link has none, and a Bomb Bag
  with 20 Bombs of its own. That bag goes, with what is left in it, when nothing that is ticked gives any of what it holds and
  he has no bigger one and no weapon that shoots it (`edits::Gift::Last`). A stick or nut bag stays: he may have found it
  himself, and an empty one may be his.
- **The game's marks** (`IsGet.<item>`, `HavePlayedGetEvent.<item>`) are cleared for each item Link has none of any more,
  ammunition once its bag is gone too. The pause menu shows Bombs by theirs, at 0, and a character who gives the next bag
  picks it by the bags'. A count no bag holds keeps them: a business scrub's seed planted in play leaves none, and was got.
- **The item button** that still names the item is emptied; the game itself puts another one on it when Link has one.
- **Link's strength** (`PlayerStatus.LiftGrade`) is that of the best gauntlets he has. The game leaves it when a pair is
  taken, and lowers it when the Silver ones are given beside the Golden ones.
- **His magic** goes with the last item that uses it: the game gives him a meter with the Lens of Truth when he has none.

The last four are put right four of Link's updates after the last edit (`edits::tidy`), on the inventory as it is then: the
game makes a pouch change after the call that asks for it. Each item named is put right as Link then holds it, given or
taken, so an item given and taken again before then ends as he has it; the last of an item is left out when a gift the
game did not take leaves its switch as it was. A map or a save that loads before drops it; the Debug tools turned off do not. The Inventory pages
change an item's count alone, as before.

## Tests

- `cargo test -p debug-progress`: the hash, the list's reader, the extract over a RomFS of the tests' own, the plans, and
  the parts' table against the Progress window's catalogue.
- `cargo test -p game-core edits`: an edit made whole, or refused with nothing written, on a fake save; its gifts merged,
  stepped and missed, and what comes with an item taken with it.
- `cargo test -p api progress_host`: the edits asked and their outcomes, the cache's key and file, the ordered reads.
- `game/mods/debug-progress/test/`: the rows from a catalog of the tests' own, and the pages in the menu's slots
  (`cargo test -p modtool`).
- `game/mods/menu/test/text-keys.test.ts`: the new links and pages translated.
