# How Longshot reaches the game's code, and what a new game build needs

This page is the plain-language version of one question: when the game is updated and its innards move, what has to change
in Longshot? It explains what the program is working with, how the table of named places is organised, where that table is
used, and what a mod author should expect from it. The format itself, its keys and its finders, is on
[the hook sites page](hooks.md); this page is the same table seen as a set of supported game builds.

## 1. What Longshot has to work with

A player's game is a Switch 2 dump: the finished program, already compiled for a Switch 2, with no source code in it.
Longshot runs that program on a PC. To change anything about the game, it has to reach inside it: call one of its
functions, read a value it keeps in memory, or run its own code at a point inside one of the game's functions.

Every one of those is a number in memory. Nothing in the game tells you which number is which, and a game update
recompiles the game, which moves almost all of them. The same thing sits at a different number in 1.1.1 than in 1.1.3:

```toml
name = "items.pouchMax"          # the most of one thing Link can hold
builds.e0f3ccfa = { fn = "f_805b5cf0" }   # 1.1.1
builds.b2881798 = { fn = "f_8059e230" }   # 1.1.3
```

So the project runs by one rule: **the program's own code never carries a number for a place in the game. It carries a
name, and a table gives the number for the game build it is looking at.** A game update is then a change to a table, not a
hunt through the source.

## 2. Where the tables are

| File | Whose rows |
|---|---|
| `game/sites/sites.toml` | the core's: every place the engine hooks, every named value the game's data rules read |
| `game/mods/<mod>/sites.toml` | one built-in mod's own places, and only those |

A mod reads the core's rows and its own through the same reader, in the same format
([a mod's own sites](hooks.md#a-mods-own-sites-the-unsafe-tier), [the built-in mod's files](../../modding/system-mods.md)).
A mod that only uses the core's rows has no table of its own.

## 3. What a row holds

There are two kinds of row. A **site** is a place to run Longshot's own code, or to call. A **location** is a value in the
game's memory.

A site row says its name, what it is in one line, and what its callback looks like: where in the function it runs, its
shape, its arguments, whether it may return a value, and whether it runs on the game's own thread or a worker's. Then it
says how to find the place, in ways that survive a recompile. A location row is shorter: a name, a line about what it
holds, and where it sits.

```toml
[[site]]
name = "hud.lockOnHidden"
doc = "The attention system's update has worked out whether its lock-on cursor is hidden (w28): a mod's hide sets it"
at = "before"
shape = "data"
thread = "worker"
rule = "or_u32"
value = "hud.lockOnHidden"
args = ["w28:u32:out"]
signature_offset = 0x2b0
# why this place, in words, and what the surrounding code does: a comment that a person can argue with
builds.e0f3ccfa = { fn = "f_8022ffc0" }
builds.b2881798 = { fn = "f_80251820", guards = [...] }
```

Two things are doing the work here. The **row** is the claim: this is the place, and here is how to recognise it. The
**entry** (`builds.<build id>`) is the answer for one build: which function it is in, and how far into that function. A
build with no entry for a row is a build the program does not claim, which is covered in section 7.

A location's entry names its value one of three ways: the function it is, the piece of data it is, or one instruction
inside a function the tool has already found (`{ fn = "f_…", offset = 0x250 }`). The last one is for places the harness
recognises by where a call went back to. When the game's allocator refuses memory, Longshot's retry is told the address the
call returned to, and it looks that up in the table to work out which allocation refused; when the save trace decides
whether a save request is the transition's autosave, it matches the request's link register, and the origin the queueing
routine kept on its stack, against places of exactly this kind. Written as an instruction inside the function rather than as
a bare number, the place moves with the function. Two checks keep such an entry honest: the table's own test keeps each of
the retry's places exactly one instruction after the hook it belongs to, and the porting tool refuses an instruction entry
that is neither another row's place in that function nor the place a recorded call into a function the table names (or into
one that itself calls a named function) returns to.

## 4. How a number is found, and how it is checked

A row can be placed by any of these, and each is checked before a build is allowed to use it:

- a **signature**: the machine words at the place, with the fields that move between builds masked out;
- **calls and words**: the other sites this function calls and the strings it reads, which are resolved for each build on
  their own, so a row can lean on rows already settled;
