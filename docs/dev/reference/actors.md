# Actors

How `longshot/actors` and the actor parts of `longshot/rules` work inside the game: how Longshot sees the game's
actors, what it reads of them, how a mod's writes, lit bombs, answers, attachments and spawns reach the game, and
where the damage, life and scale rules apply. What a mod sees is in the modding docs:
[Actors](../../modding/actors.md) and [Rules](../../modding/rules.md). Everything here was
read from the lifted code of one game build (e0f3ccfa); each feature is offered only where its locations resolve.

| What | Where |
|---|---|
| The API: the list, events, writes, lights, answers, attach, spawn and despawn | `game/crates/api/src/services/actors.rs` |
| The list, its poll and its events; the reads | `game/crates/game-core/src/actors.rs`, `game/crates/game-core/src/actors/list.rs` |
| The fields read and written | `game/crates/game-core/src/layout/actors.rs` |
| The writes and the lights | `game/crates/game-core/src/actors/writes.rs`, `game/crates/game-core/src/actors/lights.rs` |
| The answers to behaviour-tree queries | `game/crates/game-core/src/queries.rs`, `game/crates/game-core/src/layout/queries.rs` |
| Attaching | `game/crates/game-core/src/attach.rs`, `game/crates/game-core/src/layout/attach.rs` |
| Spawning and despawning | `game/crates/game-core/src/spawn.rs` |
| The rules: damage, life at spawn, heals, falls, rupees | `game/crates/game-core/src/rules.rs`, `game/crates/game-core/src/layout/rules.rs` |
| The sites | `actors.update`, `actors.write`, `actors.bind`, `actors.lights`, `actors.answers.*`, `rules.*` in `game/sites/sites.toml` |
| The checks | `cargo test -p game-core`, `cargo test -p api` (game-free: the tables, the slots, the rules' arithmetic) |

## The list

Every actor Link meets is a GameActor (the class the game registers by that name; Link is one too), and each frame the
game calls one GameActor method per actor (f_82c3d740) on its job threads. The site `actors.update`, at that method's
entry, records each actor in a lock-free set and calls nothing else. At the acquire phase the main thread's `poll` turns
the set into the list (at most 1,024 actors):

- an actor seen for the first time is **spawned**;
- one not seen for 3 frames that saw actors (`GONE_FRAMES`), or whose class is no longer GameActor, is **removed**;
- one whose life went from above 0 to 0 **died**;
- another actor at a known address (other components, another type or file, or dead and alive again) is the old one
  removed and a new one spawned, with a new generation.

The game's own creation and deletion of actors were not found as sites, so spawned and removed are what the frames
show: an actor the game stops updating (frozen out of range) is removed, and spawns again when it is updated. The events
fire once the list is whole: removed, spawned, died, then the liftables' changes. An actor's handle is its list's
(slot, generation). Nothing runs while nothing watches: the site is off and nothing is read.

Reads are bounded and checked (a name a word, a position finite and within 1e6 m, a rotation a rotation, every pointer
8-aligned), since a deleted or half-built actor's memory may be read: never a crash, at worst a value a frame late.

### The actors' other fields

Each field is where the game's own event queries read it (`layout/actors.rs`). From the actor:

| Field | Where | Found by |
|---|---|---|
| type | the life component's resource name ("Player", "Enemy_Octorok"); with no life component, the actor file's name | QueryActorLife's reads |
| file | the actor file's name at +0x260 ("Obj_Pot_A_01"), read again only when its pointer changes | what a spawn asks for |
| position | three floats at +0x31c, metres | |
| rotation | a 3x3 by rows at +0x328; forward (+z) the third column | QueryActorGetForwardDir |
| scale | three floats at +0x34c | ExecuteActorChangeScale |
| serial | a u32 at +0x458, never reused | |
| life, maximum | the life component (components +0x2b8): pointers at +0x1c10 and +0x1c18 to parameters whose int at +8 is the value, in quarter hearts | QueryActorLife |
| velocity | the main rigid body's (components +0x50, +0x20, +0x190), its +0xe0 | QueryPhysicsGetActorVelocity |
| ground | the character controller's state record, 0 at its +0x10 on the ground | QueryPhysicsCctIsOnGround |
| shown | the model controller's (components +0x260) byte +0xe5 | OneShotSetModelVisible |
| lift, lifter | the liftable component (components +0x2c0): state at +0x2c, valid while bit 0 of +0x28 is set; the lifter a checked link at +0xc0 | QueryLiftableGetLifterLink |
| target | the target component (components +0x418), slot 0, while its state byte is 2 | the game's target queries |
| action | the BSA component (components +0x188): its slot 0's record's verb (one verb stands for an inner one at +0x4c) | |

A checked link is the game's own guard against a reused actor: the serial of the actor it was set to, then an actor
link, which names that actor only while it still has that serial (f_8039ad80). An actor link names an actor through a
handle object whose +0x48 must still be the id and whose +0x40 is the actor, in a state other than 7 to 11 (being torn
down).

### Lifting and throwing

The liftable component's state numbers are mapped to Longshot's: 2 lifting, 3 carried, 6 thrown, 7 fell, 4 putting
down, 5 put down, 8 putting away, 9 put away; any other number is free. A change between polls is the `lifted`,
`thrown` and `dropped` events. A bomb put back in the bag is not deleted: the game hides it (`shown` false, put away)
and keeps it to use again.

## Writes

A write is never made from the main thread: the actor's update runs on the game's job threads through the acquire
phase, so a store from there would race it. The main thread queues the frame's writes (at most 256) and publishes them
as one table, `actors.writes`; the site `actors.write`, at the entry of GameActor's per-frame method, finds the actor
in it and makes the write on the thread about to update it, before anything of that frame's update.

- life: the life parameter, by compare-and-swap (as the game writes it), held to the maximum;
- position, rotation, velocity: the character controller's own methods (its vtable +0xe8, +0x110, +0x78); an actor
  without a controller has its main rigid body's transform or velocity set instead;
- shown: the model controller's byte and its change bit 0x800, as OneShotSetModelVisible sets them;
- a hit: a one-shot internal hit (type 9) registered with the life component's internal damage calculator, which the
  life apply later in the update makes, with the game's own death processing.

A write not taken within 3 frames (`WRITE_FRAMES`: the actor frozen or gone) is dropped. Each pending write has a
ticket, `(epoch << 2) | state`, taken by compare-and-swap, so a site holding an older table never takes a write the main
thread has handed on or dropped, and two sites never take one.

## Bombs

Writing a bomb's Shootable component froze its logic. `light(bomb)` instead answers its behaviour tree's
QueryShootableGetState with 2 (lit) for 4 frames (`LIGHT_FRAMES`), so the tree lights the fuse itself and the
countdown and the blast are the game's. The lit actors are a table, `actors.lights` (at most 64); the inline site
`actors.lights`, at the query's store of its answer, answers 2 for an actor in it and the game's own answer for every
other. With nothing published the site is one relaxed load. How long a fuse has left is not read: its likeliest place
(the bomb's chemical burn count) is not confirmed to be the fuse.

## Answers

`actors.answer` answers a question an actor's behaviour tree asks the game, in place of the game's answer, for the
actors its filter names. Each query has a table (at most 256 answers), built whole by the main thread and published
with one exchange; the site of each, an inline table rule just before the query stores its answer, finds the node's
actor (node +8, +8, +0x1f0) and answers the mod's value, the game's for every other actor. No mod code runs on the
game's thread: the table holds what the mods answered at the frame's serial point.

| Query | Function | What the game reads | Site |
|---|---|---|---|
| `isDead`, QueryDeathIsDead | f_808541b0 | the death component's (components +0x1c0) flags +0x20: dead when `flags & 0xe` and `flags & 0x6000 != 0x2000`. An actor with no death component never reaches the store: not answered | `actors.answers.isDead` |
| `isThrown`, QueryLiftableIsThrownState | f_82a6b220 | the liftable active and its state 6. Without a liftable component the output stays false: not answered | `actors.answers.isThrown` |
| `isPutAway`, QueryLiftableIsPutState | f_82a6aeb0 | active and state 8 or 9, through the shared setter on every path (an actor without a liftable too: 0) | `actors.answers.isPutAway` |

Not answered, and why: QueryActorLife sets three outputs through shared setters and works its ratio out again, so no
one store is its answer; QueryLiftableIsBindState stores false itself but answers true through the shared setter on
another path, so one site cannot answer both ways; QueryIsPlayerChild reads a game flag, not its actor.

## Attaching

`actors.attach(child, parent, bone, ...)` uses the game's own model bind, as the behaviour-tree action
OneShotModelBindSetModelBind (f_829108c0) makes it from the child's tree. What was read (`layout/attach.rs`, not run
beyond the one bind below):

- an actor's ModelBind component is components +0x18 (its class's vtable stored by its constructor f_83b3d8a0; a
  subclass is not taken). It keeps the parent as an actor link at +0x70, the bone's name in a buffer at +0x88, the bind
  type at +0x1a0, flags at +0x1a4 and the offset from the bone as a 3x4 matrix at +0x40. Its per-frame calc (vtable
  +0xf8, f_83b3dea0) resolves the bone by name once and gives the child's transform as the bone's world matrix times
  the offset;
