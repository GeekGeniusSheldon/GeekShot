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
| The sites | `items.pouchAdd`, `items.pouchAdded`, `save.load`, `rewards.drop`, `rewards.dropOther`, `rewards.gift`, `rewards.giftCount`, `rules.rupees`, `rules.bottle`, `rules.price`, `rules.priceOther` in `game/sites/sites.toml` |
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

A checked place (a chest opened, a heart taken) is a `Bool64bitKey` flag named by the placement's id. The game's setter
was not found, so each poll compares the container with its copy from the last: a flag gone from 0 to 1 is a check. A
save loaded puts the flags back as that save had them: a lasting flag going from 1 to 0, or the container replaced,
says so, and the next poll starts again from the save's flags. The watch runs when a mod subscribes to
`items.checked`, `items.checksReset`, or `items.granted`, or a running mod can grant items. A mod that only calls
`items.held` reads the inventory on demand. A tracker can read an initial placement snapshot, apply checked events
between snapshots, and refresh after `items.checksReset`.

## Grants

`grant(item, { count, key })` queues the grant; one grant a frame is given when the game can take one (`ready`: a save
loaded, Link in play, no event, nothing loading) and its mod runs. A pouch content is given through the event action
`OneShotAddOrRemovePouchContent` with the reason Script, as the Debug tab's Inventory page adds one; a song by its
`IsGet` flag; a dungeon item by its flags. `remove` takes through the same action with a negative count.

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

When the game creates an actor that drops something (a chest, a pot, an enemy), it reads the drop's actor name from the
actor's placement (its parameter `Drop__DropActor`, or `Drop__OverwriteDropActor`) into the drop's record. The sites
`rewards.drop` and `rewards.dropOther` sit just after the two callers of that reader: a reward whose placement id is the
dropping actor's writes its item's name in place of the game's. So the reward is the item the drop is, its model and what
reaches the pouch. It applies to drops set up after the table is published, that is when the placement's actor is
created (its map loaded, or the actor coming back in range). A placement whose id cannot be read (no saved key) is never
matched.

**What an event gives**: `rewards.gift`, in `OneShotAddOrRemovePouchContent`, turns the item an event action is about to
give, by name, map and giver's placement, into another; `rewards.giftCount`, later in the same action, gives the gift's
count. A giver's reward wins over a map's, a map's over one for any map.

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

- A chest opened fires one check with its map and id, and its item one `granted` with the right reason; a pot fires a
  check with `resets: true`; a save loaded reports no old checks.
- Loading a pre-grant save within the same session gives the grant again, and loading a save made after the grant
  leaves it saved. Slot deletion, starting a new game in a used slot, and copying a save also need a game run.
- Grant queues stay separate on Linux and Steam Deck, with and without confinement, and when the Longshot Launcher
  starts a portable profile. A confined profile start of an older game still writes the user folder's queue.
- A reward changes a chest's item, its model and what reaches the pouch; an event's gift and its count change.
- A shop's price set is the one shown and the one paid.
- A cow's milk is replaced by a bottle rule's content.
- A rupee rule scales gains of its reason, and the wallet's size still holds a scaled gain.