- a **fingerprint**: the shape of the function, used when no run of words names it uniquely
  ([Fingerprints](hooks.md#fingerprints));
- an **anchor**: a known point inside the function, when the row's own place is not distinctive;
- for a value in memory, what it holds and where it sits among repeats of the same thing
  ([Named locations](hooks.md#named-locations)).

Two rules make this safe. A place must be **found exactly once** in the build: a signature that matches twice is a
question, not an answer, and the build says so. And an entry never switches a row's checks off: the row's signature and
guards are still read at the place the entry names, and a place that does not read right stops the build, naming the line
the tool wrote ([Why a build stops here](hooks.md#why-a-build-stops-here)).

The reason for all of this is one failure mode. A wrong number does not crash. It hooks a different function, quietly, and
the game carries on looking almost right.

## 5. Where the table is used: the build, then the running game

The builder goes from the player's game file to something a PC runs. In short
(the detail is [the architecture](architecture.md) and [the builder](builder.md)):

1. **Read**: the game's code modules are decoded and laid out in memory the way the console would hold them. This is where
   the build id is checked.
2. **Image**: the result is one `image.bin`, plus an index of it.
3. **Lift**: each of the game's functions is turned into an internal form the builder can work with. Longshot's changes
   are put in as edits of that form, not as patched text, because the builder knows where every instruction is at the
   moment it writes it. This is where every site row is placed.
4. **Generated files**: the lift writes the tables the running game reads, alongside the compiled form of the game's
   functions.
5. **Compile and finish**: the game and the host are compiled and linked, and the game folder is written.

So the table is read twice, and a row has to be right both times:

- at **build time**, to place the hooks and to write this build's tables;
- at **run time**, whenever the program or a mod asks for a name. The generated tables hold one answer per supported
  build, and the reader answers for the build the player is running.

## 6. What a game update changes, and what this branch changed

A game update changes the build id and moves the numbers. The rows stay; what changes is the set of builds, and one entry
per row per build.

Before this branch:

- one build id was accepted, written in one place, and three places in the read stage compared the game's build id against
  it and stopped the build if it did not match;
- the core table had only ever been filled for 1.1.1: 607 rows, none with an entry for 1.1.3;
- some areas kept their numbers written into the Rust source instead of reading the table.

After it:

- the supported builds are a set. `SUPPORTED_BUILDS` is the set a build may be made from; `SUPPORTED_BUILD` stays the
  single build the docs, the launcher's label and the mod compatibility report name;
- every core row carries an entry for both builds (607 and 607), with a tool that wrote them and a second check that read
  them back;
- the placement gate places all 362 hook sites in each build's image, each found exactly once, instead of stopping at the
  first row it could not place;
- one area, the pause menu's panes and button routines, was converted from written-in numbers to table reads, as the
  worked example (section 9).

For a player on 1.1.1 nothing about the game changes. The names resolve to the same numbers they did when those numbers
were written into the code; only the way they are reached is different.

## 7. When this build does not have a place

**A build with no entry for a row is a build the program does not claim.** The answer is zero, and zero means "this build
does not say", never "the place is at address zero":

- at build time the placement gate stops, naming the row, so a half-ported build is never produced;
- at run time a call into a location with no entry reports that it is not in this build, rather than reading memory;
- a mod whose own table has a required site with no entry for the player's build is left out, and the game holds it back
  with "Not available for your game version", naming the site ([Unsafe mods](../../modding/unsafe.md));
- a row that may be absent in a build says so with `require = false` ([the format](hooks.md#the-format)). That is the
  documented way to leave a place out. It is a statement about that build, not a way to skip a check.

A missing entry is a known gap. A wrong entry is a silent hook into something else, which is why the gap is preferred.

## 8. For a mod author

- Write against named calls and named locations, not numbers. The table is what makes one mod run on two builds; the
  numbers behind a name are per-build and are not part of the mod API.
- A mod's required sites are its compatibility statement. List a site in your `sites.toml` and the game refuses to start
  your mod on a build where that row cannot be placed. That is the behaviour you want: it fails at the door instead of
  hooking the wrong function.
- A new game build costs a mod that only uses core sites nothing at all. The core's rows are ported once, and the mod's
  declarations keep working.
- A mod that uses sites of its own, or that addresses the game by number (an unsafe mod), adds an entry per build. The
  hold-back message names the site that could not be placed, which tells the author which row to add.
- The built-in mods' rows are ported before the core's, with
  `longshot-builder mod sites port <mod folder> --to <new image> --from <known image> --write`.

## 9. A worked example: the pause menu's screens

Before, the menu's screens were named by numbers written into the source, and a test made a fake build by editing those
constants. Now each reader asks the table:

```rust
/// Key Items' screen (the panel's page 0), running only while it is shown.
pub fn key_items_vtable() -> u64 {
    Location::menu_keyItemsVtable.addr()
}
```

A test makes a fake build by loading a set of classes at an address it chooses (`fake_classes(base)`), which is what the
generated table does for a real build. That also showed up a test bug worth knowing about: a test that calls a reader
before loading the fake table gets zero, so the menu looked absent. The reader was fine; the test had skipped the step
that stands in for the build.

## 10. What is not tabled yet

Measured on this branch with a line-by-line count that separates real uses from prose:

| what it is | count | wants a row |
|---|---|---|
| numbers the shipped program uses, the game's own code | 21 | yes |
| numbers inside the builder's and the game's own test files | 64 | no: fixtures, not lookups |
| numbers that appear only in comments describing a fix | 61 | no: documentation |
| bit patterns that are not addresses at all | 3 | no: a float's sign bit |

It was 83 when this work started. The groups already moved into the table are the lock-on feature, the menu pages, the
world clock, the save list and teleport entries, the pause menu's buttons, the widescreen mod's screens and its two
drawing calls, the out-of-memory retry's places, and the save trace's four. What is left, by file: the cloth code (7,
waiting on a decision about that path), the title code (6), the walk-and-sprint mod (4), the travel code (2) and the shadows
mod (2). Two things the count used to hold are not places at all: two 64-bit content hashes in the content vectors' data
file, whose leading half read like an address, and the address main loads at, which is the same in both builds. The count
now refuses a number that runs past eight digits, so the hashes are not mistaken for places again. They are listed as work
items in the pull request's own description, one area per commit.

Two checks stop the list growing: one that refuses a number written into the source unless that module reads the table or
names both builds, and one that puts a second supported build among the repository's own tests, so the coverage is
automation rather than memory.

## 11. Adding the next game build

The long version, with the reasoning, is [A new game build](hooks.md#a-new-game-build). In order:

1. Get the new build's id from the game file, and build its image on its own.
2. Run the placement gate against it: `longshot-builder dev sites --image <image> --tables game`. Expect it to stop. It is
   a gate, not a report, and it must still place every row for the builds already supported, at the same count as before.
3. Port the built-in mods' rows first, then the core's, with `scripts/sites_port.py`. It writes each row's entry and says
   what every entry rests on and what it could not settle.
4. Read the port back with `scripts/port_check.py`. It measures every pair with a check the port did not use to decide, and
   hands the worst-ranked pairs to a person with both builds' words side by side.
5. Where two tools disagree, the image decides. A row that cannot be settled in this build gets no entry at all.
6. Build both builds from the same tree and run the repository's checks.
7. Run both on hardware, read back the named places, and compare the two: the same name in two builds should resolve to
   two different numbers, and the game should look the same.
8. Add the build to `SUPPORTED_BUILDS`. Leave `SUPPORTED_BUILD` as the single build the docs and the launcher name, until
   support is announced.

## 12. Words used here

| Word | Meaning |
|---|---|
| build id | the hash that identifies one build of the game; it changes when the game is updated |
| site | a place in the game's code where Longshot runs its own code, or a place it calls |
| location | a value in the game's memory that Longshot reads or writes |
| row | the claim that a named site or location exists, and how to recognise it |
| entry | one row's answer for one build: which function, and how far into it, or which address |
| signature | the machine words at a place, with the parts that move between builds masked out |
| guard | a second pattern near a place, read to confirm the entry is the right place |
| fingerprint | the shape of a function, used when no run of words names it uniquely |
| anchor | a known point inside a function, used when the row's own place is not distinctive |
| vtable | a table of a class's functions; the game uses them to find a screen's update |
| placement gate | the check that places every row for every supported build, and stops a build that cannot |
| read stage | the builder's first stage, which decodes the game and checks its build id |
| lift | the stage that turns the game's machine code into the builder's internal form |
| generated table | the per-build answers the builder writes out for the running game to read |
| fail closed | when a place is unknown, the answer is "not in this build", never a guess |
