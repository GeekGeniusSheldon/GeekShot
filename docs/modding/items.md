# Items: checks, items and grants

The module `longshot/items` tells a mod when Link checks a place and when an item reaches his inventory, and lets a
mod give him items. It is what a tracker, a randomizer's client or a multiworld (Archipelago) client is built on. The
reference is [longshot/items](reference.md#longshotitems); how the game does it underneath is
[docs/dev/reference/items.md](../dev/reference/items.md).

> **Preview.** Windows game runs confirmed that a mod can give an item in play, that its grant stays within its
> profile, and that an unsaved grant is given again after restarting in the same save profile.
> The developer reference lists [what a game run still has to confirm](../dev/reference/items.md#what-a-game-run-has-to-confirm).

## Two events: a check, and an item

```ts
import { checked, granted } from "longshot/items";
import * as log from "longshot/log";

checked.on((e) => log.info(`checked ${e.location}`));          // a chest opened, a heart taken
granted.on((e) => log.info(`got ${e.count} x ${e.item} (${e.reason})`));
```

Each event is a value with `on(listener)`, as `update` is, and returns a subscription (`off()`).

A **check** and an **item** are different things (the spec's 8.2): opening a chest is a check, and its item is a grant.
In a multiworld, a chest may hold another player's item, so the check comes without a local item; and an item sent by
another player arrives without a check. Keep them apart. What a chest itself holds is set with a reward
(`rules.rewards` of `longshot/rules`, [Rules](rules.md#rewards)), by the same `location` the check names.

Both need `items.read`, and fire after `update` at the frame's serial point, once for each check and each item, in the
order the game made them. The game adds items on its own threads; they are told at the next frame.
While a mod listens to `checked`, `checksReset` or `granted`, or a running mod holds `items.grant`, the game compares
the save's whole list of places, and each chest's own switch, every frame: listen only while the mod needs the
events.

When the game takes the save's places anew (a save loaded, the list replaced, the watch on again after no mod kept it on), no `checked` is told for them:
`checksReset` (`{ frame }`) says so, and a tracker reads its places again (`flags.placements`). Each `granted` says
whether the item belongs to the playthrough now loaded (`currentSave`), or to a load not yet applied to the mod's save
data (`pendingPlaythroughId`, the `playthroughId` that `storage.save.loaded` should carry; two loads in one frame announce
only the last, so an id no `loaded` matched belongs to an older playthrough).

### Names are the game's own

| What | Named by | Example |
|---|---|---|
| An item | the game's actor name of it: every one your game has is in its `items` list ([`Longshot.exe mod data`](tools.md#data)) | `Item_Bomb`, `Item_Melody_SariaSong` (a song) |
| A place (a check) | `map/id`: the map Link was in (as `state().map` of `longshot/game`) and the placement's 64-bit id, 16 hex digits | `InsideTheDekuTree/00a1b2c3d4e5f607` |
| A reason | why an item reached the pouch, in the API's own words, plus `learned` for a song | `pickedUp`, `bought`, `borrowed`, `event`, `script`... |

The ids are stable: the same chest has the same id in every save and every session. For which chest is which, a tracker
reads [`longshot/progress`](progress.md): `catalogue()` gives each line (a chest, a Piece of Heart, a Gold Skulltula...)
its `placements`, these same ids: match a check's `id` (not its `location`, which has the map before it) against them,
and `text(line.id)` is the line's name. For a place no line has, [`content.read`](content.md#reading-the-games-data)
names the map (`read.mapName`) and the actor (`read.actorName`), each `null` when the game has no name for it (show
the map's or the actor's own name then), and `read.placements` gives a placement's `name` (its `Name` in the map's file)
where it has one.

### What counts

- **Checks**: anything whose done state the save keeps by its placement: chests, heart containers, pieces of heart and
  other collectibles. Places the game sets back by itself (pots, grass, some enemies) come with `resets: true`: they are
  no lasting check, and most mods skip them. A chest is told by its own switch, which its opening sets
  (`IsTreasureBoxOpen.<its id, in decimal>`: [flag names](flag-names.md#chests-and-gold-skulltulas)).
- **The Treasure Chest Shop**: its chests keep no done state (the game sets the rooms anew each round), so each chest
  opened is a `checked` of that chest with `resets: true`, at every opening, and `flags.placement` never reads it done.
- **A save loaded** tells `checksReset`, and no check for the places that save already had done, with one exception.
  From the title, the game writes the save's chests a little after the load's `checksReset`: another `checksReset` is
  told then, for a tracker to read its places again (a map's load that sets a chest is told the same way). A save
  loaded from the pause menu shows no load to the game's watch, only what it changes. When it puts back a lasting
  check the session had made (a chest with `resets: false` shut again, or such a place undone), `checksReset` is told
  and no check; a chest the game sets back by itself (`resets: true`) shutting says nothing. The exception: when it
  only has more places done than the session (a later save), nothing is put back, and each of those places is told as
  a check, as if Link had just made it (past 64 in one frame, `checksReset` instead).
- **Items**: everything that goes into Link's pouch (items, ammunition, masks, pieces of heart, Gold Skulltula tokens)
  and songs (`reason: "learned"`).
- **Not items here**: rupees, hearts and heart containers (`player.state()` has them; `player.set` writes them: [writes](writes.md#heart-containers)).
- **Dungeon items** are named `Item_Dungeon_<Map|Compass|BossKey|SmallKey>_<dungeon>` (the game's DungeonInfo flags;
  your game's are in its `items` list): `grant`, `held` and `remove` take them.

### Reading the inventory

`held(item)` says how many Link holds now (1 or 0 for a song), or `null` when the game cannot say (the title
screen). It asks the game at the call, so ask it in `update` or an item event, not every frame for a long list.

## Assigning masks and the Lens of Truth

D-pad Up uses the `"accessory"` equipment slot at either age. Ask about the actor when the player chooses it.
`equipmentEligible` needs `items.read` and returns `null` when the game cannot check. The write requires
`state.write` and checks eligibility again.

```ts
import { equipmentEligible, setEquipment } from "longshot/items";

function assignHeadgear(actor: string) {
  return equipmentEligible("accessory", actor) === true && setEquipment("accessory", actor);
}
```

- Use `Armor_GlassTruth` for the Lens. Link must have it in his pouch.
- Use the mask's equipment name, such as `Armor_Child_Mask_Keaton`. A carried mask qualifies under either pouch
  spelling. A mask also qualifies if its acquisition flag is set or the Happy Mask Shop quest shows that Link
  borrowed it. The full selection opens after the last payment. A pending loan alone does not count.
  For a mask outside the pouch, either source can confirm an unlock. If neither does, the check returns
  `false` when both sources are readable and `null` when either is unavailable or the shop step is unknown.
- Assignment leaves the shop's loan in the pouch. It cannot give Link a mask to sell, repay the shop or unlock
  the next loan. `held` still reports the actual inventory.

Use `equipmentWorn("accessory")` to read whether the assigned item is active, `setEquipmentWorn("accessory", on)`
to switch it on or off, and `clearEquipment("accessory")` to clear the assignment. On older builds the eligibility
check can reject the Lens or a mask outside the pouch. Leave the current assignment alone when that happens.

## Giving items

Queued rewards wait while the game is saving. A delay of five seconds or more is reported in the log.

```ts
import { grant } from "longshot/items";

// needs "items.grant" in mod.toml's permissions, and "multiplayer": "all" or "host"
const result = await grant("Item_Bomb", { count: 5, key: "ap-item-42" });   // "given" once it arrived, or "known"
void grant("Item_Melody_SariaSong");                                        // one, with no key: no need to wait
void grant("Obj_Rupee_Red", { show: true });                                // the game's pickup window shows it
```

`grant(item, options)` answers with a **Promise** that settles when the grant is done: `"given"` once the item has
reached Link (at the frame after its `granted`), `"known"` at once when a grant with this key was made before, and
`"dropped"` when the game has no pouch content of that name (its table read and no row of it: one that cannot be read
keeps it waiting). Ammunition with no room in its bag keeps it waiting, the Promise too. It takes
an options record, `{ count, key, show }` ([GrantOptions](reference.md#grantoptions-record)):
each may be left out (one, no key, no window), and so may the record. `count` is 1 to 999; a `key` is 1 to 200 bytes. A name that
is not an item's name is `UnknownNameError`; a count or key out of range `ArgumentError`; a full queue (65,536 grants)
`LimitError`. An item a mod's [content module](content.md) added is named by its id, `"owner/name:Rupee7"`, or
`":Rupee7"` for the mod's own (its game name, `Obj_M37444242_Rupee7`, works too); `held` takes the same.

- The grant **waits in the mod's queue** and is given at the next frame where the game can take an item: in play, not
  in a cutscene, not loading, with no save awaiting publication. One is given a frame.
- The queue is **kept on the PC**, beside the saves it is for, so a crash or a quit does not lose a grant: the next
  session gives it. Its file, `longshot_mod_items.txt`, is in one of three places:
  - a launcher profile's run: the profile's `saves/modstore/`;
  - a mod's own save profile (`"saves": "separate"`): `.profiles/<its folder>/` of that run's `modstore/` (the launcher
    profile's `saves/modstore/`, or the user folder's `modstore/` without one);
  - a run with neither: the user folder.

  Each launcher profile, and each save profile of a mod's own, has a queue of its own: a grant made in one is never
  given in another's saves.
- **A key makes a grant once only**, within the queue it is in (one launcher profile's, one save profile's). With a
  key, a second `grant` with the same key does nothing and settles `known`, in this session and later ones. Keys from
  before Longshot kept a queue per profile are in the user folder's file, which a profile's run no longer reads: such a
  key is not known there, and a grant with it is given once more. A multiworld client uses the server's item index (or the sender and the location) as
  the key, and can then grant everything the server sends after a reconnect without counting.
- **Saves and loads.** Delivery pauses while a save is pending. Longshot waits for confirmation that the
  matching write was published before marking its rewards saved. A discarded write leaves them pending.
  Keep the profile's modstore folder with its saves when copying or restoring a backup.
- Replay considers the earliest eligible grant first. A grant waiting for room can be overtaken.
  The same key prevents another request in that slot, but a load can replay a reward absent from the file.
- When it arrives, `granted` fires with `mod` (your id) and `key`, `reason: "script"` (`learned` for a song):

```ts
granted.on((e) => {
  if (e.mod === "mooki/ap-client") log.info(`received ${e.item} (${e.key})`);
});
```

- **`show: true` asks for the game's own pickup window** once the item is given: the window over Link with the item's
  picture and how many he has now, as when he picks one up (a rupee given this way shows the wallet's new count). It is
  best effort: the item is given whether or not its window shows.
  - The game shows one at a time: each waits until the window shows nothing, and until the game has been in play, out
    of a load and an event (a cutscene, a map's arrival), for 60 frames in a row since the first window waiting was
    queued (about a second at 60 frames a second); then the game's own short wait before it appears. The waits are counted in frames, so they last longer at a lower frame rate.
  - At most 16 windows wait; one more is not shown (the log says so once). A window that waited 1,800 frames for its
    turn is let go, and so are the windows not shown yet at a map's load (as the game's own window for a pickup cut off
    by a loading zone) and those of a mod that stops.
  - None shows for a song or a dungeon item (flags, which the window has no picture for), a grant that waited for room,
    one given again (a save loaded, the game's next start: the window is not kept in the queue's file, and a window is
    for the moment you asked), or on a game build Longshot cannot find the window in (its locations absent).
  - Windows in a row are each cut short by the next, as the game's own pickups made in a row are.
  - In the fake game, `game.pickUpWindows` lists the windows shown (`{ item, frame }`).
- `pending()` says how many of your grants wait.
- `remove(item, { count })` takes items from Link at the call (count 1 to 999, one when left out; a song by unlearning
  it), in play only: elsewhere it takes nothing and returns `false`. Nothing is queued, a load does not give it back,
  and `granted` does not report it.
- A name the game does not have is dropped when its turn comes, with a line in the log: one with no row in the
  game's `PouchActorInfo` as the mods leave it (a mod's content item counts as the game's). The row is read when
  the game takes nothing of a grant (its answer kept for the name), so the grant waits a few frames for it.
  Only a table that was read and has no row drops it: when `PouchActorInfo` cannot be read, the grant waits as for a
  full pouch, its Promise too. A dev mode's reload of a mod's files reads the row again.
  A name that is no item's name at all (a wrong character, over 63 bytes) is `UnknownNameError` at the call.
- **No room.** Link holds as much ammunition (Deku Sticks, Deku Nuts, Deku Seeds, bombs, Bombchus, arrows) as the
  largest bag for it that he has holds, and none with no bag. A grant of ammunition the bag has no room for adds none: the
  grant then waits in the queue and is tried again some seconds later (the log says so once), and `granted` fires
  when there is room and it is given. With room for fewer than it asks, it adds what fits and is given, as the game's
  own pickups. Anything else the game takes as it is, as its own pickups: a second Boomerang adds nothing and is given.
  A gift (`rules.rewards`'s `gift`) that gives ammunition in place of the grant's item is held to that ammunition's
  room the same way: with none, the grant waits, and the log names the gift's ammunition (`no room for
  Item_Arrow_Normal (given for 1 Item_ApToken)`), whether or not the game has the grant's own name.
- A mod keeps at most 16,384 distinct grant keys across its save slots. A key known in several slots counts once.
  A grant that would add a new key past the limit is `LimitError`, and the log says so.

A grant waiting from an earlier session (the queue is kept on the PC) has no Promise in this one: `granted` with your
`key` tells when it arrives. A mod that stops leaves its Promises pending; its grants still wait in the queue.

A grant normally belongs to the slot loaded when it was requested. It is given only while that slot is the one
played, so a multiworld mod's items follow the save they were sent to: loading another slot leaves them waiting
(`pending()` counts only what the slot played now would be given), and loading theirs again gives them. A grant asked
with no slot loaded (the title screen, a new game not saved yet) is given in whatever is played, and takes the slot of
the next load or save; if it is still waiting and that slot knows its key for the mod already, it settles `known` and
is dropped (one already given takes the slot, and the slot's other row of that key goes). Keys are known per mod and
slot. After a save is loaded, nothing is given until the game has said which slot it was (half a second at most).

What happens to a slot's grants follows its playthrough:

- **Deleted, or a new game made or saved over it**: the old playthrough's keys are forgotten there (a key sent again
  is given to the new one), and its grants still waiting go to no slot, so they reach whatever is played next.
- **The played game saved into another slot** (a copy): the keys it knows, and the grants given since its last save,
  go with it to that slot; the slot it came from keeps its own, and is given again what its file does not have.
  A reward requested in this playthrough and still waiting for its first delivery moves to the destination
  when the save succeeds, even if requested before the save began. This includes requests made in a new game
  before its first save. A request still waiting when the game closes stays queued. It remains pending until delivered and
  included in a later save. Retries, requests restored from the journal and requests from a stopped
  mod stay with the source slot.
  Returning to the title or loading another playthrough before publication leaves these requests in the source slot.
- **A queue from before grants had slots**: its saved keys are known in every slot, so nothing granted before is
  granted twice in any of them.

These follow what the game tells of its save files (Preview: a slot deleted, a new game and a copy are not yet
checked in the game).

## In the fake game

| Call | What it does |
|---|---|
| `game.checkPlace(id, { map, resets })` | Link checks a place (`id`: 16 hex digits; the map is the current one unless given) |
| `game.takeItem(item, count, reason)` | An item reaches the inventory by the game's doing (`reason` default `pickedUp`) |
| `game.setHeld(item, count)` | What `held` reads, with no event |
| `game.setNoRoom(item, none)` | The pouch's add of the item is never reached (`none` false: reached again): a grant of it waits while the game has the name, as for a name the game's add does not take. The pouch also takes none of a name the `PouchActorInfo` of `game.contentData` has no row of, as the game's; without that table it takes every name. For ammunition with no room, as the game's bags hold it, use `game.setMost` |
| `game.setMost(item, most)` | The most Link holds of the item, as a bag holds its ammunition (`null` or left out: no most): an add past it adds what fits, none when he holds that many, as the game's |
| `game.saveGame(slot)`, `game.loadSlot(slot)`, `game.reload()` | The game saves (the grants given so far are in the save); a save is loaded (grants given since the last save wait again) |
| `game.grants` | The mod's grants as the game's queue keeps them: `{ item, count, key, state }`, `state` `"queued"`, `"given"` or `"saved"` |

Each is reported at the next frame, as in the game; a queued grant is given after a frame's events, in play only, one
a frame, its `granted` comes the frame after, and its Promise settles `given` the frame after that. See the examples
[item-tracker](examples/item-tracker) and [check-gift](examples/check-gift).
