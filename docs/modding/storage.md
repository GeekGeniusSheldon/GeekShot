# Storage: keeping a mod's data

> **Preview, API 0.x.** A new minor version may change this API.

A script mod uses `longshot/storage` to store its own values under string keys. The three scopes, `global`, `profile` and `save`, expose the same `Store` functions. Each mod can access only its own data. Even when a mod saves data to a slot, Longshot keeps that data in separate mod files alongside the game's files. The API requires the `storage` permission ("Can keep its own data on this PC", low risk). See the [storage reference](reference.md#longshotstorage) and the [`Store` interface](reference.md#store-interface).

**Contents:** [The three scopes](#the-three-scopes) · [Values and keys](#values-and-keys) · [Quotas](#quotas) ·
[save and the game's saves](#save-and-the-games-saves) · [Migrating your data](#migrating-your-data) ·
[Testing it](#testing-it) · [On the disk](#on-the-disk) · [For the launcher](#for-the-launcher) ·
[What a game run must confirm](#what-a-game-run-must-confirm)

## The three scopes

| Scope | Lives | For | Quota |
|---|---|---|---|
| `global` | With the mod, across ordinary profiles or within one pack | Caches, records, totals across every save | 16 MB |
| `profile` | With the mod list the game was started with | Settings-like state for one set of mods | 4 MB |
| `save` | With the save slot | Anything that is part of a playthrough | 4 MB a slot |

Each is a `Store`: `get(key)`, `has(key)`, `set(key, value)`, `remove(key)`, `keys()`, `usedBytes()`, `dataVersion()`
and `setDataVersion(n)`. `save` also has `slot()`, the slot its data belongs to, and the event `loaded`, which fires when
a slot's data becomes current ([below](#save-and-the-games-saves)).

```js
import { global, profile, save } from "longshot/storage";   // or: import storage from "longshot/storage"

const seen = save.get("seen") ?? {};                  // null when the key has none
seen[mapName] = true;
save.set("seen", seen);                               // a copy is kept

global.set("bestTime", Math.min(time, global.get("bestTime") ?? Infinity));
profile.get("showTimer") ?? true;
if (global.has("oldCache")) global.remove("oldCache");
save.keys();                                          // ["seen"], in byte order
```

In TypeScript a value is `Value` (`import type { Value, Store } from "longshot"`); `get` returns a `Value`, so give it
your shape with a check or an `as`. The functions are plain: `const { get } = save` works, and a function written
against a `Store` takes any of the three.

**The name `global`.** Lua 5.5 makes `global` a keyword for its global declarations. The scope keeps the name: the Lua
adapter (after 1.0) is built with Lua's `LUA_COMPAT_GLOBAL`, under which `global` is a keyword only where a declaration
starts, so `storage.global.get(k)` reads the same in Lua as in JavaScript (failing that, Lua would write
`storage["global"]`). Each scope is a table there, its functions called with `.`, no `self`.

A **profile** is the launcher's: each launcher profile has its own list of mods (its `profile.json`), so `profile`
data is one profile's. A game started without a profile (no `LONGSHOT_PROFILE`) shares the profile "default".

A [mod pack](mod-packs.md) keeps **all three scopes** to itself. Even `global` is shared only between
playthroughs of the same installed pack. The same mod in the parent profile or a second pack starts with
its own data. An update changes the release while leaving the player's stores in place.

Every call answers at once: reads come from memory, and writes go to the disk in the background. `global` and `profile`
are written about a second after their last change, and when the game closes; `save` is written when the game saves
(below).

## Values and keys

A value is JSON's data: `null`, a boolean, a finite number, a string, a list of values, or a plain object of string
keys and values ([the reference's Values](reference.md#values)). What JSON cannot hold as it is, is refused with
`ArgumentError` naming where it is, never quietly changed or dropped: `undefined` (also as an object's property: leave
it out, or use `null`), functions, symbols, BigInts, `NaN` and the infinities, strings with a lone surrogate, arrays
with holes, and objects that are not plain (`Map`, `Set`, `Date`, class instances, typed arrays, handles, proxies).
Store a `Map` as `Object.fromEntries(map)` or `[...map]`, a `Date` as `date.getTime()`.

- `get` returns a **fresh copy** each time: changing it changes nothing stored until you `set` it again.
- `set(key, null)` removes the key, as `remove(key)` does; `get` of a key with no value is `null`, and `has(key)` is
  false.
- `-0` comes back as `0`, and an object's keys come back in JavaScript's own order (whole-number keys first).
- A key is 1 to 256 bytes of UTF-8 text. A value is at most 262,144 bytes as JSON text, and at most 64 lists and
  objects deep.

Reading and writing a value costs its size in time, inside your callback's 50 ms: keep values that change every frame
small, and split big data over several keys.

## Quotas

| | Limit | Past it |
|---|---|---|
| `global` | 16,777,216 bytes a mod | `QuotaError` (its `scope` says which), and nothing changes |
| `profile` | 4,194,304 bytes a mod and list | the same |
| `save` | 4,194,304 bytes a mod and slot | the same |
| Keys in one scope | 8,192 | the same |
| One value | 262,144 bytes as JSON | `ArgumentError` |

A scope's size is each key's bytes and its value's JSON text, added up; `usedBytes()` says it. A change that does not make a
scope bigger is always allowed, so a scope found over its quota (written by a version with a bigger one) can still be
cleaned up.

## save and the game's saves

`save` holds mod data for the current playthrough.

- **While playing**, changes are kept in memory until a game save captures them.
- **When the game loads or reloads a slot**, `save` takes that slot's stored data and discards unsaved changes. `slot()` gives the slot number.
- **On the title screen**, there is no active playthrough, so `save` is empty and `slot()` returns `null`. A value set there belongs to no playthrough: it is dropped when a new game starts, and replaced by the slot's data when a save is loaded. A new game starts with empty data and keeps any changes in memory before it has a slot.
- **When the game saves the current playthrough into a different slot**, its mod data follows it. The first save of a new game also includes data set before it had a slot.
- **Copying or deleting a slot** in the launcher also copies or deletes its mod data. A copy the game makes by reading one slot and saving it as another follows the same load and save rules. [Launcher file operations](#for-the-launcher)

Use `save` for data that should roll back when the player reloads. Use `global` for records across playthroughs, such as a lifetime count.

**`save.loaded`** fires when the working data changes because the game loads or reloads a slot, starts a new game in a slot, or returns to the title screen. It carries `{ slot: number | null, playthroughId: string }`. A reload creates a new `playthroughId` even for the same slot. The new data is available when `frame` runs, and `save.loaded` follows before `update`, so the listener can migrate the data before `update` reads it. Saving can move the working data to another slot without firing `save.loaded`.

```js
import { save } from "longshot/storage";
let cache = save.get("seen") ?? {};
save.loaded.on(() => { cache = save.get("seen") ?? {}; });
```

### Save timing

When Longshot processes a save request at the start of a frame, the storage service takes a snapshot before it runs script callbacks such as `frame` or `update`. This timing applies to power menu saves during play and while paused. Keep data current as play progresses. The [`saveWriting` event](game-events.md#savewriting) reports the observation. A successful save depends on the later write and publication.

The snapshot waits up to ten seconds for the game to open the slot's `progress.sav`, then goes with that write however long it takes. The game can capture progress at a different time from the mod snapshot. A change made while saving can appear in one and reach the other on a later save.

If no request snapshot is waiting, it takes the working data when it handles the successful close of `progress.sav`. This is how the game's built-in System Save can keep mod data without an observed request. If a load or return to the title screen happens first, Longshot preserves the outgoing playthrough's data before replacing it.

Once the host publishes the matching `progress.sav` and `caption.sav`, Longshot queues the mod files for that slot on a separate storage worker. An interruption or a mod storage write failure can leave the mod files behind the published game files.

## Save flags

A mod that keeps a few switches and counters per playthrough (a boss met, a count of kills, which of three endings was
seen) declares them in mod.toml's `saveFlags` and reads and writes them by name with `save.flags`, as `game.flags` does
the game's:

```toml
permissions = ["storage"]

[[saveFlags]]
id = "metSaria"
kind = "switch"

[[saveFlags]]
id = "kills"
kind = "counter"
max = 999

[[saveFlags]]
id = "lives"
kind = "counter"
min = 1
max = 9
default = 3
```

```js
import { save } from "longshot/storage";
if (!save.flags.get("metSaria")) save.flags.set("metSaria", 1);
save.flags.set("kills", Math.min(999, save.flags.get("kills") + 1));
```

- **Declared**: at most 256 (`saveFlagsMax` raises it, [below](#more-than-256-save-flags)), each an `id` (1 to 64 of letters, digits, `.`, `_`, `-`) and a `kind`: `switch` (0 or 1)
  or `counter` (a whole number from `min` to `max`, 0 to 2147483647 when not given, within 32 bits). `default` is
  what a flag never set reads (0, or the end of its range nearer to 0). A mod with `saveFlags` needs `storage`. A rule
  broken refuses the manifest, naming `saveFlags`. `shared = true` lets the mods joined to it reach it
  ([below](#shared-save-flags)).
- **`get(id)`** reads the value, **`set(id, value)`** changes it at once (a value outside its kind or range is
  `ArgumentError` and nothing changes; an id mod.toml does not declare is `UnknownNameError`), **`has(id)`** says
  whether it is declared, **`names()`** lists the ids in mod.toml's order.
- **They are part of `save`.** They follow the same save snapshots, reloads, slot copies, quota and version checks (`NewerDataError`). On the title screen they read their defaults. `save.keys()` omits them. On disk they are stored under the reserved empty key, with each set flag listed by ID (`"":{"kills":12,"metSaria":1}`).
- A value stored outside a flag's range now (a later version narrowed it) reads its default; a stored flag mod.toml no
  longer declares is kept as it is.
- **Only the mod reads them** (and, a [shared](#shared-save-flags) one, the mods joined to it). The game's own code never sees them. A flag the game itself reads for the session is a
  content module's [`flag`](content.md#flags); one it must also keep in its save (a new chest that remembers it was
  opened) changes the save's layout and is not built
  ([docs/dev/reference/content.md](../dev/reference/content.md#new-flags-in-the-games-list)).

### More than 256 save flags

A mod that keeps more (a campaign's root, whose story is told in flags) says how many it may declare, up to 1024:

```toml
saveFlagsMax = 600
```

Without it, more than 256 refuses the manifest (`saveFlags: 300 flags, more than 256 (raise "saveFlagsMax", up to
1024)`); with it, more than its number does, and a number outside 256 to 1024 is refused naming `saveFlagsMax`. It
needs no other permission: the flags are counted in the mod's own `save` quota. `mod check` hints at it, and
Longshot's inspector says it in the mod's pane ("Its save flags: 600 (raised past 256)").

**Why 1024**: all of a mod's flags are one stored value, the object of its `save` data's empty key, and one value
holds 256 KB at most: past it, the slot's file would be refused as it is read again. 1024 flags of the longest id
(64 bytes) and value are 81 KB, and the inspector's answer listing them, one value too, about 180 KB. A raise of the
ceiling (`api::manifest::SAVE_FLAGS_CEILING`) keeps both under 256 KB (`api::storage::VALUE_BYTES`), or stores and
lists the flags in parts. Whatever the count, a `set` never stores past 256 KB: the members of an earlier version's
flags (kept for it) are dropped first, and past it still the set is `QuotaError` and nothing changes. Each `get`
reads the flags once for each stored text, not at every call.

### Shared save flags

A flag declared `shared = true` is reached by the mods joined to its mod by a dependency, either way: the mods it names
in `dependencies`, and the mods that name it (any kind but `!`). A family of mods keeps one set of flags so: a story
mod declares them, and the systems it depends on (or the add-ons that depend on it) read and set them by its id. The
flags stay that mod's, in its save data and its quota; a flag it keeps to itself (no `shared`) is reached by it alone.

```toml
# the story mod (owner/story), which depends on owner/quests
dependencies = ["owner/quests >= 1.0"]

[[saveFlags]]
id = "SmithDone"
kind = "switch"
shared = true
```

```js
// owner/quests: the story depends on it, so it starts first, while the story does not run yet (`of` at the top
// level would be NotAvailableError): it listens at once, and takes the handle when it acts, from a callback
import log from "longshot/log";
import { save } from "longshot/storage";
import { frame } from "longshot/game";
save.flagChanged.on(({ name, value }) => log.info(`${name}: ${value}`), { mod: "owner/story" });
const done = frame.on(() => {
  let story;
  try { story = save.flags.of("owner/story"); } catch { return; }   // (NotAvailableError: not running yet, next frame)
  if (!story.get("SmithDone")) story.set("SmithDone", 1);
  done.off();
});
```

A dependency starts before the mods that depend on it, so a system reaches its story's flags from a callback (a game
event, a call), never at its top level; the other way (the story reaching a dependency's) works at once.

- **`of(id)`** gives that mod's `SaveFlagsOf`: `get`, `set`, `has` and `names` as `save.flags` has them, over its
  shared flags (`of` the mod's own id: all of its own). The same handle for the same mod each time. A mod not joined
  to it is refused (`PermissionError`); while that mod is not loaded in this run its flags are not reached
  (`NotAvailableError`, at `of` and at each call); a flag it does not share is as one it does not declare
  (`UnknownNameError`). **Loaded in this run** is one rule: a mod with code (an `entry`) while it runs, so not once
  it is off, has failed or stopped; a mod with no code (no `entry`: its content and data alone, a campaign's data-only
  root) while it is on, since it never runs. Its flags are told to the mods joined to it (it has no code to tell),
  and its data is judged against its version as a running mod's is: a slot that a newer version of it wrote is
  `NewerDataError` to them, and is kept as it is.
- **`save.flagChanged`** tells a set to another value: to the flag's mod, and for a shared flag to the mods joined to
  it, `{ frame, mod, name, value, previous }`, one event a change in the order they were set. A filter keeps a
  listener to one mod's flags (`mod`), one flag (`name`), or both. A flag set before the event in a frame (in
  `update`) is told that frame, one set after it the next. Not told when the data becomes another slot's or none:
  `save.loaded` says that, and changes not told yet are dropped with the data. 1024 changes, every mod's together,
  wait to be told at most: a set to another value past them is refused (`LimitError`, nothing changed), so every set
  that passed is told; a mod that sets more in one frame goes on at the next.
- Longshot's inspector shows each mod's save flags and their values, and sets one (`inspectSaveFlags`,
  `setSaveFlag`: [system mods](system-mods.md)).

In the fake game, `game.storedFlags(slot?, mod?)` shows them as stored (the playthrough's, or a slot's committed ones;
the tested mod's, or another mod's by its id).

## A mod's own save folder

The player's own saves are the game's files where they always were, byte for byte what the unmodded game and the
emulators read, and nothing of a mod's is written beside them. A mod that changes progression (a randomizer, a new
quest) keeps away from them by declaring

```toml
saves = "separate"
```

Then, whenever it loads, the game plays in **a save folder of the mod's own**, and the player's own saves are never
opened: its save slots, the game's work copies and every mod's [`save` data](#save-and-the-games-saves) are that
folder's. A mod that holds `save.flags` (it adds flags to the game's own save) plays in its own save folder too,
whatever its `"saves"` says, and that folder is marked **not vanilla-compatible**: its saves are never offered to the
player's own. (The API's names, `saves.profile()` and `SaveProfile`, are older than this guide's: a "profile" is the
launcher's.)

```js
import { saves } from "longshot/storage";

const p = saves.current();       // { id, separate, vanillaCompatible, name }
if (!saves.profile(`seed-${seed}`)) ui.toast("Restart the game to play this seed");
```

- **`profile(name)`** chooses the save folder this mod plays in from the next start: one per seed or room
  (`"seed-12"`: 1 to 64 of letters, digits, `-`, `_`, `.`, not beginning or ending with `.`), or with `""` its base
  one. The folder is chosen when the game starts, before it reads a save, so the running game keeps the one it started in; the
  call returns whether that already is the one asked for. The name is kept with the player's saves folder, for every
  later start until changed. A mod without `saves = "separate"` or `save.flags` gets `ContextError`.
- **`current()`** is the saves the game plays with: `id` (`"default"` for the player's own, or the save folder's
  name), `separate`, `vanillaCompatible`, `name` (the one this mod chose that is playing, else null). The folder's
  mods are in its `id`.
- **Which folder.** The mods that load with `saves = "separate"` or `save.flags` together make it, each with the name
  it chose: a randomizer alone plays in `mooki~rando@seed-12`, with a second such mod in `a~b+mooki~rando@seed-12`.
  Turning one of them off plays in another folder; the one with its flags is never loaded without it. It is
  `save/.profiles/<name>/` in the saves' folder: a launcher profile's `saves/` when the game plays one, so each
  launcher profile has its mods' own save folders apart.
- `storage.profile` (above) is the launcher profile's (its mod list's), not the mod's own save folder's.
- In the fake game, `game.saveProfileName` is the name this start plays in (null until set) and `game.saveProfileNext`
  what `profile(name)` asked for.

## Migrating your data

Each scope carries a **data version**, a number of yours: 0 until you set one. When your data changes shape between
versions, give the new shape a new number and migrate data that has an older one:

```ts
import { save } from "longshot/storage";

const DATA_VERSION = 2;
function migrateSave() {
  const from = save.dataVersion();
  if (from === DATA_VERSION) return;
  if (from === 1) {                               // 0.1.0 kept a list of names; 0.2.0 keeps { name: frame }
    const done = save.get("done");                // (a Value: its shape is checked, not assumed)
    const names = Array.isArray(done) ? done.filter((n): n is string => typeof n === "string") : [];
    save.set("firstDone", Object.fromEntries(names.map((n) => [n, 0])));
    save.remove("done");
  }
  save.setDataVersion(DATA_VERSION);
}
migrateSave();                  // a slot may be loaded when the mod starts
save.loaded.on(migrateSave);    // and another one after every load
```

`global` and `profile` can be migrated once, when the entry module runs. `save` is a different slot's data after every
load: migrate it when the mod starts and at `save.loaded`, as the [save-tally example](examples/save-tally)
does. A function that migrates one `Store` can take any of the three.

Data written by a **newer version of your mod** than the one running (a player went back a version) is never handed to
the older one: every call on that scope throws `NewerDataError`, whose `scope` and `version` say which scope and which
version wrote it (its message names both versions), and the file is kept exactly as it is, for the newer version to find
again. The same holds for data from a newer Longshot (its `version` is the mod version in the file, or `unknown`).
Catch it if your mod can work without that scope. For `save`, the file stays in the slot it was read from: when the game
saves that playthrough to another slot, that slot keeps none of your mod's data.

A save keeps nothing of `storage.save` that your mod never touched in that playthrough, and leaves no file of another
playthrough in the slot either: a new game saved over an old slot starts that slot's data empty.

## Testing it

The fake game keeps storage the way the game does, and a test drives the game's save moments:

| Call | What it does |
|---|---|
| `game.saveGame(slot)` | The game saves into the slot (default: the playthrough's own, else 0): `save` is committed to it |
| `game.loadSlot(slot)` | The game loads the slot: `save` holds its committed data, and `save.loaded` fires at the next frame |
| `game.reload()` | The game goes back to its last save: changes since are dropped (`save.loaded` fires) |
| `game.copySlot(from, to)`, `game.deleteSlot(slot)` | As the launcher or the file select does it |
| `game.toTitle()` | The title screen: no playthrough (`save.loaded` fires with `slot: null`, when it was not there already) |
| `game.saveSlot` | The playthrough's slot (what `save.slot()` answers the mod), or null on the title screen |
| `game.storedData(scope, slot)` | What is stored, as plain values: `"global"`, `"profile"`, `"save"` (the playthrough's), or `"save"` and a slot (that slot's committed data) |
| `game.seedStorage(scope, data, { dataVersion, modVersion, slot })` | Data as an earlier (or later) version of the mod left it |
| `new FakeGame({ modDir: game.modDir, manifest: game.manifest, storage: game.storageSnapshot() })` | A restart: the same disk, a new run |

[save-tally's tests](examples/save-tally/test/tally.test.ts) use each of them.

## On the disk

Without a launcher profile, all three scopes live under the user folder, beside the game's `save/` folder.

```
<user folder>/modstore/
  global/<owner>~<name>.json                         global
  profile/<list>/<owner>~<name>.json                 profile; <list> is "default" or "list-<16 hex digits>"
  save/<user id>/slot_NN/<owner>~<name>.json         save, of save slot NN
  save/<user id>/slot_NN/.profiles/<profile>/<owner>~<name>.json
                                                     save, of slot NN of a save profile (below)
```

A launcher profile keeps the `save` scope under `<profile>/saves/modstore/`. An installed pack has two
roots of its own. Here `<pack>` stands for `<profile>/modpacks/<folder>`.

| Scope | Directory in a pack |
|---|---|
| `global` | `<pack>/modstore/global/` |
| `profile` | `<pack>/modstore/profile/default/` |
| `save` | `<pack>/saves/modstore/save/<user id>/slot_NN/` |

Each pack has one list, so its profile directory is always `default`. Moving the pack leaves its stored data
reachable. When backing up a pack, keep both `modstore/` and `saves/` with it. Copying just the game's
`saves/save/` omits the mods' per-slot data.

The user folder is the one the game keeps its saves in (`~/.local/share/longshot` on Linux, `%APPDATA%\Longshot`
with the launcher on Windows: [where Longshot keeps saves](../user/updates-and-saves.md#where-longshot-keeps-them)). Each file is
one mod's scope, as JSON:

```json
{"format":1,"mod":"local/save-tally","modVersion":"0.2.0","scope":"save","slot":0,"dataVersion":2,"data":{
"firstDone":{"example.first-goal":1}
}}
```

`format` is Longshot's (1); `modVersion` the version of the mod that wrote it; `dataVersion` the mod's own number; `data`
the keys, in byte order, one a line (the empty key `""`, first, is the [save flags](#save-flags)'). A profile's file also names its list (`"profile"`). A file is written whole or
not at all (written beside itself as `.hosnew`, flushed, then moved over the old one). One that cannot be read as such
a file is kept aside as `<file>.bad` and the scope starts empty, with a warning in the game's log.

The `<list>` of a profile is `list-` and the FNV-1a 64-bit hash, in hex, of the path of the profile's `profile.json`
(with `/` for `\`), and the file says the path.

## For the launcher

The launcher copies, imports, exports and backs up the game's slots ([moving your saves](../user/updates-and-saves.md#moving-saves)); the mods' data
of a slot is `modstore/save/<user id>/slot_NN/` beside them, and should go the same way:

- **Copying slot A to slot B**: replace `slot_BB/` with a copy of `slot_AA/` (or remove `slot_BB/` when A has none).
- **Deleting a slot**: remove its `slot_NN/`.
- **Importing saves from an emulator or Hookshot** replaces the slots: remove `modstore/save/<user id>/` of each slot
  replaced, since that data belonged to the playthrough that was there. Emulators run no script mods, so an export
  takes nothing of `modstore`.
- **Backups** of the save folder should take `modstore/save/<user id>/` with them, and an undo put both back.
- **Copying a save between instances** takes `modstore/save/<user id>/`; `global` and `profile` stay with the PC and
  the list.

The game keeps the slots and their mod data together itself (its deletions, loads and saves are seen at its file
calls), so the launcher only has to when it moves files with the game closed.

**Save profiles** live inside the saves folder's `save/`, in a dotted folder that is no user's saves:

```
<saves folder>/save/.profiles/
  names.json                       {"format":1,"names":{"mooki/rando":"seed-12"}}: each mod's profile(name)
  <profile>/save/<user id>/        the profile's game saves, laid out as the player's own
  <profile>/save-work/             their work copies
  <profile>/profile.json           its record: {"format":1,"profile":...,"vanillaCompatible":...,"owners":{...},"mods":[{"id","version"}...]}
```

`<profile>` is the owning mods' ids in order (`/` as `~`), each with `@` and its name, joined by `+`; past 120 bytes,
`p-` and 16 hex digits of the FNV-1a hash of that. `profile.json` is written at each start in the profile: every mod
that loads, with its version (the log says what changed since the last start). A tool that copies the player's saves
leaves `.profiles` out of an emulator's copy; one that offers a profile's saves to the default profile offers none of a
profile whose `vanillaCompatible` is false.

The mods' save data of a profile's slots is not in that folder: it is in the one store above, slot NN's
`modstore/save/<user id>/slot_NN/.profiles/<profile>/`, so copying or deleting a slot's `slot_NN/` takes the profiles'
data of that slot with it. An older Longshot kept it in `<profile>/modstore/save/`; the start that plays that profile
moves it once: each file is written into the store, then deleted. A file the store already has is left where it was,
never overwritten, and the folders emptied are removed. The profile's game saves stay where they are.

## What a game run must confirm

These checks depend on the game's save and load paths.

- **Reads and reloads.** Opening a slot's `progress.sav` for reading tells the storage service to load that slot. File select previews normally read `caption.sav`. A path that restores a game from memory without reading `progress.sav`, such as a game-over recovery, would leave the working mod data unchanged.
- **Slot creation.** Longshot uses the title screen to recognize a new playthrough. If the game cannot report its state for a frame, Longshot may have missed the title screen. Until Longshot sees it for the first time or sees it again after such a gap, creating a different slot while one is loaded can start a new game with empty mod data. A pending save for that slot or an active write for the current playthrough keeps the working data.
- **Save profiles.** With a `saves = "separate"` mod on, the log says `fs: the saves are kept in ...` with the
  profile's folder before any save is read, the file select shows no slot of the player's own, and a save made there
  lands in `save/.profiles/<profile>/save/<user id>/` while the player's own `save/<user id>/` keeps its bytes. The
  sandbox (Linux and Windows) lets the game make and write the dotted folder inside `save/`.
