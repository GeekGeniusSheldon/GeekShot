# Rules

A **data rule** changes something the game does on its own threads, where no script may run (the spec's 8.2): the
damage a hit does, and what a placement (a chest) gives. A rule is a value, set ahead of time: the game applies it itself, in C, at every hit it
matches, and no code of your mod runs then. This is how a mod changes a hot path: never a callback per hit.

```ts
import { damageTaken, damageDealt } from "longshot/rules";

damageTaken.add({ scale: 0.5 });                                                // Link takes half
damageDealt.add({ scale: 2, where: { sourceKind: "player" } });                 // and deals double
damageDealt.add({ scale: 0.5, where: { target: "Enemy_Octorok" } });           // Octoroks take half
const cap = damageTaken.add({ max: 8, where: { damage: { min: 9 } } });         // no hit above two hearts
cap.remove();                                                                   // ...until it is removed
```

Rules need the permission `state.write` (they change the game, so the manifest says `multiplayer = "all"` or
`"host"`), and `has("rules.damageTaken.add")` says whether this game build has them. The [damage-tuner](examples/damage-tuner) example sets its rules from its declared
settings.

## The two sides

| | Its hits | Where the game applies it |
|---|---|---|
| `rules.damageTaken` | Link's: every hit that lowers his life | where the game writes his life; a `last` rule (the Debug tab's Damage taken is one) after the others, and heart protection after them all |
| `rules.damageDealt` | every other actor's: an enemy, a boss, a character with health | the same place, for that actor |

Each has one function, `add(rule)`, which returns a `Rule`. A `Rule` is a handle: `remove()` takes it out (it returns
false when it was already removed), and so does the end of a `using` block. Both sides and `rules.actorLife` share one pool: a mod has at most 512
of these rules at once, the mods together 1,024.

## A rule

