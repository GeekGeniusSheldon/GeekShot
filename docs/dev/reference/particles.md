# The game's particle effects by name

`gfx.particles.replace(from, to)` and `gfx.particles.hide(name)` ([the guide](../../modding/gfx.md#the-games-particle-effects),
#4221) play another of the game's effects in an effect's place, or none. This page is what was read of the game for
it, and how Longshot's half works.

## How the game plays an effect by name

The game's particle effects are played through its effect links (the ELink database, `ELink2/elink2.*.belnk`, and the
vfx library behind it): an actor's event (a hit, a death, a swing) names an effect link, and the link plays its effect
assets. The function that plays one asset of a link (f_8012dae0 in build e0f3ccfa, on the worker threads) forms the
asset's name from the links' name table: the table's base (the links' resource +0x78) plus a 24-bit offset the asset
holds, a NUL-ended text such as `RctHit_Damage`. It then tests the name:

- empty, or `@Blank` (6 bytes compared, so a longer name that begins so too): the link's own "no effect", and the function
  goes on to the end of the asset with nothing played (a sound linked beside it is another asset, played as ever). No
  rule takes such a name, and none is a replacement (it would hide the effect);
- otherwise it plays the effect, which it does **not** find by the name. The effect is the pair the links' own table
  gives the asset (the links' resource +208, 12-byte rows by the asset's index: the effect resource's number in the
  particle system, and the emitter set's index in it), read before the name's tests and kept on the stack. A call
  through a callback object's slot 0x88 is handed the name and a pointer to the pair, but that slot is an empty
  function in every vtable seen there, so the pair stays as the table gave it. A pair the table lacks (-1) logs
  `key:%s asset:%s` (the log function is empty in the retail game) and plays nothing. Otherwise the pair's two halves
  are loaded into w26 and w28 and the emitter set is made from them alone (createEmitterSetID, f_8012f400, under the
  particle system's lock).

The name is read from the table at each play, so an empty one given at that point holds from the next play: an effect
already playing (a loop) goes on until it ends.

**The pair's resolver**: where a row is marked to be resolved, the game fills it from the asset's name through its
effect events' slot 24 (f_837568c0 for the default object): every registered effect resource of the particle system,
the lowest number first (the system's count at +1408; its entries, 424 bytes each, at +1648, indexed through a map of
`i32` at +1672; an entry registered while bit 0 of its +48 is set), and in each, its emitter sets' names (16-byte
`{ text, length }` records at +80, their count at +88): the first named so exactly. A resource's number is its slot in
the effect resource table (256 slots), which an unload gives to the next resource loaded. The make takes a set below the
entry's +24 and makes nothing for one past it, an unregistered resource or a negative index (an empty handle, no
fault); it does not check the number against the map's size.

**A registration's serial**: the function that registers a resource (f_812abd60) adds one to a `u32` of the system's at
+1808 and hands the number before to the entry's set-up (f_81272760, called from nowhere else), which keeps it at the
entry's +44, builds the names and sets the registered bit last. Unregistering (f_81273c00) clears that bit first, then
frees the names. So a number, its serial and the bit are one registration, whose names stay as they are.

Which resources are registered is the game's: the effects every map loads (a hit's sparks, a sword's swing, an
enemy's smoke) everywhere; an area's or an enemy's own only where they are loaded.

