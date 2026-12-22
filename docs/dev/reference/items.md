# Items

How `longshot/items` and the item rules of `longshot/rules` work inside the game: where checks and items are seen, how
a mod's grant reaches Link, and where the game reads what a placement, an event, a shop and a bottle give. What a mod
sees is [Items](../../modding/items.md) and [Rules](../../modding/rules.md) in the
modding docs. Items and places are named by the game's own names: an item by its actor name (`Item_Bomb`), a place by
its map and its placement's 64-bit id.

| What | Where |
|---|---|
| The API: `checked`, `granted`, `grant`, `held`, `remove`, the grant queue | `game/crates/api/src/services/items.rs` |
| The game's half: the pouch's add watched, checks found, give and take | `game/crates/game-core/src/items.rs` |
| The rules' tables (`rules.rewards`, `prices`, `bottles`, `rupees`) | `game/crates/api/src/services/rules.rs`; the game's side `game/crates/game-core/src/rewards.rs` and `game/crates/game-core/src/rules.rs` |
| The sites | `items.pouchAdd`, `items.pouchAdded`, `save.load`, `rewards.drop`, `rewards.dropOther`, `rewards.content`, `rewards.gift`, `rewards.giftCount`, `rules.rupees`, `rules.bottle`, `rules.price`, `rules.priceOther` in `game/sites/sites.toml` |
| The checks | `cargo test -p api`, `cargo test -p game-core` |

## Items that reach Link

Every item that reaches the pouch passes through the pouch's add, with its name, its count and the game's own reason.
Two sites watch it: `items.pouchAdd` at its entry (x1 the name, w3 the count, w4 the reason) and `items.pouchAdded` at
its return (bit 0 of w0: whether the add happened). They run on the game's threads; each add is recorded (a
per-thread stack, since the add calls itself to grow a wallet or a quiver) and handed over at the next poll on the main
thread, which fires `items.granted`.

The game's reason numbers map to Longshot's (`REASONS` in `game/crates/game-core/src/items.rs`): 0 `pickedUp`, 1 `used`, 2 `putBack`,
3 `broke`, 4 `sold`, 5 `bought`, 6 `borrowed`, 7 `event`, 8 `sequence`, 9 `script`, 10 `museumTrade`, 11
`museumReturn`; any other number is `unknown`.

Not pouch contents:

- **Songs** are `IsGet.<actor>` Bool flags, read at each poll (`reason: "learned"`); `game_core::songs` lists them from the
  player's RomFS.
- **Dungeon items** (`Item_Dungeon_<Map|Compass|BossKey|SmallKey>_<dungeon>`) are the game's `DungeonInfo.<dungeon>`
  flags, which give, held and take read and write. A dungeon the player's game has no flag for is no item.

## Checks

A checked place (a heart taken, a collectible) is a `Bool64bitKey` flag named by the placement's id. The game's setter
was not found, so each poll compares the container with its copy from the last: a flag gone from 0 to 1 is a check. A
save loaded puts the flags back as that save had them: a lasting flag going from 1 to 0, or the container replaced,
says so, and the next poll starts again from the save's flags. The game's `save.load` says so too: the first poll that
reads the container after it takes the flags anew and tells `items.checksReset`, the poll that saw the load or, when
the container could not be read then, a later one (it may come back at the same address with the same ids).

