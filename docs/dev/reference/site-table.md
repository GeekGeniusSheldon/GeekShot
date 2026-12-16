# The site table: one row per place, one entry per game build

Every place in the game's code or data that Longshot reads or changes has a named row in a table, and nothing else in the
program carries a number for it. This page is the short version of how that table is organised, what it means when a row
has no entry for the game build a player is running, and what a mod author should expect from it. The format itself, its
keys and its finders, is [the hook sites page](hooks.md); this page is about the same table seen as a set of supported
builds.

## Where the tables are

| File | Whose rows |
|---|---|
| `game/sites/sites.toml` | the core's: every site the engine installs, every named location the game's data rules read |
| `game/mods/<mod>/sites.toml` | one built-in mod's own places, and only those |

A mod reads the core's rows and its own through the same reader, in the same format
([a mod's own sites](hooks.md#a-mods-own-sites-the-unsafe-tier), [the built-in mod's files](../../modding/system-mods.md)). A mod that uses
only the core's rows has no table of its own.

## What a row holds

A row names one place (`items.pouchAdd`), says what it is in one line, and says what its callback is: its shape, its
arguments, whether it may return, whether it runs on the game's thread. Then it says how to find the place, in ways that
survive a recompile:

- a `signature`: the words at the place, with the fields that move between builds masked;
- `calls` and `words`: the sites it calls and the strings it reads, which resolve for each build on their own;
- a `fingerprint`: the shape of the function, used when no run of words names it uniquely ([Fingerprints](hooks.md#fingerprints));
- for data, what it holds and where it sits among repeats of the same thing ([Named locations](hooks.md#named-locations)).

A row's `builds.<build id>` entry says where that row's place is in that build: which function, and at what offset into
it, with any of that build's own `guards` and `signature_offset` restated. The entry does not switch a row's checks off:
the row's signature is still read at the place the entry names, and a place that does not read right stops the build on
the line the tool wrote ([Why a build stops here](hooks.md#why-a-build-stops-here)).

## More than one build

A game update changes the build id and moves code; the rows stay. The supported builds are a set, not one build, and a
row is placed once per build in that set. `SUPPORTED_BUILDS` is the set a build may be made from; `SUPPORTED_BUILD`
stays the single build the docs, the launcher's label and the mod compatibility report name.

**A build with no entry for a row is a build the program does not claim.** The answer is zero, and zero means "this build
does not say", never "the place is at address zero":

- at build time the placement gate stops, naming the row, so a half-ported build is never shipped;
- at run time a call into a location with no entry reports that it is not in this build rather than reading memory;
- a mod whose own table has a required site with no entry for the player's build is left out, and the game holds it back
  with "Not available for your game version", naming the site ([Unsafe mods](../../modding/unsafe.md));
- a row that may be absent in a build says so with `require = false` ([the format](hooks.md#the-format)). That is the
  documented way to leave a place out; it is a statement about that build, not a way to skip a check.

## What a mod author should take from this

- Write against named calls and named locations, not numbers. The table is what makes the same mod run on two builds;
  the numbers behind a name are per-build and are not part of the mod API.
- A mod's required sites are its compatibility statement. Add a row to your `sites.toml` and the game will refuse to
  start your mod on a build where the row cannot be placed, which is what you want: a wrong address hooks a different
  function quietly.
- The built-in mods' rows are ported before the core's, with `longshot-builder mod sites port <mod folder> --to <new
  image> --from <known image> --write`, so a mod that only uses core sites needs no change of its own when a new build
  lands.
- Unsafe mods, which address the game by number, carry their own `sites.toml` entries per build. The hold-back message
  names the site that could not be placed, which tells the author which row to add.

## Porting a row to a new build

The order and the tools are in [A new game build](hooks.md#a-new-game-build). In short:

1. `longshot-builder dev sites --image <image> --tables game` is a gate, not a report. It must place every row for the
   new build and still place every row for the builds already supported, at the same count as before.
2. `longshot-builder mod sites port` first, then the core's rows.
3. `scripts/sites_port.py` compares the two builds' images and their code indexes, writes each row's entry, and says what
   every entry rests on and what it could not settle.
4. `scripts/port_check.py` reads the port back and measures every pair with a check the port itself did not use to decide
   (for a function, how much of its instruction text reads alike once the moving fields are cleared; for data, how much
   of the bytes around it reads alike). The worst-ranked pairs come to a person with both builds' words beside them, so a
   wrong address is found here and not in the game.

Where two tools disagree, the image decides, and a row that cannot be settled in this build gets no entry: an unsupported
place is a known gap, and a wrong one is a silent hook into something else.