**The effects loaded everywhere** are the files the list `StaticEsetb` of `Effect/EffectFileInfo.Product.<n>.*.byml.zs`
names (the game's has one, `static`), loaded at the start and registered in every map. A typed patch that adds a file's
name to the list makes its effects playable everywhere. Checked in the game (1.1.0, Inside the Deku Tree): an effect of
`static` that only a cutscene uses is found there; `Enemy_Octorok`'s are not found, and with `Enemy_Octorok` added to
the list they are, and show. A file added stays in memory for the whole session.

## The site

`particles.name` (`game/sites/sites.toml`) is an inline table rule (`particle_name`, [hook sites](hooks.md#inline-data-rules))
just after the name is formed, before the empty and `@Blank` tests, its argument the register holding the name
(x22, which the function keeps to the make; a guard on the call it is handed to on the way checks that). The rule's
answer is the whole X register, as `lock_on_pick`'s: `hos_particle_name(table, name)` answers the text to take, the
game's own when no rule takes it. A hidden effect is given an empty text: the game's own first test (`cbz` on the first
byte) sends it down the same "no effect" path as `@Blank`, without the compare. A replaced effect is given the
replacement's text from the pool, which only gets it past the tests: the effect it makes is `particles.id`'s.

`game_core::particles::site_name`, on the job thread that plays the effect:

1. The name's first byte against the table's bitmap of the bytes its rules begin with (a pattern that begins with `*`
   sets them all): most names no rule could take end here, one byte read.
2. The name read in aligned 8-byte words up to the one holding its NUL (at most 63 bytes): an aligned word never
   crosses a page, so it reads only bytes on the pages the game's own tests read next. A plain read, not
   `mem::copy_bytes`, which is `ReadProcessMemory` on Windows (a call into the kernel); the name table is a resource
   the game keeps while its names are read, not memory it gives back. One unreadable, longer or empty is the game's own.
3. The exact names: a hash map with a small multiply-and-rotate hash (not SipHash).
4. The patterns in rank order, until one takes the name or the exact name's rule ranks first. Each pattern is taken
   apart once, as the table is built (its text before the first `*`, after the last, and the pieces between, found in
   order), so a match is linear in the name, and a pattern with a beginning of its own is ruled out by a compare of a
   few bytes.

The texts it answers are in a pool of guest memory (`host_sys::mem::sys_alloc`, 64 bytes a name: the empty text, then at most
512 a session), each written once and never freed or changed: the game may hold a pointer past a rule's release, and every one
stays a valid NUL-ended text. It writes no game memory of its own. The counts (replaced, hidden), on a cache line of
their own, are added to only when a rule takes a name.

The table is published by the main thread at the frame's serial point (`services.particles`, after the journal's undos)
from every running mod's rules that holds `gfx.particles`: the later mod in the load order first, and of one mod's, the
one made later first. The step does nothing while no rule exists and none is up; otherwise it compares the standing
rules' keys (the mod's place in the load order and the rule's number) with the last published, and builds and publishes
the table only when they differ. The table is taken back when none stand.

## The replacement's pair: `particles.id`

`particles.id` is an inline table rule (`particle_id`) over the same table, just before the make (f_8012dae0 +0x740,
after the pair's two loads, which every path to the make passes), its arguments the name (x22, still `particles.name`'s
answer), the particle system (x23) and the pair (w26, w28); a guard checks the `-1` test before it, so a pair the links
lack never reaches it. The rule's C first loads the table's pointer (no rule: that alone), then tests the name against
the pool of replacement names inline (`name - hos_particles_pool <` the pool's 513 slots of 64 bytes, the value `particles.pool`):
the game's own names, every effect but a replaced one, go no further. Only a pool name enters the count and calls
`hos_particle_id`, whose answer's halves go to w26 and w28.

`game_core::particles::site_id` (the module `ids`) keeps, for each pool name, its text and the pair found:

1. A kept pair is checked before it is used: its number below the system's count, mapped to an entry that is
   registered, under the serial it was found under. A pair kept without that check could, after an unload gave its
   number to another resource, make that resource's set. Seven plain reads, all in the system's own arrays, which it
   keeps for the session.
2. Otherwise the name is looked for as the game's resolver does, the lowest number first, each entry's name records
   read 64 at a time, a record's length compared before its text is read. An unload frees the records and the texts, so
   they are copied without faulting (`mem::copy_bytes`), on the job thread playing the effect, and a set found counts
   only while its registration still stands.
3. Found: the pair is kept and made. Not found: the game's own pair is made, the play counted for the name
   (`unplayed`), and the name not looked for again until another resource is registered (the system's serial, read before
   the look, differs) or 30 frames went by. The frames are for a look made while a resource registers: the serial goes
   up before the bit is set, so that look finds nothing under the new serial, and plays can miss for up to those frames.

**Against a load or unload at that moment**: the site is before the particle system's lock (taken for the make), and
the functions read that register and unregister a resource do not take that lock (whether one further up shuts them out
was not found). The game's own resolver call in the same function reads the same tables there, and its own pair too can
lose its number between the links' table and the make: the same kind of risk, taken more often here, as a look goes
through every resource's names. At worst, for that one play, another effect is made, or none. A plain read of a page
the game has given back would bring the page back on Windows, empty and taken again until the game uses it: nothing an
unload frees is read so.

The API's frame step ticks those frames while rules stand and says, in a mod's log, once a map, which of its
replacements missed (`gfx.particles: "X" is not loaded here (map): ...`); `ParticleRule.unplayed()` is the count since
the rule was made (by name: rules with the same replacement count the same plays).

## How many play at once

The game holds 512 playing effects in three places, each made once at its start (build e0f3ccfa), and a raise needs all
three:

- **The particle system's slots**: 512 emitter sets, `MaxEmitterSet` of
  `gsys/ParticleConfigParam/Main.gsys__ParticleConfigParam.bgyml` (in the start-up pack). The made system keeps the count
  at +1632. A slot costs 1,904 bytes (the set's 1,248 and its places in lists sized by the count). With every slot taken
  the make returns an empty handle and touches nothing else. The file's `MaxEmitter` has no reader that was found: an
  effect's emitters are allocated as it is made.
- **The effect links' list**: one count for its events (464 bytes), its asset executors (328 bytes) and two containers
  each (56 bytes). It is 512 in the game's code (the effect module's configuration, made at 0x83215410: +32), in no
  file; the module's start (f_83b51a00) reads it into w23. Their memory is the module's own heap, `Heaps/Effect/Size`
  (2,048 KB) of `System/HeapSize/Product.Nin_Ounce_NVN2.HeapDef.byml.zs`: at most about 1,100 effects fit, and the
  allocation is not checked, so a larger count alone would crash the game at its start.
- **The update list**: each frame f_8002ec00 lists the effects to update in 512 pointers inside the effect module (+24;
  their count at +4120, the next one a job takes at +4124) and leaves the rest out, which then
  stand still. Up to six jobs (one loop, in f_8007f100, f_80adac20, f_83b55050 and inlined in f_8007f6c0 and f_8007fe60)
  take entries by number and test it only against the count.

Seen by reading the first two counts in the running game while endless fires piled up: with 2,048 slots alone the
effects playing still stopped at 510, all of the links' 512 taken. The rest was read from the code, then checked in the
game with endless fires piled up at 1,024 (Windows, NVIDIA; each run once):

- Up to 1,022 effects at once (510 with the game's own 512), 60 fps held at both. In a pile of up to 939, 554 effects
  were listed past entry 511; 477 of them were seen moving, and the other 77 were not seen in two samples there.
- The same build with the update list left at 512, up to 717 alive, each effect judged by its age over two seconds or
  more: of 191 left out of the list, 180 stood still, 10 moved and 1 did both (not traced: they may have been listed
  between two samples); of 501 listed, 491 moved. 79 were seen both ways: 77 moved while listed and stood still while
  left out. 102 more are in none of these counts: they stood still while listed, before there was any shortage.
- An effect that stands still while listed is not left out by the list: in the last run (up to 677 alive) each one
  judged so had stopped at an age of 301 or 302 frames, as others do with 512 or fewer alive (why was not traced), or
  stood still with nearly all the others as the area was unloaded.
- A save made, a save loaded, a return to the title and area changes with 510 to 939 effects up.

`content.particleLimit(n)` declares two typed patches: the slots at least `n`, and the heap at least 1,536 + `n` KB (904
bytes an effect; `$atLeast`, so the highest of several mods' holds). The code's part follows the slots
(`game_core::particles`'s `limit`):

| Site | When | What |
|---|---|---|
| `particles.list` | once | the module's memory asked for with `n` pointers more at its end |
| `particles.listStart` | each frame | the list's two counters start at 874, whose pointer is the first past the module (24 + 874 x 8 = 7,016), so the game's writer and all its readers use the new room unchanged; the first time, the old list and the new room are both emptied, since the game counts an entry before it writes it: a job that is there first must find it empty |
| `particles.listFull` | past entry 511 | full at the new room's end |
| `particles.links` | once | the links' list as long as the slots, never past the update list's room or what the heap holds |

So nothing is passed from the content stage, which a kept plan would not run at all; a patch file that raises the slots
works the same, up to 1,024 and as far as the heap goes (past that, the few effects the game makes without its links
could still be left out of the update list, as past 512 in the game itself); and without the longer update list the
links' list stays the game's. With the game's own files nothing changes: one call out of the lifted code a frame, for a
load and a compare. Raised, one call out of the lifted code for each effect listed, on the thread that makes the list,
8 bytes an effect after the module, and each effect's own update.

**The most is 1,024**, as many as were seen working in the game. A list of the emitters each update job works on is made
for eight a slot (f_812bafa0) and written without a check: it grows with the slots, so the room an effect has is the
game's own.

The slots go by the game's own file rather than by a site where the system is made: the patch composes with other mods'
and is logged as theirs are, one site fewer to find in a new build, and only a mod that asks for more pays for it, at the
start (the pack that holds the file is found and made again each time; only its write is saved).

## The memory of ended effects

The graphics card may still read an ended effect's memory, so the effect library frees it later. Each of its two heaps
has one list a buffered frame (three), 4,096 blocks each: f_812bbdd0 puts a block on the list being filled (+553), under
the heap's lock; f_812bbe40 frees the oldest list's blocks (+554), then both go on to the next. So the list after the
one being filled is always empty: it is the one freed last. The size is a number in f_812bb860, and **the game does not
check it**: a block more is written past the list's end, over the memory after it.

Nothing in the game bounds how many blocks end between two frees, with its own 512 effects or more:

- an effect has several (a pile of one kind of fire had up to 5,406 in use with at most 1,022 effects alive), and an
  effect's emitters have no limit of their own;
- in one of the effect module's modes (+4960 is 2) f_80764040 skips the free, and the lists do not go on either (when
  the game sets it is not known: not in the pause menu, held open for 40 s).

In these runs, unloading an area ended the most at once. The highest place used in a list, read from the arrays (which
keep it, so no frame is missed), in one run each, the fires piled up inside the Deku Tree, of 4,096: 1,020 with the
game's own 512 (510 alive, back to the title); at 1,024, 1,360 over area changes and 1,508 as a save loaded over 754
alive. Far from the end, but only what these runs reached: no code of the game holds it there.

The site `particles.ended` is the store itself, still under the lock (`game_core::particles`'s `ended`). Below 4,096 the
game goes on. Past it, the block goes on the next list, and the game frees it one turn later than it would have; with
that one full too (8,192 blocks), the block stays taken for the session, said in the log once: memory lost, none
overwritten. It holds for every player, with or without a mod, and costs one call out of the lifted code for each block
(a compare).

## The cost

- No rule: the site's one relaxed load of the table pointer and a branch.
- Rules standing, at each effect played: the table's reader count (two locked adds on a counter the job threads
  share), the call out of the lifted code, then step 1; for a name a rule could take, the read, one hash and look-up
  where there are exact names, and the patterns. Measured apart from the game on one PC (Windows, names like the
  game's), the patterns that do not take a name: 8 ns for 5, 81 ns for 50, 1.5 us for 1,024 that begin with a text of
  their own; 0.15 us for 5, 1.2 us for 50 and 22 to 31 us for 1,024 that begin with `*` (every mod's rules together are at
  most 1,024). At `particles.id`, the table's and the pool's loads and a compare; for a replaced effect alone, the count,
  the call and the kept pair's check (seven small reads). A look through the resources only when a pair is not kept: for
  a name not loaded, at a play after a resource was registered or 30 frames went by. Its copies are calls into the
  kernel on Windows, 0.27 us each and 0.63 us for 64 records there, one or more a resource and one a text of the same
  length: with the 22 to 79 resources and 665 to 948 names seen registered over five areas (30 to 87 copies of
  records, 36 to 44 of texts), about 20 to 65 us a look, worked out from those.
- A rule change: the table built (O(rules)) and one exchange, on the main thread.

The effect links play tens to a few hundred effects a second in combat, so even the call's fixed cost is far below a
microsecond a frame.

## Alternatives weighed

- **Rewriting the loaded link data** (each asset's name offset pointed at a replacement, or at its own NUL to hide it),
  with no site: no cost a play, but it needs the asset parameter blocks' layout read and walked, writes to resource
  data the game never writes after load, and a resource slot that can be loaded again (the name table is fetched
  through it at each play); the cost it saves is the call's, a few tens of nanoseconds a play.
- **Hooking the slot-0x88 call**: it decides nothing (an empty function), and a hooked virtual slot costs every call
  through it a dispatch even with no rule.
- **For the effect limit**: the slots set by a site from a number kept in the content plan (saves the pack's work at a
  start, for a second place in the code and a number held outside the game); the effects past 512 updated by a second
  walk on the list's thread, or by the game's own unlisted path (one thread for work the game shares among six); more for
  everyone (memory for players with no such mod); lists that grow (the game keeps pointers into them).
- **For the memory of ended effects**: a lower most (no number is proven safe: nothing bounds an effect's blocks); the
  lists made longer with the slots (no cost a block, but the end is only further away, and 192 KB more at the start from
  a heap whose room is not known: without it the game does not start); the blocks past the end kept in a list of our own
  (its own way back into the game's, and into its end). Both sides of the argument settled on the game's next list alone.
- **Answering the pair at the links' table read** (+208, earlier in the function): the same cost, but before the
  name's tests, so every play would reach it, not only a replaced one's.
- **Loading the replacement's resource at run time**: a load through the effect resource table is synchronous on the
  calling thread, and its reference's release is not identified. Not needed: the game's own list of effect files it
  keeps loaded everywhere does it ([above](#how-the-game-plays-an-effect-by-name)).
- **A memo of the patterns' answers**: by the name's hash alone it is wrong for two names with one hash; with the names
  kept in it, 330 KB a table made at each rule change, and its hit takes 16 ns in the cache and more than the five
  patterns' compares out of it (0.36 us against 0.13 us). It pays only with dozens of patterns that begin with `*`.
- **The misses forgotten as the map changes**, for the serial: resources register within a map too, and not at the
  moment its name changes.
- **The kept pair checked by its set's name**, copied without faulting: two calls into the kernel or more for every
  replaced effect, for what the serial says without one.

## Not seen here

Effects the game makes another way than through its effect links (a model's own particles, a texture-animated sheet, a
light) never reach the site.

## Runs

In the game (1.1.0, Inside the Deku Tree, a Deku Baba in front of Link): with `replace("Enm_*", "Enm_Fire_Burn_LL_00")`
each of its effects showed as fire, none missed; with `hide("Enm_*")` none showed; with a name the area lacks the
game's own effects played, each counted. One rule held over a change of area and back, none missed. The fire, which
never ends by itself, still burned 800 frames after its rule was released, and was gone after a change of area.

Areas changed 20 times (five areas, four rounds, #4471), once with four such rules standing whose replacements
were mostly not loaded, so that 1,203 plays missed, 1,008 of them on the way from one area to the next, and once with
none. The guest memory committed was about level from the second round on and ended at 7,018 MB with the rules and
7,012 MB without; the process took 5.17 million page faults with and 5.10 million without. About 50 resources
registered at each change.
