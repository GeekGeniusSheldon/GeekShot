# Hot reload and dev mode

A script mod that is a **folder** in the profile's `mods` folder (or a development mod of `Longshot.exe mod run`) reloads by itself when its files change, for every player
and with no setting: edit, save, and the game compiles and runs the new code a moment later (no build step), without a
restart and without leaving the place you were testing. The same watch picks up what the launcher does while the game
runs (a mod added, updated or removed, a switch changed in the profile's `profile.json`). The example is
[rupee-alarm](examples/rupee-alarm).

The [mod inspector](system-mods.md#the-mod-inspector) (F8) reloads a folder mod by hand: its **Reload** button.
<kbd>Shift</kbd>+<kbd>F8</kbd> reloads every folder mod at once (running, failed or stopped); an action on F8 is not
pressed by it, so the inspector does not open. Your
mod's `log.debug` lines are always in the game's log (`mod runtime: <id>: debug: ...`); the inspector's Log tab filters
them by level.

**Dev mode** is the game started by `Longshot.exe mod run`, or a [test run](testing.md). All it changes is `dev.enabled()`,
which is true in it: a mod's permissions, budgets, limits, reloads and log are the same.

`HOS_MODS_WATCH=0` turns the watching off (for an A/B: a change then waits for the next start, the inspector's
Reload or Shift+F8); `HOS_MODS_WATCH=poll` makes the game walk the folders itself every 2 s
instead of being told by the builder.

## Dev runs: `Longshot.exe mod run`

`Longshot.exe mod run [folder]` ([run](tools.md#run)) checks the mod, then plays the launcher profile through the
builder with the mod's folder **linked in, not copied**: the game reads the folder where it is, in place of a mod of the
same id in the profile. The game starts in dev mode (`--mod-dev`). The game reloads the mod when a file changes: a
folder outside the profile's `mods/` is walked every 2 s. The command ends when the game does. `Longshot.exe mod reload`,
`restart`, `log`, `status`, `eval` and `test --live` reach the running game ([the running game](tools.md#the-running-game)).

## What a reload does

The builder watches the profile's `mods` folder and its `profile.json` for the game, which it runs in a sandbox: it
walks the folder every second and tells the game what changed (the channel's `mods_changed` events), so the game does
nothing while nothing changes. The game asks the system for no change notices of its own: with no builder that watches
(or with `HOS_MODS_WATCH=poll`) it walks the folder and the list every 2 s instead. The development mods `Longshot.exe mod run` gives it (`LONGSHOT_DEV_MODS`) are outside that folder: they
are walked every 2 s. Mods the launcher installed from the portal (source mods, kept in the builder's cache) never
change in place and are not watched: an install or an update reaches the game through `profile.json`. A change to a folder
mod's files, once the folder has been still for 0.3 s (an editor or a copy still writing changes them each walk), is
checked against what the mod started with (by name, size and time; dot files, `node_modules/` and [theme files](themes.md) (`*.theme.toml`, which show without a reload) anywhere, and `src/` and
`test/` at the top unless the entry is in them, are left out: a mod whose entry is `src/main.ts` has `src/` watched). Changed, at the end of a frame:

1. each TypeScript module of the mod's folder (not `test/`, `node_modules/` or dot names) is compiled first. One that
   does not compile stops the reload there: the old instance keeps running, untold, and the error is in the log
   (`script runtime: <id>: not reloaded (...): its new code does not compile: src/main.ts:3:7: ...: the old instance
   keeps running`), on the mod's row of the Mods tab ("Running. Its new code does not compile, the old code still
   runs: ...") and in the inspector's status. The next change that compiles reloads it as below and clears the error;
2. `dev.reloading` fires (order 18, after `update`, the settings' and permissions' events and the input's), with
   `{ reason: "files" }`, or `"request"` for the inspector's Reload and Shift+F8;
3. the values the mod keeps with `dev.keep` are taken (as JSON);
4. the mod stops as when it is turned off ([lifecycle](scripting.md#when-the-player-turns-your-mod-off), without `stopping`): every subscription and timer ends, its UI is unmounted, its Promises stay
   pending for ever, and what the `dev.reloading` listener asked to write is not made;
5. its entry module runs again from its files, in a new runtime, at the next frame (each changed TypeScript module
   compiled again; the others come from the cache), with
   `script runtime: <id>: reloading (its files changed)` in the log.

The game's state, the mod's [storage](storage.md) and its [settings](settings.md) stay as they are: a reload is the
same mod starting again in the same game. Its `mod.toml` is not read again: a change of its permissions, settings or
entry takes a start of the game again (close the game and `mod run` again). It starts with the permissions granted *now*: one the player took back in the Mods
tab since is not there, and one they granted is.

A mod whose entry failed, or that stopped (its faults, or a reload's new code that throws), stays watched: its next
change starts it again (or the inspector's Reload does), with `script runtime: <id>: starting again (...)` in the log.

A script mod turned on, or added, while the game runs starts at once: the sandbox is off by
default. In a game started with `HOS_SANDBOX=1` that the system could not confine, its row says "the game is not confined: a script mod waits",
and the log's `sandbox:` lines say why.

A **packed** mod (`.lsmod`) the launcher replaces while the game runs is unpacked again and reloaded the same way, when
its switch takes effect at once (a script and nothing else) and its `mod.toml` is the same; otherwise its line in the
Mods tab says to restart. A change of a mod's `mod.toml`, `exefs/`, `native/`, `sites.toml` or `cheats/` is never applied
while the game runs: the Mods tab says "Changed while the game runs: ... Restart the game to apply it". In a co-op room
(once co-op is built) nothing is applied until the room lets the mods go.

## Mods added and removed

A mod added to or removed from the profile while the game runs (a folder or a `.lsmod` in `mods/`, a store mod the
profile pins or drops) is added to or taken out of the Mods tab, when it brings **scripts, or data alone** (game files,
ReShade presets, textures, [Menu themes](themes.md)) and nothing a start makes:

- one that is added is on or off as a start would have it (a mod the profile does not name is off), asks for its
  permissions as at a start, and switches at once, with no restart offered. A mod waiting for it as a dependency loads;
- one that is removed is stopped (`stopping`, reason `disabled`) and its row goes; the mods that need it stop. Its
  entry stays in `profile.json`, so it is as it was when it comes back.

These wait for the next start, and the tab says which: an added mod with code (`sites.toml`, `exefs/`, `native/`,
`cheats/`), its own save folder or save flags, a game language, a content module, a `recipe.json` (it sizes what a
start makes), a script with game files or textures, nothing at all, or an emulators' layout mod with more than `romfs/`; a mod that one of those needs; and the removal of a mod
that plays and could not have been added this way. **Restart now** is offered for them.

A mod that looked for an optional dependency once, at its start, does not see one added later.

A mod that joined and then gains something a start makes (its copy was still being made) is stopped, read again and
held for the next start. A store mod the profile adds that the store does not hold whole offers **Restart now** too.

`HOS_MODS_WATCH=0`, a safe start and the game's test mode add and remove nothing.

## ReShade presets

A folder mod with the `gfx.shader` permission has its `reshade/` folder watched too, script or not: a change there reads
the [ReShade presets](reshade.md#changes-while-the-game-runs) again and compiles the one in use. It reloads no script.

## Mods of game files

A mod of `romfs/` files or [typed patches](files.md) alone (a manifest mod with no script, content module or code, or
an emulators' layout mod with only `romfs/`) is switched, added and removed while the game runs: the file layers are
built again, and what changed is served from its next load.

**A file the game already holds is not read again, and no game run has yet seen a visible change from a file mod switched,
added or removed while the game runs.** After leaving an area and returning, the game read only a few of a mod's files
again. A restart applies all of it. When the map you are in had loaded one of the files, the Mods tab
[says so](#files-content-and-patches).

It is all or nothing. When one of its files needs a larger entry in the resource size table than the game read at its
start (a file grown past the game's own, or a new one), none of the mod is served: the tab says it applies at the next
start, and offers **Restart now**. A path whose served file left, with only such a larger one under it, is the game's own
file until the next start, which is offered too.

While the Mods tab's order or a waiting switch differs from the start's, the layers stay as they are: a mod switched on
waits, one switched off or removed is still served (the tab says so), and both apply once the list is as it was.

A switch that changes a file a content module below the mod read ([ordered
reads](content.md#in-the-content-module-ordered-reads)) waits for the next start too, as what that module declared was
made of the file as it was: a mod switched on is not served, and a mod switched off keeps the layers as they are (other
switches wait with it). A module that read more files than a plan keeps (8192) counts as having read every file:
every such switch above it waits. The log names the module and the file; the tab offers **Restart now**.

## Texture packs

A folder mod with the `gfx.textures` permission has its `textures/` folder watched: a change there, or a switch of the
pack, reads the [texture packs](textures.md#changes-while-the-game-runs) again.

## Files, content and patches

> **Not in this Longshot yet.** A new version of a mod that is already there (a package replaced in place, a pin moved
> to another version) while the game runs applies at the next start. `profile.json` is read again when it
> changes: a switch it changed is applied while the game runs. A change of a mod's `mod.toml`, `exefs/`, `native/`,
> `sites.toml` or `cheats/` checks the mods' code against the build again, and the Mods tab offers **Restart** to
> apply it.

A **folder** mod's files the game serves are rebuilt while it runs too: its `romfs/` files, its
[typed patches](files.md) (`patches/`: by path, rows, placements, texts) and its [content module](content.md). Once a
change in such a mod's folder has been still for 0.3 s the game builds the file layers again, on a thread of its own
(`lsmod-layers`) so the game keeps running; the new files are served once all are built, and a change made meanwhile is
built after it. A content module's scripts still run on the game's thread first. What is the same as before is found made in `modcache/`, not made again,
so only what the change touches is made: the patched file of that path, the pack a member goes into, the content
module's outputs when its scripts changed (it runs again), and those of a content module below the changed mod that
read a file the change touched ([ordered reads](content.md#in-the-content-module-ordered-reads): it runs again too).
The log says each path served anew:

```text
mods: hot reload: Life/LifeParameters/Enemy_Octorok.game__life__LifeParameters.bgyml changed: served anew from its next load
mods: hot reload: local/tougher-octoroks: rebuilt while the game runs, 1 paths served anew from their next load, 0 held to the next start, 12 ms
mods: hot reload: rebuilt off the game's thread in 12 ms, 1 ms of work on it
```

A file's new bytes are served from the next time the game reads it. **A file the game already holds is not read again**,
and a file it has open keeps reading the old one. Which files the game reads again, and when, is its own: after leaving
an area and returning it read only a few of a mod's files again, and **no visible change has been seen in a game run**.
Restart the game to see all of a change.

**Removed while the layers are held.** While the Mods tab's order or a waiting switch differs from what the layers
serve, they are not built again. A file of theirs that is removed (its mod's folder deleted) is served as the game's
own at once; what else changed applies once they are built. When the removed file went into a merged one (a member, a
patch, one copy of an archive several mods have, a whole pack whose changes went into others), every merged file is the
game's own until then: which of them hold something of it is not kept.

**A file the game had loaded.** When a rebuild changes a file the game opened since it started (a skin, a model, an
enemy's parameters), the Mods tab says **Parts of this change may need a restart to show**, with nothing to press, until
the next start, and the log says the same:

```text
mods: 1 changed path was loaded by the game (Model/Made_Up.bfres.zs): parts of this change may need a restart to show
```

The game may keep a file across maps, so one opened on an earlier map counts too, and the line may show for a file the
game would have read again by itself. In a long session that has opened more files than are noted (12,288), every
changed file counts. The map is not reloaded for you, in dev mode either: entering it through the game's own map change
can start a story event.

What it does not do while the game runs, each said in the log and on the Mods tab:

- **A file that needs a larger entry in the resource size table** than the table the game read at the start (it reads
  it once): one that grew past what the game sized it for, or a new file. It keeps its old bytes until the next start,
  which makes the table again. Changing a value without growing the file (a number, a name of the same length) applies
  on next load; adding keys, rows or text does not until the restart. When the reload ran content modules again,
  nothing of it is used, no file either (one that fits may be what a module below read): every content module keeps
  what it declared before, and its outputs, the files served stay as they were, and the tab offers **Restart now**.
  The log says which file:

  ```text
  mods: hot reload: local/tougher-octoroks: RSDB/ActorInfo.Product.100.rstbl.byml.zs needs more room than the game has for it: this reload, its content modules' changes and its files, waits for the next start
  ```

  Those modules run again at the next reload, and the files and what they make are used once a reload holds no file
  back. "Stay as they were" is what the layers serve, a path for each file: a loose file of your mod's `romfs/` is
  read from your folder whenever the game opens it, so one you edit in place gives its new bytes at the game's next
  open of it, reload or not. A patch (`patches/`) and what a content module makes are kept in `modcache/` and stay.
- **A move in the Mods tab since the start**, or a switch that waits for a start: the layers are the start's, so changes
  wait for the next start until the list is as it was.
- A packed mod (`.lsmod`) changed in place and a mod's `mod.toml` are as at the start.

## Source maps

The game compiles a TypeScript module to JavaScript whose lines are the compiler's, not yours. It keeps the source map
of each module it compiles, so its stack lines name your file, line and column: a fault's line in the log and on F8, a
`log.warn(err)` or `log.error(err)` with the error's stack, and the [mod inspector](system-mods.md)'s logs.

```text
script runtime: mooki/tracker: fault in longshot/game update listener: TypeError: cannot read property 'life' of null (at tick (src/main.ts:12:5))
```

- A TypeScript module needs nothing of you: its map is made with it, kept with it in the cache (`modcache/js/`), and
  read only when a line of your mod holds a frame of that module.
- A module that does not compile is the mod's fault at its start, named by its place (at a reload the old instance
  keeps running instead, the error shown: above):
  `src/main.ts:3:7: Expected a semicolon or an implicit semicolon after a statement, but found none`.
- A JavaScript module made by a tool of your own (a bundle from esbuild) can ship its own map: the one its last line
  names (`//# sourceMappingURL=bundle.js.map`, a path relative to the module, or a `data:application/json;base64,`
  URL), else `<module>.map` beside it. Inside the mod's folder only, 8 MB at most, version 3 (not an index map with
  `sections`). A map that cannot be read is said once in the log (`the source map of lib/bundle.js is left out: ...`)
  and the lines keep the module's own places.
- `info` and `debug` lines are not looked at: log the error with `warn` or `error` to get its places mapped.
- The fake game (`Longshot.exe mod test`) runs the same engine and compiler, and maps a fault's stack and a warning
  the same way.

## Keeping state across a reload

```ts
import dev from "longshot/dev";

const state = dev.keep("state", () => ({ told: false, alarms: 0 }));
state.alarms += 1;   // the same object for the rest of this instance
```

`dev.keep(key, init)` gives the value kept under `key` by the last instance of the mod in this session, or `init()`'s
when there is none (a first start). Within an instance it is the same object each time, so
changing it changes what is kept. At a reload it is copied as a [value](reference.md#values) (JSON), so keep plain data:
a function, a `Map` or a class instance is not kept (the log says so, and the next instance gets `init()`'s). Keys are
1 to 256 bytes, 256 keys a mod. It works the same with dev mode off (every player's reloads keep the values too);
`dev.enabled()` says whether dev mode is on.

`dev.reloading` is the place to save what a reload would lose, or to log what the instance did.

## Reload by hand

The mod inspector's **Reload** reloads the folder mod chosen in its table, as a change of its files would (`reason:
"request"`), and starts again one that failed or stopped. A packaged mod and a built-in one have no Reload. It works with
`HOS_MODS_WATCH=0` too, where nothing reloads by itself.

The Mods tab's switch, off and on, is the other way to start a folder mod again: from its entry in a new runtime
(`stopping` first), with no `dev.keep` values carried.

## Timers

Timers are there with or without dev mode, and end with the instance like every subscription:

| Call | Counts | Fires |
|---|---|---|
| `after(seconds, fn)` of `longshot/time` | real time | once, at the first acquire phase after `seconds` |
| `every(seconds, fn)` of `longshot/time` | real time | each `seconds` (a late frame does not make it fire twice) |
| `after(seconds, fn)` of `longshot/game` | game time: only in play, not while paused, in menus, loading or movies | once (needs `state.read`) |

Each returns a `Subscription` (`off()`, or `using`), counts among the mod's 1024 subscriptions, and is called in the
acquire phase after `frame` and `storage.save.loaded`, before `update`, in the order they were made; a timer made by
one of them waits for the next frame. `seconds` is 0 to a year (`every`: more than 0).

## In the fake game

`new FakeGame({ dev: true })` is dev mode (`dev.enabled()`), and `await game.hotReload()` makes a reload as above:
`dev.reloading`, the kept values, everything the instance made ended, its entry run again. `game.reloads` counts them.
`frames(n, { dt })` moves both clocks; game time only while `state().mode` is `play`.