- the action builds a request on its stack and hands it to the bind's set, which clears any old bind first;
- the bind types (the request's +0x38) map to Longshot's modes: the bone's position and rotation; position and the turn
  about up only; position only; position and the parent model's rotation; position, rotation and scale; position and
  scale.

Every call is made at the child's own update (the site `actors.bind`, at GameActor's per-frame method, after
`actors.write`), on the thread about to update it. The main thread fills a slot (64 in all) and publishes a table of
asks and clears, a clear before a bind of the same child; the child's update takes a slot by compare-and-swap, calls
the game and stores made or ended. Each slot's state carries a generation, so an old table entry takes nothing of a new
ask. A bind or clear not taken in 30 frames is given up. The bone name is 1 to 63 printable bytes.

Not offered: a bind to several bones (type 5, a list of sub-binds at +0x1a8/+0x1b0: no action of the game builds one,
only an actor's resource data), and a physics joint between two actors (the game's joint needs a heap that lives as long
as it, and what the world does when one of its bodies is deleted was not read). When the game carries a pot it also sets
the pot's own lift state; attach does not.

One game run has made a bind: a pot in Link's hand bone `Weapon_R`, which the game bound, and in the same frame the pot
died (damage not Link's), dropped a rupee and was removed.

## Spawning

`actors.spawn`, `actors.remove` and `actors.despawn` use the spawner taken from
[#68](https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/68) (co-op, whose two-game runs proved the calls): the same
routines in the same order with the same arguments.

- The create request: the game loads `Pack/Actor/<name>.pack` and makes the actor over the next frames. The request's
  state (the low 16 bits of its first word): 3 made, then taken; 4 given up; 5 and 6 failed.
- A request whose actor is not taken yet is cancelled: found in the queue of pending creates and freed, else its actor
  deleted. A request not made in 20 s is cancelled.
- A taken actor is placed once, with the engine's transform setter, and removed with the generic delete only while it
  is still the one made (its number and file name as at the take, its state 3 or 4).

Every call into the game is made from Link's own update, on the worker that updates him; the main thread only fills a
slot (64, every user's together) and flips its state, with release and acquire on each side. The gate, read there:

- **closed**: no save played, a save loading, a scene change, or the play clock not ticked since it was read or since it
  jumped: what was asked or made is removed at once, and nothing new is asked;
- **held**: the play clock stood 2.5 s (a menu, a pause), an event plays, or there is no event manager: nothing is
  asked, taken, placed or removed;
- **active**: everything else.

On another build, or with a routine missing, nothing is offered. The feature tests spawn a pot and an Octorok in the
game.

## The rules

Each kind of rule is a table published whole for an inline data rule of the lifted code: the site's C tests the table's
pointer and calls the host function for it (`hos_rules_life`, `hos_rules_spawn_max`, ...), which runs the rule in
`game_core::rules`. Never a script on a game thread.

### Who dealt a hit

The damage site `rules.lifeHit` is just before the damage's compare-and-swap of an actor's life (the new life in w12).
A write that lowers a life reaches the rules with the life component, the life loaded, the life the game is about to
write and the hit. The same function's other compare-and-swap (`player.lifeWrite`: `add w12, w11, w10`, the life plus
a change of the game's own reckoning) is not the damage's write: the mods' rules never ran there, and only Link's last
rules (`last`, Damage taken's) do, in the core's engine callback (`game_core::rules::life_last`, over the published table
read with its reader count). Which of the two a hit goes through is said in the log, the first 32 at each
(`damage: Link's life <old> -> <new> at <site>`); not yet seen in a run. Who hit is read there, only when a rule names it or the hits are watched:

- the source: the life component's external damage calculator's last attacker, an actor link at +0x238 (filled before
  the write): a projectile, or the attacker for a blow;
- its owner: the source's Shootable component's creator link (+0x70), else its own creator link (+0x438, what
  QueryActorGetCreatorLink reads), else the source itself;
- the source kind: bit 0 of the life component's +0x1370, set before the write when the hit came from Link (the apply
  copies it to +0x18b8, which QueryGetLastInternalDamageIsDamagedFromPlayer reads).

Addresses go with their serials, so a source names the actor only while it is the same one. The source kind is read
from the code and not confirmed by a run yet. The damage watch (`actors.damaged`) publishes the table even with no rule,
and notes each hit after the rules in a ring the main thread takes at the acquire phase.

How the rules combine for one hit: the rules of the hit's side whose `where` all hold; the hit multiplied by every
`scale` in order and rounded to the nearest quarter heart; every `add` added; clamped to the largest `min` and the
smallest `max` and never below 0; the life written is the life loaded less that hit, within 0 and the maximum. A write
that does not lower the life, and a hit of 0, are never changed.

### An actor's life at spawn

The sites `rules.lifeInitMax` and `rules.lifeInit` are in the function that sets a life component's maximum and life
from the actor's data, at its creation and its reset: the first, as it stores the maximum (w8), rules it; the second
holds the life that follows to it. Link's component is synced with his save and never reaches either store; he is left
out besides. Read from the code; the feature tests are its only runs.

### Heals and falls

The scale rules (an amount multiplied by every matching rule's scale, rounded to the nearest whole one, halves up, at
least 0; 0 and a negative amount are the game's):

| Rule | Site | Where |
|---|---|---|
| heals | `rules.heal` | a pickup's heal just worked out (its unit amount times the count, w8), before it is stored |
| falls | `rules.fall` | a fall's damage just loaded (w8), before it is stored in the damage dealt |
| rupees | `rules.rupees` | the pouch's add about to add rupees to the wallet (w28 the amount, w24 the reason's number) |

## What a game run has to confirm

- Whether the game freezes far actors, and how far: such an actor is removed and spawned again with a new key.
- The fields marked read from the code (`lifter`, `target`, `action`, velocity, ground) on a few actors.
- `sourceKind`: a hit by Link is `player`, one by an enemy or a fall `other`; the source and owner of an arrow.
- Writes: a life, a position and `shown` set on an Octorok hold, and a scripted hit kills it the game's way.
- A lit bomb lights, counts down and blows up; an answered `isDead` changes what its tree does, and nothing else.
- Attaching: which bones follow as expected, each mode, and a child that lasts (an unbreakable one, such as
  `Weapon_DekuStick`).
- The [octorok-ambush](../../modding/examples/octorok-ambush) example: an Octorok appears a few seconds after a
  map change and is removed a minute later, and nothing is left at a load or a map change.
- Life at spawn: a ruled maximum on a new enemy, and Link left as he is.