A **chest** is not: its opening never changes its `Bool64bitKey` entry (the save has one for it, at 0). The game keeps
it in a Bool of its own, `IsTreasureBoxOpen.<the placement's id, in decimal>` (`flags::chest_flag`; Wollie of a
randomizer team named it on #3645, and checked it on 105 chests): 0 until it is opened, then 1, in every save for every
chest but the Treasure Chest Shop's (below). Which places are chests is read from the game: each `Bool64bitKey` entry whose id names such a Bool. That list
is made at each load of the container (a save's load, the container replaced or rewritten in place) and again when the
Bool table grows or its header is not read (each chest keeping its last value then: one whose Bool is not found is not
read until it is found again, and compared then; one first read open with no load, its opening not seen, tells
`items.checksReset`), and each poll reads one byte for each chest; one gone from 0
to 1 is a check, with the map and the entry's `resets`. A chest whose Bool and `Bool64bitKey` entry both went up is
told once, and the bulk limit (64) holds for the container's checks and the chests' together. Chests are compared only
while Link plays or is in an event (`state::in_play`). A save loaded from the title writes its Bools after `save.load`,
before Link's update first runs, and a map's load may write them: from a load
until Link plays again, and while a map loads, their values are taken as they are, so a save loaded with a chest open
reports no check, and a value that changed then is told with `items.checksReset` (a tracker that read its places at the
load's reset reads them again). The watch turned on while Link plays is no load: its first poll, a game update later,
compares against the values taken then, so a chest opened in that update is told (turned on while he does not play, the
values that come are a load's). While Link reads as stopped otherwise (the pause menu, his update not seen for 250 ms),
nothing is read: a chest opened then is told once he plays. A chest the game resets gone back to 0 is only noted; a
lasting one back to 0 is a load's, as a lasting `Bool64bitKey` flag back to 0 is (a save loaded from the pause menu
reaches neither `save.load` nor the container, and its chest Bools change after its map's load, while Link plays):
that poll tells `items.checksReset` and no check. What the Progress pages or the Inventory change by an edit
(`items::note_edit`: a chest, a place, a song) is neither: the watch takes that one change as it is, once (waited for up to
10 polls in play, or until a map loads), and tells `items.checksReset` alone; the flag's next change is the player's. A save loaded from the pause menu that only opens chests the session
had shut (a later save) cannot be told from openings: each is told as a check, as its `Bool64bitKey` flags are.
`flags.placement` and `flags.placements` read a chest by that Bool too (`GameData::placement`): when it is read, it is
the answer whatever the chest's `Bool64bitKey` entry says. The watch runs when a mod subscribes to
`items.checked`, `items.checksReset`, or `items.granted`, or a running mod can grant items. A mod that only calls
`items.held` reads the inventory on demand. A tracker can read an initial placement snapshot, apply checked events
between snapshots, and refresh after `items.checksReset`.

The **Treasure Chest Shop**'s chests (`Obj_HrlCity_Shop_TBox_A_01`, each a placement of its own) keep no opened state:
their opening changes neither a `Bool64bitKey` entry nor an `IsTreasureBoxOpen` Bool, and the game sets the rooms anew
each round. The game sets `MiniGame_ChoiceTreasure_OpenedEitherBox` instead, for some ten frames, while the event the
chest started plays. The poll tells that flag going from 0 to 1 as a check of the event's starter
(`rewards::shop_chest_starter_key`: its placement id when its actor file is a shop chest's), with `resets: true`, at
every opening; `flags.placement` never reads it done. The flag's value is taken when the watch turns on, so an opening
before the first poll is told; in a poll that is a load's (`save.load` seen, its places not taken yet or taken by that
poll, or a load the flags say), the flag going up is the load's and is not told. A flag up in an event no shop chest
started tells nothing, and the log says so once.

## Grants

`grant(item, { count, key })` queues the grant; one grant a frame is given when the game can take one (`ready`: a save
loaded, Link in play, no event, nothing loading) and its mod runs. A pouch content is given through the event action
`OneShotAddOrRemovePouchContent` with the reason Script, as the Debug tab's Inventory page adds one; a song by its
`IsGet` flag; a dungeon item by its flags. `remove` takes through the same action with a negative count.
The pouch's count shows a give or a take only from its next update (a song's or a dungeon item's flag too), so what one
moved (the undo journal's count, what a stopped mod gives back) is not read straight after the action. The action says
what it moved at most: a give what the pouch's add was asked to add (its site's count) and the item it added, which is
a gift's when `rewards.gift` changed the name inside the action; a take what was held, at most what was asked. The
journal keeps that with the item's count as the game showed it then (`Journal::write_item`), and its next frame's pass
settles it to what the update shows moved: a pouch with room for one of five bombs counts one, two takes of one item
before the update (both read the same count) share what went, a take counts what it said as far as the count held
before allowed (a pickup in the same update changes none of it), a give of the item before the same update the rest
of what the count shows moved, and a change that moved nothing is dropped (a rupee goes to the wallet, whose count
is no pouch content's, and makes a full journal forget none of its writes). The count is read in an event too, so what
the event adds later is not counted. A take, and an undo's give back, move the item named: no `rewards.gift` in its
place. A bottle's give (the bottles' slots, which the pouch's remove does not empty) is not kept, nor one whose count is
not known.

A stopped mod's item undo is asked of the game the same way, and counted put back at the next frame when the count
shows all of it (else left, and logged); a take back takes what it asked, which was held. A game that answers "not
now" for 30 frames leaves it. Another change of the same item in that frame waits for the next one: an
older write of the mod's (so a grant and its remove both put back leave the pouch as it was), another mod's undo, or
a running mod's write still settling (30 frames at most, then the undo is left: a mod that writes the item every frame
would hold it up for ever). Mods stopped together are undone newest first across them. Takes back go in one frame
whatever their items; a give back waits for every newer undo, and a take back for newer gives back, so a bag goes back
before its contents and its contents before the bag is taken back. An undo the game took is counted at the next frame
even when a save was written in between. The undo that takes back a keyed grant's give queues the grant again for its
mod's next start (also when that save marked it saved), so a save after the stop never keeps a key as saved without its
item; unless a save was asked before the undo, which holds the item however late it is written (the game captures
its save at the request; given again, a load of it would have it twice): its grant is queued again only at the next
save asked, which captures the pouch without it, if that save never came. A save that comes with no request waiting
(the pause menu's Save; storage's `REQUEST_WAIT_NS`) holds every write made before its file closed, as a request then
would: a stop just before it keeps them (saved), and a load of it gives none of their grants again. Each save holds
only what was made before its own request or close (the journal numbers the saves asked): an earlier save committed
after a newer request does not hold what that request marked. A full journal
forgets no write whose count it still waits for.
A dungeon's small keys taken back are taken from its count ever got too, and given back add none to it.

The game has no answer for "no room": its add is reached and taken for every name it has pouch content of, whether or
not Link can hold more, and comes back with the add site's "added" while the count does not move (seen in the game:
bombs at the small bag's most, Deku Nuts or Sticks with no bag). Ammunition (`travel::AMMO_BAGS`: Deku Sticks, Deku
Nuts, Deku Seeds, bombs, Bombchus, arrows) is cut to the most Link can hold, which the add asks the game's own function
for (`items.pouchMax`, asked as the count is: the pouch manager and a name record): his largest bag's, none with no bag.
So `give_of` asks that most (`pouch_max`) beside the count before the action. At it, the action is not run and the give
is `Given::Full`, naming the ammunition with no room (`no_room`): the grant waits and is tried again every
`FULL_RETRY_FRAMES`, the log told once, with nothing reported and no window. Below it, the give's count is cut to what
fits, as the add cuts it, and so is the count its add reports (what `granted` says). The item the action adds is the one
the gift site will pick: `rewards::gift_instead`, the best gift (`GiftTable::best`) of the item with no giver (a give
has none) on the current map, when it gives another item; else its own, a gift of its own (a count) too. That item is
the one held to its most before the action, the grant's own ammunition or a gift's: at it, the give is `Given::Full`
naming it and the action is not run; below it, a gift's count is cut to what fits, in the journal and in `granted`. A
`Full` naming an item waits with no table asked (below): its most was read, so the game has it, while the grant's own
name may have no pouch content (a mod's token a gift turns into arrows); the log line names both. A gift's item other
than the one foreseen (a gift changed in the action), or the grant's own given where a gift's was foreseen, is given,
its count cut by its most read after the action (a gift's item's count read then too), which a take not shown yet makes
too low the same way. Three run as before, and ammunition with no room is then given with nothing added: the undo
journal's give back, a build with no `items.pouchMax`, and a count or a most the game does not answer. The count read
before the action is the one the game shows, which a change in the same frame may not show yet: one taken shows no room
for a while (tried again later), or less room than there is (the cut count, what `granted` and the journal say, is then
below what was added, and a stop takes back that); one added lets the action run and add none. Any other item the game
takes as it is (a second Boomerang adds nothing). Otherwise `Given::Full` names no item: an action that finished with no
add of the give's reached.

A give the action finished having added nothing (no add of its tag reached the pouch's add site) is `Given::Full` too,
naming no item, and is the game's answer for a name it has no pouch content of. The service tells no room from such a
name by the table (a `Full` naming an item is no room, its table not asked):
a running mod's content item, or a row of `PouchActorInfo` as the mods' layers serve it (`content.read`'s reader, read
on a thread of its own, `lsmod-pouch`, at most `POUCH_READS_MAX` names at once), is a full pouch, and the grant is tried
again after `FULL_RETRY_FRAMES`; a name with no row is dropped (`dropped`, a warning in the log). While the row is read
the grant waits `POUCH_ASK_FRAMES`. An answer is used only while the reader serves what it served when the name was
asked (the tables the layers made live, `Layers::published`, and `ContentReader::revision`, which a fake game's test
data counts): an answer is kept only when both were the same before and after its read. The reader keeps the files it
read by the same count, and keeps none read while another table was made live, so a table that came and went (the
same files again, the same fingerprint) is never taken for the one before. After a dev mode's reload or new test
data, the name is asked again, and a drop is decided only on the answer of what is served still.
Past `POUCH_ASKED_MAX` answers the answers read are let go. A name that cannot be told (no reader, the table not read,
no thread) waits as for a full pouch.

A grant is queued, then given (the game took it since its last save: a save loaded or the game's next start puts it
back to queued), then saved (the game saved after it: one with a key is kept so for ever, so the key stays known; one
without is dropped). Each grant belongs to the save slot whose playthrough was loaded when it was made. The queue is one
file per save tree, `longshot_mod_items.txt`, as each tree has slots of its own: a launcher profile's run
(`LONGSHOT_PROFILE`, the services' `launcher_profile`) keeps it in the profile's `saves/modstore/` (so when `--user` is
that saves folder too), a mod's own save profile (`"saves": "separate"`, `save.flags`) in `.profiles/<profile>/` of the
run's per-save store (that `modstore/`, or the user folder's), and a run with neither in the player's user folder, as
before. No other run reads that one: an older Longshot kept every profile's grants there, and its grants of no slot
would be given in whatever is played. The game's build record says so (`items_per_save_tree`, `game/features.txt`), and
the builder's sandboxes give a profile's start the user folder's file only for a game without it. It is written whole at a frame's end when it changed, one line a grant:
`<q|g|s> <slot> <count> <mod id> <item> <key>` (the module doc of `game/crates/api/src/services/items.rs` has the rest).

Windows 11 game runs confirmed that a mod's Boomerang grant arrived in play and stayed out of the same slot in
another launcher profile using the same user folder, both with and without AppContainer confinement. In a confined
portable-profile run set up by hand, a mod's separate save profile gave its unsaved grant again after restarting,
and a repeat request with the same key settled `known`. A second mod save profile received neither that grant nor
any old grants from the shared user folder's queue.

## Showing a grant

`items.grant`'s `show` asks the game's pickup window (the window over Link, with an item's picture and how many he
has) to show the item once it is given: the event action OneShotRequestOpenPickUpWindow
(`items.pickUpWindow`), which a chest's event runs once it has given its content. It is run over the same event the add
is (`items::item_event`): it reads only the name, through the pointer at `+0x20`, and writes the status.

The window takes one item at a time, and a request it takes while it shows one is dropped, not shown after. So the
service (`api::services::items`, `show_one`) keeps the windows waiting, oldest first (16 at most, each let go after `SHOW_WAIT_FRAMES` (1,800)
frames, at a map's load or when its mod no longer grants), and asks for one only when the window is free (`items::window_now`,
`Window::free`): its screen, found as the action finds it (the manager in `saves.screenMgrRef`'s holder, the slot the
save slots use too, its look-up `items.uiScreen` by the window's key), has no request waiting (`PICKUP_PENDING`), no wait left (`PICKUP_DELAY`) and its two show timers at 0 or
below (`PICKUP_SHOWING`; they run down below 0 after an item has shown), and only once the game has been in play, out
of a load and an event (`items::ready`), for `SHOW_SETTLE_FRAMES` (60) frames in a row while windows wait. The count
starts again whenever nothing waits or no window can be asked (no mod watching the items, or a build without the
window), so the frames of play before a load are never counted into its arrival; and with nothing waiting the game's
state is not read for the window at all. The action asks the window for
its own short wait before it shows the item, as the game's own pickups do.

Why the settling: a map's arrival reads as play, with no load and no event, for a few frames between the load's end and
the arrival's event. A request taken in those frames was counted down one frame, then the window stopped and stayed
stopped (its fields unchanged through later map changes) until the next save load; every later request waited behind
it. Seen in the game on 2026-12-08 with a bridge logger reading the window, the game's state and its arrival every few
frames: each arrival that stopped the window had the request in that gap, and each one that showed had it after the
arrival's event had ended. The 60 frames are a margin past that gap, not a measured bound.

What runs showed (build e0f3ccfa, 2026-12-07, Windows): a pickup Link makes goes through the same request with the
same wait, counted down by the window each frame, then the window shows and its timers run down for about two seconds. While
a map is being arrived in the window does not run: a request made then waits, and is shown once the arrival is over
(about 4 seconds after a teleport's start). A full wallet shows the game's own message instead of the window.

A map change while the window runs stops it: one left while it showed an item, or with a request waiting, keeps its
fields as they were through later map changes, until a request comes, which runs it again. Seen in the game on
2026-12-08 for the game's own pickups too: a rupee's window left part way stayed so for 16 seconds, and the next rupee
Link picked up was shown at once. Left with its timers above 0, the window would look busy for good,
so the service watches it while windows wait: one that looks busy with none of its fields changing for
`SHOW_STUCK_FRAMES` (30) frames of settled play is asked anyway (`show_one`'s `stuck`; asked with `items::show`'s `checked`, as a free one is). One that runs changes them
every frame. The request's own wait outlasts what is left of the timers, so the item is shown, not dropped.

A map's load lets go of the windows still waiting (`show_one`, while `state` reads loading): they were for the map
left, and the game's own window for a pickup cut off by a loading zone is not shown after either. Carried over, the
next map's arrival showed the one left behind before its own (three windows in a row for a test that gives two at each
arrival).

A window is for the moment its mod asked, so a grant given later shows none: one the game had no room for
(`Given::Full`, given once there is room), one put back to queued because a save was loaded or its playthrough saved
into another slot, one whose mod stopped before it was given, and one read back from the file at the game's next start
(`show` is not in the file). `show` is used up when the game takes the grant (`taken`), even when no window can be
queued for it. A mod's reload reads as a save loaded
(its undo puts flags back) and gives again every grant of it since the last save: with their windows, one test's mode
switch showed 18 in a row before that.

What drops the windows waiting: a load the game was seen to make drops them all, and the window's watch (the settling
and the stuck count) starts again; it is handled in the poll, before the frame's grant is given, so a window a mod asks
for in `storage.save.loaded` is the new playthrough's and is kept. A load only guessed from the flags (which a give
can cause too) drops only the windows whose grants went back to queued. A mod that stops, or no longer holds
`items.grant`, takes its windows with it, also when it was the last mod watching the items. A build without the
window's locations (`Features.show` false) queues none.

Windows in a row are each cut short by the next: the next is asked once the timers reach 0, while the last is still
on screen (its timers run on below 0), which is when the game's controller takes a request, so the game's own pickups
made in a row do the same. A batch of 20 green rupees showed 16 (the most that wait) in about 11 seconds.

## The rules' tables

Each rule kind is a table the API makes from every running mod's rules and publishes whole; the site's inline C calls a
host function `longshot-game` exports with the table's pointer, and reads none of its fields itself. While no rule of a
kind was ever set its sites cost one load.

### What a placement gives

When the game creates an actor that drops something (a pot, an enemy), it reads the drop's actor name from the
actor's placement (its parameter `Drop__DropActor`, or `Drop__OverwriteDropActor`) into the drop's record. The sites
`rewards.drop` and `rewards.dropOther` sit just after the two callers of that reader: a reward whose placement id is the
dropping actor's writes its item's name in place of the game's. So the reward is the item the drop is, its model and what
reaches the pouch. It applies to drops set up after the table is published, that is when the placement's actor is
created (its map loaded, or the actor coming back in range). A placement whose id cannot be read (no saved key) is never
matched.

A game chest's item is not its drop: writing the chest's drop record changes nothing. The chest makes the item it holds
from its own AI as its map is loaded: `OneShotActorHolderTryRequestCreateActorWithActorFileName` asks the chest's actor
holder to make an actor by the file name the node reads. The site `rewards.content` sits in that node's execute, just
after it stores the name's pointer in its frame (`CONTENT_NAME`) and before it asks the holder. The node is every
AI's, so only an owner that is a game chest counts: its actor file's name starts `Obj_TBox_` (`A_01` to `A_06`, their
`NoBake` kinds and the Lens of Truth's `GlassTruth`, in every dungeon and field map read; `Obj_TBoxPedestal_A_01` is a
pedestal, and a mod's copy of a chest has its own name, so neither is). A pot's or an enemy's request through the node
stays its own (their drops are `rewards.drop`'s). A reward whose placement id is that chest's (read whether or not the
save keeps the placement by its id, as a chest's record has the saved-by-id bit, bit 3 of its flags, clear) points
that cell at a text of the reward's item in the host's guest
memory, made when the rewards' table is, from one pool for the run (each name once, at most 1,024 names). The game then makes that item as the chest's own: its model in the chest, the get animation and
text, and what the item-get event gives. The node was found with a function-hit trace around a map's load: it ran once
for each chest, and never while idle. Seen in a run on build e0f3ccfa (2026-12-11, Windows): Kokiri Forest's small
chests in Mido's house and the Kokiri Sword's big chest showed and gave the reward; the unrewarded chest kept its own.
Inside the Deku Tree (the same day), its chests, a map's and a compass's with their own get events among them, showed and
gave theirs: an upgrade (the bigger Deku-nut bag, filling the bag as the game's own does), the Giant's Knife, the
Boomerang. A reward with no item model of its own, a song (`Item_Melody_SariaSong`), was learned (played on an ocarina
after), its get text the song's, while the chest showed a green rupee's model: the holder's fallback. A chest whose
reward names no actor of the game (a made-up name) has nothing to make and cannot be opened, so `rewards.add`
refuses such a placement reward (the rules service reads the game's actor table once, `songs::actor_names`, at the
first one: 2.5 ms for 8,363 actors in the run), and the chest keeps its own item. A mod's own items are not in that table (its content
is patched in as the game loads), so an item or actor a mod's content declared is accepted by its game name. The
game's own dungeon items (`Item_Dungeon_SmallKey`, `Item_Dungeon_Map`, `Item_Dungeon_Compass`) are actors: in a Kokiri
Forest chest they opened and were given, and the small key added to no dungeon's count there. Inside the Deku Tree,
a chest rewarded by place with it showed "You found a small key!" and the Deku Tree's count went from 0 to 1, no other
dungeon's moving: the game's key counts for the dungeon it is opened in.

In Mido's house, a mod's copy of the blue rupee (purple, worth seven) and of the Boomerang came out of chests with their
own models, get messages and descriptions. The game shows an item's description (`_GetCaption`) after its get message:
an item made with no description had none, and the chest's get box waited for it for ever, so content.item now gives
it the item's name. A copy is given as the game gives what it copies: the rupee as seven green rupees, the Boomerang
copy (no `slot`) as the Boomerang. The game's Boomerang chest opened after it showed the Boomerang and gave a blue rupee,
the game's own rule for an item Link has: a randomizer that gives one item twice meets it.

**What an event gives**: `rewards.gift`, in `OneShotAddOrRemovePouchContent`, turns the item an event action is about to
give, by name, map and giver's placement, into another; `rewards.giftCount`, later in the same action, gives the gift's
count. A giver's reward wins over a map's, a map's over one for any map. The giver is the action's owner's placement id
when the save keeps it by its id (an NPC whose own tree gives, as a shopkeeper), else the placement id of the actor that
started the event playing (`EVENT_STARTER` in the event manager's event, the event's own actor link, read whether or not
the save keeps the placement by it). A game chest's item-get event is one: its action runs in the game's
`PouchSystemActor` (an actor of no place) and its starter is the chest. Such a gift changes what reaches the pouch and
the event's item-get texts (below), not the model it holds up; the chest's reward by place (above) changes the item
itself.

**An event's get text**: an item-get event's message and caption are its item's labels in the item texts
(`ActorMsg/PouchContent`: `<item>_GetMessage`, `<item>_GetCaption`, and a second caption some events show), made from
the item's name the event keeps for its text. They are made before the event's action gives, on other threads (seen on
build e0f3ccfa, 2026-12-15: a chest's 0.6 s before its give, a shop's 1.7 s, an NPC's 0.2 s), so `rewards.gift`
cannot tell them. Two sites at the entry of the message's and the caption's label builders (`rewards.giftMessage`,
`rewards.giftCaption`) point the builder's name at the gift's item while an event plays (`rewards::text_name`): the
best gift for that name, its giver the event's starter (the give's giver in every event seen, a chest's, a shop's and
an NPC's: the action's owner had no placement), the map the current one, as `rewards::gift` decides. An event's labels of one name
follow the first one's decision for a second (`rewards::decided`): its message and its caption name one item even when
a mod's rules change between them, or their builders run on two workers at once (`rewards::decide` keeps the
first). The text is the gifts' own pool of names (`GiftTable::with_texts`, 1,024 names
beside the rewards by place's 1,024), never freed; the name's slot is the builder's caller's. Two more
sites, after each builder's lookup (`rewards.giftMessageFound`, `rewards.giftCaptionFound`), put the game's name back
in the slot whatever the lookup found (the caller may make another label from it, which a chain of gifts would
otherwise name twice), and give a label the gift's item has not the game's text back: the builder called again with
the game's name, its sites leaving that call's name alone. A second caption the item has not is its item-get message
instead: the second caption is the event's whole text, shown when a bottle content is caught again, where the first
caption is a line describing the item, and a label left missing holds the event. Seen on build e0f3ccfa (2026-12-15):
the Kokiri shop's shield given as an item with a name and no item-get texts showed the shield's texts; a second bug
caught, given as the fish, showed the fish's second caption, and given as the Boomerang, its message. Left alone: a gift
that keeps the game's text (`give.text: "keep"`), a gift of the same item (a count), a dungeon's item a chest was made
with or a gift of its kind (the event gives that name), and an item picked up from the ground, which plays a get
event of its own (its starter the item, named as the label's name) that no action gives through. `rewards::gift` logs
once when an event's give gave other than its texts said. The texts are decided before the give, so a few gives it
cannot foresee name the gift's item while giving the game's: an item name longer than the action's name buffer, a
dungeon's item by Longshot's name in place of a take (nothing given), and a chest's dungeon item asked of the event's
starter where the give asks of the action's owner. The give is right in each; only its text and that line differ,
and the line is said where the give settles (a dungeon's item at the count's site). Once a gift that names the texts
was published, the gifts' table stays up for the run (an empty one with no rule, `rewards::GIFT_TEXTS`), so a found
site runs even when the rule went between it and its label's entry; a found site writes back only a slot still holding
the gift's text. The model the event holds up stays the event's item's.

**A dungeon's item by Longshot's name** (`Item_Dungeon_SmallKey_ForestTemple`) as a chest's reward by place: no actor
has that name, so the chest makes the game's own item of the kind (`Item_Dungeon_<Map|Compass|BossKey|SmallKey>`, which
names no dungeon; `RewardTable::with_texts`), and the rules service hands the gifts' table those rewards, apart from
the gifts (`rewards::dungeon_places`: neither the gifts' bound of 1,024 nor their ranks reach them): the game's item,
given by that chest, is the named one. The game's item reaches its dungeon through one of four functions,
one a kind, each reading the scene's dungeon part (its flags' struct at +0x268, none outside a dungeon: the function
returns at once), and every way of getting a dungeon item ends in one: the event actions `OneShotDungeonGet*`, and the
pouch's add of the game's item. A chest's item-get event gives through the latter (seen on build e0f3ccfa, 2026-12-11:
Kokiri Forest's chests rewarded with the game's small key, map and compass showed them and their text, the log said
`granted 1 x Item_Dungeon_SmallKey (event)` and the others, and no dungeon's flags changed). So:

- `rewards.gift`'s rule, given the game's item of a kind by a game chest rewarded with a dungeon's item by Longshot's
  name of that kind (else the best gift of one for the game's item: a mod's own, with its `count` of small keys),
  leaves the event's name alone and keeps the item for `rewards.giftCount`'s rule, later in the same action, which has
  the action's count: when the action gives (a count of 1 or more; a remove is the game's), it gives that dungeon's
  `DungeonInfo` flags itself (`rewards::gift_count_with`, `items::give_dungeon`, on the hook's own thread: the game's
  Bool setter, and for small keys its Int adder, both of which queue the save's copy too), the gift's count of keys or
  the action's (a reward by place one). The action gives the game's item, a name it knows: one it does not know fails
  the action (its node's state 0xc0000000), and the event waits on it.
- Inside a dungeon, the game's item would count for that one too. The engine sites `rewards.dungeonSmallKey`,
  `rewards.dungeonMap`, `rewards.dungeonCompass` and `rewards.dungeonBossKey`, at the entry of each kind's function,
  hold (return at once) the one give of their kind (a key or more, a flag set) that follows such a give in the same
  event (its starter the same): the rule marks it, and the hold takes the mark. A key used at a door (-1), a give the
  rule made no give before (a gift of the game's key in place of another item, a dungeon the game has no flags of),
  and every other event, are the game's.
- Some chests' item-get events give the game's dungeon item without naming it (seen: the Deku Tree's big chests,
  `Obj_TBox_A_02`, its map's and its slingshot's: no pouch give was reported, the dungeon's own flag moved), so
  `rewards.gift` never sees them. The same sites, given a give of their kind (no mark) by an event whose starter is
  rewarded by place with a dungeon's item by Longshot's name of that kind, give that item themselves and hold the
  game's add.

Seen on Windows 11 (2026-12-11): Mido's house's four chests rewarded with the Forest Temple's small key, map, compass
and Boss Key showed the game's item and its text, and each of the Forest Temple's flags went from 0 to 1, no other
dungeon's moving; after a save, the game's Restart and the save's load, all four were still 1. Inside the Deku Tree, a
small chest rewarded with the Forest Temple's small key gave it by name (the pouch's give reported) and took its keys
from 1 to 2, the Deku Tree's staying at 0. Its big chests gave without a name: before the sites gave by place, its
map's chest set the Deku Tree's map and its slingshot's chest added a key to the Deku Tree, the Forest Temple getting
nothing; since, they gave the Forest Temple's map and small key (0 to 1 each), the Deku Tree's staying at 0. The
compass and the Boss Key inside another dungeon were not run.

A gift of a dungeon's item by Longshot's name a mod adds itself (`where.gives`) may replace any item an event gives
(#3924): in place of the game's item of its kind, as above; in place of another item, `rewards.gift`'s rule writes the
game's item of the kind into the action's name buffer (as any gift's name, within the buffer's capacity) and keeps the
event's own name, and `rewards.giftCount`'s rule gives the named dungeon's flags, the gift's `count` of small keys or
one (never the action's count: ten bombs are not ten keys), and hands the action a count of one, whose add of the
game's item is held inside another dungeon as above. The action reads its name between the two sites, so
`rewards.gift` writes the game's item only for a give it knows gives: it reads the action's count from the action's
node first, as the count's site loads it (`[x19 + 0x30]`, the pointer's low two bits a tag, then its first word; x19 is
the node from the action's entry to both sites, on build e0f3ccfa), and the named dungeon must be one the game has
flags of. A take (a count below 1), a count it cannot read, or a dungeon the game has no flags of is not written: the
action reads its own name throughout, and nothing is given or held. If the later count rules out the give, the context is missing
or the item cannot be given, the original name is restored only while the buffer still holds the replacement.
The count mismatch is logged once. For `items.grant`, the undo journal keeps the named dungeon item and the
amount added. The grant queue keeps the original request. A dungeon item has no pickup window.
Once a dungeon's item was a gift, the gifts' table stays published (empty
with no rule), so `rewards.giftCount` finishes a give `rewards.gift` wrote even when its rule went between the sites.
A drop keeps its own item. A dungeon's item by Longshot's name of a dungeon the player's game has no `DungeonInfo` flag of (a typo,
as `Item_Dungeon_SmallKey_ForestTempl`) is refused when it is added (`items::dungeon_known`), once the game's data is
there to ask; one added before that is checked again when the chest asks for its item (`rewards::content`), and the
chest keeps its own item. A reward by place of a dungeon's item is a game chest's alone (`Obj_TBox_...`, as the
chest's request): another placement rewarded so starts its events as the game's. A chest gives the dungeon's item it
was made with, when its map loaded (`rewards::content` keeps it by the chest's placement, `LOADED`), whatever the rules
are by the time it is opened: a reward removed or replaced in between changes the chest once it is made again (the map
loaded again), and a reward added in between leaves it its own item until then. Once a reward by place of a dungeon's
item has been published in a run, the rewards' and the gifts' tables are never taken down (with no rule, empty, which
the sites read and leave alone), so a chest made while its rule was being removed, on another thread, is
still seen and given.

### What a shop asks

The sites `rules.price` and `rules.priceOther` are after the price reader of a shopkeeper's offers' set-up (its two
walks): the entry's price is taken from the table by its item, the host's map and the shopkeeper's placement. A shop
already open keeps its prices until it sets its offers up again.

### What a bottle is filled with

`rules.bottle` is in `OneShotPushToEmptyBottle`, before the pouch's fill: the content's number (w2) is replaced from the
table. A cow's milk is such a fill. The numbers are the pouch's own, asked of its name lookup for each rule's two names
when the table is made (once a save is loaded); a name it does not know leaves the rule out, and the log says so.

### Rupee gains

`rules.rupees` is in the pouch's add, where it is about to add rupees to the wallet (w28 the amount, w24 the reason's
number): the amount is multiplied by every matching rule's scale (`where.reason` keyed by the reason), rounded to the
nearest whole one (halves up), at least 0. An amount of 0 or less (spending) is the game's.

## What a game run has to confirm

These cases still need in-game verification:

- A chest's item fires one `granted` with the right reason; a pot fires a check with `resets: true`. (A chest opened
  firing one check with its map and id, a save loaded from the title reporting no old chest, one loaded from the pause
  menu with fewer chests open telling a reset and no check, and a game over's Try Again (which saves and reloads the
  map, the flags kept) telling nothing, were seen in game runs.)
- Loading a pre-grant save within the same session gives the grant again, and loading a save made after the grant
  leaves it saved. Slot deletion, starting a new game in a used slot, and copying a save also need a game run.
- Grant queues stay separate on Linux and Steam Deck, with and without confinement, and when the Longshot Launcher
  starts a portable profile. A confined profile start of an older game still writes the user folder's queue.
- A reward changes a pot's or an enemy's drop, its model and what reaches the pouch; an event's gift and its count
  change. A chest that appears (on a switch or a room cleared) shows and gives its reward by place. A dungeon's
  compass or Boss Key by Longshot's name in a chest inside another dungeon.
- A shop's price set is the one shown and the one paid: seen in the Kokiri shop on Linux (#3783), two mods' prices in
  it, one by the offer's item (its actor's name, `Shop_Weapon_Shield_Deku`) and one by the map: each shown as the shop
  shows a changed price and paid, the item's winning over the map's. Other shops, a price by `giver`, and a price
  added while the shop is open still need a run.
- For event rewards (#3924), check a regular shop sale inside another dungeon if one is available. Check undo
  by disabling the mod by hand before saving. Automated Windows runs covered a business scrub inside another
  dungeon, a non-shop NPC, and undo after a scripted fault stopped the mod. The scrub sale charged once and
  the Forest Temple key survived a reload. Scripted grants also covered multiple keys, a map, a compass and
  a Boss Key. Removing a nut took one nut and gave no key. The Kakariko rooftop event has a separate Heart
  Piece step that still runs after its other reward is replaced.
- A cow's milk is replaced by a bottle rule's content.
- A rupee rule scales gains of its reason, and the wallet's size still holds a scaled gain.