| Field | | |
|---|---|---|
| `scale` | 0 to 1000 | multiplies the hit (0.5 halves it, 0 makes it nothing) |
| `add` | -1000 to 1000 quarter hearts | added after the scales (negative takes off) |
| `min`, `max` | 0 to 1000 quarter hearts | the hit is at least `min` and at most `max` |
| `where.target` | an actor's type | only hits on that type (`Enemy_Octorok`; the types `longshot/actors` shows). Link is `Player`. Its type, not its `file`: a rule is applied where the game writes a life, which has the actor's life component and not the actor, so actors that share life parameters (`NpcCommon`) are told apart by none |
| `where.sourceKind` | `"player"` or `"other"` | only hits Link deals, or only the others (read from the game's code, **not confirmed by a run yet**: [docs/dev/reference/actors.md](../dev/reference/actors.md)) |
| `where.source` | `{ type?, owner? }` | only hits from that source, by type: `type` what hit (a projectile, or the attacker itself for a blow), `owner` who threw or shot it ([below](#who-dealt-a-hit-wheresource)) |
| `where.damage` | `{ min?, max? }` | only hits of that size, the game's own, before any rule changed them |
| `last` | `true` | a last rule: it takes the hit the other rules made ([below](#how-rules-combine)) |

Every field may be left out, and every field of `where` given must hold for a hit to be changed. A rule is checked when
it is added: a value out of range is an `ArgumentError`, and so is a field the API does not have. Rules are data only:
nothing in a rule is called.

## Who dealt a hit: `where.source`

```ts
import { damageDealt, damageTaken } from "longshot/rules";

damageTaken.add({ scale: 0.5, where: { source: { owner: "Enemy_Octorok" } } });   // whatever an Octorok hits Link with
damageDealt.add({ scale: 2, where: { source: { type: "Player" } } });              // Link's own blows, not his arrows
```

The game keeps, for each hit, the actor that hit and links a projectile to the actor that made it. `source.type` is the
first: the rock, the arrow, the bomb, or the attacker itself when it struck. `source.owner` is the second: who threw or
shot it (an Octorok for its rock, Link for his arrow), and for a blow the attacker itself. Both are types, as
`ActorInfo.type` names them (`Player` for Link; a projectile with no health is named by its actor file). A hit with no
source the game names (a fall, a trap that is not an actor, the scenery) never matches a rule with `source`. The same
two are `actors.damaged`'s `sourceType` and `ownerType`, with their keys ([actors](actors.md#events)), so a mod can
see what to name. Read from the game's own links at each hit, **not confirmed by a run yet**
([docs/dev/reference/actors.md](../dev/reference/actors.md#who-dealt-a-hit)). The
[rock-guard](examples/rock-guard) example halves whatever an Octorok hits Link with.

## How rules combine

The rules of every running mod that match a hit apply together, always the same way:

1. **Scale**: the hit is multiplied by every matching rule's `scale`, in the mods' load order, then the order each mod
   added them (multiplying is the same in any order; the order is written down so that nothing depends on luck), and
   rounded to the nearest quarter heart (a half rounds up: a quarter-heart hit halved still hurts).
2. **Add**: every matching `add` is added.
3. **Clamp**: the hit is at least the largest `min` and at most the smallest `max`; when the two cross, the `max`
   wins. A hit is never below 0: a rule never heals.
4. The life written is the life before minus that hit, at least 0 and at most the actor's maximum.

Then the **last rules** (`last: true`) that match take the hit steps 1 to 3 made (the game's, when no other rule
matched) through the same steps among themselves, and step 4 writes it. Damage taken is one: a last rule of
`rules.damageTaken` with its `scale` (0.5 rounds up: Half of a hit another rule halved is a quarter), so the other mods'
rules always come first. Link's last rules also apply at the game's other write of his life (where the game takes off a
hit of its own reckoning, not the damage's write: [docs/dev/reference/actors.md](../dev/reference/actors.md)), the hit
there being what that write takes off; the other rules are the damage's write's alone.

A write that does not lower a life (a heal) is never changed, nor a hit of 0 (the game lowering a life that is above its
maximum to it). A rule that matches nothing changes nothing.

## When a rule applies

A rule added (or removed) during a frame reaches the game at that frame's serial point, after `update` and the writes:
the hits of the next frame see it. A mod that stops takes its rules with it from the next frame. While no mod has a
rule, the place costs a compare at each life write (the game writes every actor's life each frame) and a load more at
one that lowers a life.

## Testing rules

The fake game deals hits as the game does: `game.damage({ target, hit, sourceKind, source, owner })` applies the rules
the game was last given and writes the life (`target` is `"Player"` for Link, or an actor a test placed with
`game.setActor`; `source` the key of what hit and `owner` who threw it, left out: the source itself).
`game.rules` is that table, `game.rulesPublished` how many times it changed.

```js
"Link takes half from the next frame": async (game, assert) => {
  game.enterMap("test-field").setPlayer({ life: 12, maxLife: 12 });
  await game.frames(1);
  assert.deepEqual(game.damage({ hit: 4 }), { life: 10, hit: 2 });
},
```

## An actor's health at spawn: `actorLife`

`actorLife.add({ scale?, add?, min?, max?, where?: { target?, map?, placement? } })` changes the **maximum life** the game gives an actor
when it sets it up (as it is created, and when the game resets its health); its life follows, so one that starts at full
health starts at the new maximum, and one its placement gives less keeps it (held to the new maximum). The rules
combine as the damage rules do ([How rules combine](#how-rules-combine)), the result at least 1. Link is never changed
(his health is his save's). A rule applies to actors made after it reaches the game: re-enter the map for the ones
there now, or set theirs with `setLife` of [longshot/actors](actors.md#writes).

```js
import { actorLife } from "longshot/rules";
actorLife.add({ scale: 2, where: { target: "Enemy_Octorok" } });   // Octoroks with twice the health
actorLife.add({ scale: 3, where: { placement: "00a1b2c3d4e5f607" } });   // one actor, by its placement
actorLife.add({ add: 8, where: { map: "HyruleField_Child" } });          // two hearts more, in one map
```

`where.placement` is one actor, by its placement's id (16 hex digits, as `read.placements` and `items.checked` give it);
an actor whose placement the save does not keep by id matches no such rule. `where.map` is the map the host has as the
actor is set up, as `state().map` names it; while a map loads it is the map being loaded (the same map for a reload),
and when the game has not said which, map rules wait for the load's end. Both are **Preview**: read from the game's code, not
confirmed by a run yet.

In the fake game, `game.spawnMaxLife(type, maxLife, { map?, placement? })` is the maximum an actor of that type gets now
(in that map, of that placement). Where the game sets
it, and how sure that is: [docs/dev/reference/actors.md](../dev/reference/actors.md#an-actors-life-at-spawn).

## Rewards

`rules.rewards` says what a placement gives, for randomizers: a chest's item, by the place's `location`, as
`items.checked` names it (`map/id`; the id alone works too, and the map is not compared: the placement id names the
place).

```ts
import { rewards } from "longshot/rules";

rewards.add({ where: { location: "KokiriForest/00a1b2c3d4e5f607" }, give: { item: "Item_Bomb" } });
```

| | |
|---|---|
| What changes | the item actor the game makes for the placement, as if the map had named that item: a game chest's item (an `Obj_TBox_` actor: its model in the chest, the get animation and text, and what reaches the pouch; a mod's own copy of a chest is not one, its `Drop__DropActor` is the mod's to set), a pot's or an enemy's drop (its model, and what reaches the pouch). One of it: the count is the item's own (a bundle item gives several; `give.count` is for an event's give, below) |
| When | as the placement's actor is created and makes its item or sets up its drop (a chest makes its item as its map is loaded): a reward reaches the game at the frame's serial point, and applies to the items made after that. A chest already there keeps its item until its map is loaded again, so a mod adds its rewards at its start, before Link enters the map |
| Who | several mods at once, each place one mod's: the first reward takes the shared claim `items.rewards` for the mod, beside the other mods that hold it, and the last one removed gives it back. A reward at a place another running mod's reward has (the same `location`; for an event's give, the same `gives`, `map` and `giver`) is refused with ClaimError naming both mods and the place. A mod that lists `items.rewards` in its manifest's `claims` (a randomizer) holds it alone: another mod's reward is refused while it runs (one already sharing it adds no more), and it is kept from loading beside another that lists it; turned on while other running mods share the claim, it is not loaded until they give it back (they stop, or remove their last reward), then starts by itself |
| Limits | `state.write`; at most 4,096 rewards a mod, the mods together 4,096, of them at most 1,024 events' gives (`where.gives`; LimitError past them); a later reward of the mod's own for the same place wins; a drop whose place the save does not keep by id (a drop nothing remembers) is never matched |

**What an event gives** (an NPC's gift, a minigame's prize, a song taught, a shop's or a business scrub's sale) is a
reward too, by the item the game would give instead of a place:

```ts
rewards.add({ where: { gives: "Item_Melody_SariaSong", map: "LostWoods" }, give: { item: "Item_Hookshot" } });
rewards.add({ where: { gives: "Item_Bottle_Empty", giver: "00a1b2c3d4e5f607" }, give: { item: "Item_Bomb" } });
```

It applies where the event's action gives the item, each time it does: the new item reaches the pouch (its category
follows), and the event's item-get message and caption are the new item's own (its `_GetMessage` and `_GetCaption`
texts; a mod's content item writes them, [content](content.md#items)), while the model the event holds up stays the
game's. Each text the new item has not is the game's, but for a second caption: some events show one in place of the
caption, as their whole text (a bottle content caught again), and when the new item has none, its item-get message shows
there, else the game's second caption. `give.text: "keep"` keeps the game's message and caption:

```ts
rewards.add({ where: { gives: "Item_WeirdEgg" }, give: { item: "Item_Boomerang", text: "keep" } });
```

The texts follow the gift the event's starter matches (a chest, a shopkeeper, an NPC: the giver an event's give
matches in every event run so far), as the give does. `give.count` (1 to 999) is how many an event's give gives, in
place of the event's own count (**Preview**: not confirmed by a run yet):

```ts
rewards.add({ where: { gives: "Item_Bomb", map: "KokiriForest_Child" }, give: { item: "Item_Bomb", count: 5 } });
```

A chest's reward that has no item model of its own (a song) is still given (the song learned), with its own get
text, while the chest shows a green rupee's model.

A placement's item must be an actor of the game (its actor table) or an item or actor a mod's content declared, by
its game name (`Obj_M37444242_Rupee7`), or a dungeon's item by Longshot's name (below): a chest given one the game
cannot make has nothing in it and stays shut, so `add` refuses any other with an ArgumentError.

A dungeon's small key, map, compass or Boss Key goes in any chest by Longshot's name of it, which says the dungeon,
and counts for that dungeon wherever the chest is:

```ts
rewards.add({ where: { location: "<a chest in Kokiri Forest>" }, give: { item: "Item_Dungeon_SmallKey_ForestTemple" } });
```

No actor has that name, so the chest makes the game's own item of the kind (`Item_Dungeon_SmallKey`): it shows the
key and its text. When it gives it, the Forest Temple's count goes up, and no other dungeon's, inside a dungeon or
out. `items.granted` reports both: the game's item through the pouch (`Item_Dungeon_SmallKey`, reason `event`, which
counts for no dungeon) and the named one (reason `event`). The game's own item alone (`Item_Dungeon_SmallKey` as a
reward) counts for the dungeon the player is in when it is given, and outside one for none. A dungeon's item by
Longshot's name is a chest's reward: a pot's or an enemy's drop keeps its own item. A chest's reward of one wins over
any gift naming the chest.

An event reward (`where.gives`) can also become a named dungeon item. Automated Windows runs covered shop
and scrub sales, an NPC gift, and scripted grants of keys, a map, a compass and a Boss Key. A separate step
in the event can still give another reward. For example, replacing the rooftop gift in Kakariko left its
separate Heart Piece step intact.

This example replaces the Kokiri shop's shield with a Forest Temple key.

```ts
// (the Kokiri shop's Deku Shield: a sale gives it as Weapon_Shield_Deku)
rewards.add({ where: { gives: "Weapon_Shield_Deku", map: "KokiriForest_Child" }, give: { item: "Item_Dungeon_SmallKey_ForestTemple" } });
```

The event gives the game's own item of the kind (`Item_Dungeon_SmallKey`) in place of its own, and the named
dungeon's: its `count` of small keys, else one (a map, compass or Boss Key is one, whatever the `count`). In place of the game's own item of the kind
(`gives: "Item_Dungeon_SmallKey"`), no `count` gives the event's own count; in place of any other item, one, never
the event's count (ten bombs give one key, not ten), and the event gives one of the game's item. The named dungeon gets the keys.
Suppressing the current dungeon's credit depends on the next dungeon update following the gift without another
reward action intervening. An intervening action on another thread can clear that protection in a simulated
sequence. This has not been observed in play. An event that takes the item keeps its original behavior.

`where.gives` is the item as the event names it, which is not always the
name a chest or `items.grant` uses: a shop sells its Deku Shield as `Weapon_Shield_Deku` (an `items.granted` listener
shows the name, `reason: "bought"`).

A name of a dungeon the game has no flags of (a typo, as `Item_Dungeon_SmallKey_ForestTempl`) is an ArgumentError;
added before the game has loaded its data, the chest keeps its own item instead, and an event gives its own. A chest
gives what it was made with when its map loaded: a reward removed, replaced or added while the chest is there changes
it the next time the map loads.

A placement always gives one of its item, so a `count` on a placement's reward is an ArgumentError: give a bundle item
(one the game counts as several) for more. `map` narrows it to one map, `giver` to one
giver's placement id: an NPC whose own tree gives (a shopkeeper), else the actor that started the event that gives (a
game chest's item-get event: but a chest's reward is its `location`'s, which changes the item it shows too). An event
whose starter has no placement matches no giver. A giver's reward wins over a map's, a map's over one for any map. Cows' milk (poured into
a bottle, not given) is `rules.bottles`' ([below](#bottles)); a shop's price is `rules.prices`' ([below](#prices)).

**Several mods' rewards.** A campaign's chests, its minigames' prizes and a quest's gifts may each be a mod of their
own: their rewards make one table, so long as no two take the same place. A place is the mod's whose `add` came first;
another mod's `add` for it is refused (ClaimError naming both), never merged or settled by a rule. Two mods that add one
place as they start are a conflict to fix, not to rely on: which `add` comes first follows the load order. Places of
different reach are not a clash: one mod's give of an item in a map and another's of that item in any map both hold,
the map's winning there (as below), whatever the order. A randomizer, which needs every place, lists `items.rewards` in
its `claims` to hold them alone. Turned on in the Mods tab while other running mods hold places, it is not loaded (its
page names the claim and those mods) and starts by itself once they give the claim back.

Each `add` returns a `Rule`, removed as the damage rules are. In the fake game, `game.dropFor(location, item)` is what
a placement whose own drop is `item` gives now (the rewards of the last frame's table), `game.giftFor(item, { map,
giver })` what an event's give of `item` gives, `game.giftCountFor(item, { map, giver }, count)` how many, and
`game.rewards` the drops' table.
The [chest-swap](examples/chest-swap) example gives two chests other items. Where the game sets up a drop, and
how sure each part is: [docs/dev/reference/items.md](../dev/reference/items.md#what-a-placement-gives).

## Prices

`rules.prices` says what a shop asks for an offer, by the item offered, the map and the shopkeeper's placement:

```ts
import { prices } from "longshot/rules";

prices.add({ where: { item: "Shop_Weapon_Shield_Deku" }, price: 1 });                        // a Deku Shield for 1 rupee
prices.add({ where: { map: "KokiriForest_Child" }, price: 0 });                              // everything free in one map
prices.add({ where: { item: "Shop_DekuStick", giver: "00a1b2c3d4e5f607" }, price: 25 });     // one shopkeeper's Deku Sticks
```

| | |
|---|---|
| What changes | the price of each offer the rule's `where` matches (0 to 999 rupees), in place of the game's, where the game reads the offer's price as it sets the shop's offers up |
| When | from the frame after `add` (the prices reach the game at the frame's serial point); a shop already open keeps its prices until it sets its offers up again |
| Which | `where` needs one field at least, and every field given must hold: `item` the offer's item by its actor's name (the Kokiri shop's Deku Shield is `Shop_Weapon_Shield_Deku`, not the `Weapon_Shield_Deku` its sale gives), `map` the map as `state().map` names it (`KokiriForest_Child`), `giver` the shopkeeper's placement id. A name no offer has is taken and matches nothing. A rule naming the shopkeeper wins over one naming the item, which wins over one naming the map only; among equals the later |
| Who | several mods at once, each `where` one mod's: the first price takes the shared claim `items.prices` for the mod, beside the other mods that hold it, and the last one removed gives it back. A price with the same `where` as another running mod's is refused with ClaimError naming both mods; a mod that lists `items.prices` in its manifest's `claims` holds it alone (as `items.rewards`' declarer above). At most 4,096 prices a mod, the mods together 4,096; `state.write` |

**Preview**: confirmed by one run so far (Linux, the Kokiri shop): two mods' prices, one by the offer's item and one
by the map, each shown by the shop beside the game's own (40, then 1) and paid, the item's winning over the map's. Other
shops and a price by `giver` are still a run's to check. In the fake game, `game.priceFor(item, { map, giver }, price)` is what an offer of `item` whose own
price is `price` asks now. Where the game reads a price: [docs/dev/reference/items.md](../dev/reference/items.md#what-a-shop-asks).

## Scales

Three amounts the game works out on its own threads are multiplied by a mod's `scale`: what a pickup heals, what a fall
does, and how many rupees a gain adds.

```ts
import { falls, heals, rupees } from "longshot/rules";

heals.add({ scale: 2 });                                     // recovery hearts and magic jars restore twice as much
falls.add({ scale: 0 });                                     // falls do no damage
rupees.add({ scale: 3, where: { reason: "pickedUp" } });     // rupees picked up count three times
```

| | Its amount | `scale` |
|---|---|---|
| `rules.heals` | a pickup's heal, as the game works it out when Link takes a recovery heart or a magic jar | 0 to 100 |
| `rules.falls` | a fall's damage, before it is dealt (the damage rules apply to the hit after) | 0 to 100 |
| `rules.rupees` | the rupees a gain adds to the wallet; `where.reason` (an `ItemReason`, as `items.granted` names it) keeps it to gains of that reason. Spending is never changed | 0 to 10 |

The scales of every running mod's matching rules multiply together, and the amount is rounded to the nearest whole one
(a half up), at least 0. Each `add` returns a `Rule`, removed as the others are; heals, falls and rupees share one pool:
a mod has at most 256 of these rules at once, the mods together 256, and they need `state.write`. All three are **Preview**: read from the game's code, not confirmed by a run yet
(whether a heart's heal and a jar's are the same place, whether the wallet's size still holds a scaled gain). In the
fake game, `game.scaleFor(kind, value, { reason })` is what the rules make of an amount (`kind` `"heals"`, `"falls"` or
`"rupees"`). Where the game works each out: [docs/dev/reference/actors.md](../dev/reference/actors.md#heals-and-falls)
and [items.md](../dev/reference/items.md#rupee-gains).

## Bottles

`rules.bottles` says what an event fills an empty bottle with: a cow's milk, and the other contents poured into an empty
bottle (an item given is a reward's, [above](#rewards)).

```ts
import { bottles } from "longshot/rules";

bottles.add({ where: { gives: "Item_Bottle_Milk" }, give: { item: "Item_Bottle_RedPotion" } });   // milk swapped
```

Both are contents by their names. The game's own pouch turns each name into its number when the rules reach it (at a
frame's serial point, once a save is loaded): a name it does not know leaves the rule out, and the log says so. A later
rule for the same content wins, across mods too; at most 256 a mod, the mods together 256; `state.write`. **Preview**: read from the game's code,
not confirmed by a run yet. In the fake game, `game.bottleFor(content)` is what a bottle the game would fill with
`content` is filled with now. Where the game fills one: [docs/dev/reference/items.md](../dev/reference/items.md#what-a-bottle-is-filled-with).

## Skips

`rules.skips` skips one-shot events (cutscenes) by the event's name, as the Skip title screen mod's Skip opening skips the
opening (its two events, `Opening_Introduction` and `Opening_LoadingKokiriForest`), for randomizers and speedrun mods:

```ts
import { skips } from "longshot/rules";

skips.add({ event: "Opening_Introduction" });
```

| | |
|---|---|
| What changes | while the latest event a sequence asked for is one a mod skips, none of its timelines start and the event's script is told it was skipped: it takes its own branch for a skip (what the player's skip would set, where it would leave Link) |
| When | from the frame after `add` (the skips reach the game at the frame's serial point); an event is armed by its request, and the arm goes at the next request of another name or once no event plays |
| Who | any mod with `state.write`; several mods' skips add up; at most 256 a mod, the mods together 256 |
| Not safe for | an event with no branch for a skip: the game may wait for a timeline that never starts. Skip only events a run has shown to end cleanly, and log the names: the game's log says each time an event a mod skips is asked for |

In the fake game, `game.requestEvent(name)` answers `"skipped"` or `"played"` by the skips of the last frame's table,
and `game.skips` lists them. Where the sites are and what a run has to confirm:
[docs/dev/reference/hooks.md](../dev/reference/hooks.md) (the opening sites).

## Rules at hook sites: `rules.toml`

Beside the named rules above, a mod can put rules on the game's hook sites itself: a fixed list of templates
(`set`, `scale`, `add`, `min`, `max`, `or`, `and`, `when`, `keep`, `capture`, `answer`) over a site's arguments and
fields, run natively at every hit, reading values the mod's script publishes. Declare the values in `mod.toml`, put the
rules in `rules.toml` beside it (or set them from the script with `hooks.setRules(text)`), and publish the values from
the script:

```toml
snapshot = { fov = "f32" }
permissions = ["hooks.change"]
```

```toml
format = 1

[[rule]]
site  = "camera.lens"
scale = "angle"
by    = "snapshot.fov"
```

```ts
import { publish } from "longshot/hooks";
publish({ fov: 1.2 });          // every hit from now on, on any thread
```

A rule needs the tier of what it reaches: `hooks.observe` to capture a site's arguments (read with
`hooks.captures(name)` at the next frame), `hooks.change` to change them, `hooks.unsafe` for a field through a pointer, a
string, or a site of your own. `Longshot.exe mod check` checks each rule against its site and your snapshot. The format
in full: [hooks.md](../dev/reference/hooks.md#rules).

A site of your own (a `[[site]]` of your `sites.toml`, [unsafe.md](unsafe.md#your-own-hook-sites-sitestoml-and-longshothooks))
is named as `sites.toml` names it, and its arguments as its `args` do:

```toml
format = 1

[[rule]]
site = "linkModel"                     # your sites.toml's [[site]] name = "linkModel", args = ["w1:u32:model"]
when = { arg = "model", eq = 3 }
set  = "model"
by   = 7
```

The rule runs in the game's code on whatever thread reaches the site, at once: on a worker site, where a listener hears
the hit only at the next frame, a rule changes the value before the game reads it. It runs after your site's listeners
(they hear the game's values), and has the last word on the site's arguments. A worker site's rules change registers and
fields, never the site's answer; `answer` is for a serial site whose form reads one (`branch`, `allow`, or one that can
return), and is the site's only when none of its listeners answered. A rule at a site the build left out ("Waits for a
build", "Not available for your game version") stops your mod's start with why, as does one at a data rule or a
`[[function]]`. A name your `sites.toml` has is your site's, as for `hooks.listen`, even when one of the game's sites
has it too.

## Not yet

- The time of day's speed, Link's speed and the magic a use costs: their places are not found yet.
- Rules for other things come as their places are found, each as a value the game applies.

## Limits

Each pool is shared by the kinds in its row: the rules of one mod, and of every mod together. Past either, `add` is a
LimitError.

| Pool | Kinds | A mod | The mods together |
|---|---|---|---|
| Life | `damageTaken`, `damageDealt`, `actorLife` | 512 | 1,024 |
| Scales | `heals`, `falls`, `rupees` | 256 | 256 |
| Skips | `skips` | 256 | 256 |
| Bottles | `bottles` | 256 | 256 |
| Rewards | `rewards` | 4,096 | 4,096 (of them 1,024 events' gives) |
| Prices | `prices` | 4,096 | 4,096 |
