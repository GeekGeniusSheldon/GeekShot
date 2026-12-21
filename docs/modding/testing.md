# Testing your mod: the fake game and the real game

A mod's tests are one file format, run in two places:

| | The fake game | The real game |
|---|---|---|
| Command | `Longshot.exe mod test` | `Longshot.exe mod test --game` (or `--live`), the game started in its test mode (`--mod-tests <folder>`), or `dev.py game-tests` in a Longshot checkout |
| What runs it | the builder: the game's own script engine and API services, the game under them faked in Rust | Longshot itself, in its test mode |
| Needs | nothing more: no game, no dump, no Node | the game, a save, a few minutes |
| `game` is | a `FakeGame`: you set up any state (actors, hits, texts) | the game, through the API: you reach a state by playing |
| Good for | every change, in seconds | confirming the mod does what it should in the game |

**The fake game runs the mod's code and its tests on your PC, as `npm test` does**: outside the game's sandbox. Run
`Longshot.exe mod test` only on mods you trust ([what the tools run](tools.md#what-the-tools-run-on-your-pc)).

The fake game is not a stand-in written in another language: `mod test` runs your mod on the game's own engine
(QuickJS-ng), compiled by the game's own compiler (oxc), through the API's own services, the same code that runs it in
the game. What is faked, in Rust, is the game under the services: its world, Link, actors, the pad, the camera, the
UI's renderer, the disk, the network. So an API call checks its arguments, its permission and its feature exactly as in
the game, and fails the same way.

Write each test once. Most tests can run in both places; the setup API below is how a test gets to the state it
needs in either. A test that needs something only the fake game can make (a made-up actor, a hit of exactly 4) says so,
and runs only there.

## A test file

Tests live in `test/**/*.test.ts` (or `.tsx`, `.mts`, `.js`, `.mjs`). `mod test` also reads `tests/` and a `*.test.ts`
beside the sources in `src/`, which the game's test mode does not, so keep to `test/` for both. None of them ships in
the mod's package. `Longshot.exe mod init --test` starts a mod with one, `test/main.test.ts`. The default export maps
each test's name to a function, or to an object with options:

```ts
import type { Tests } from "longshot/testing";

export default {
  // in both places: the save loaded, then a teleport and a look at what the mod logged
  "logs the map it enters": async (game, assert) => {
    await game.loadSave("kokiri-start");
    await game.teleport("HyruleField_Child");
    await game.waitFor(() => game.logs.some((l) => l.text === "entered HyruleField_Child"), 300);
  },

  // the fake game only: it makes up an actor and hits it
  "counts a hit": { fake: true, run: async (game, assert) => {
    game.enterMap("test-field").setActor("deku", { type: "Enemy_DekuBaba", life: 8, maxLife: 8 });
    await game.frames(1);
    game.damage({ target: "deku", hit: 4 });
    await game.frames(1);
    assert.equal(game.logs.at(-1)?.text, "deku: 4 left");
  } },

  // the real game only, and a minute at most (in game frames)
  "lights a bomb": { game: true, timeout: 3600, run: async (game, assert) => { /* ... */ } },

  // not run, with the reason in the results
  "casts a ray": { skip: "world.ray is not in this build", run: async () => {} },
} satisfies Tests;
```

| Option | Meaning |
|---|---|
| `fake: true` | runs only in the fake game (the real game reports it skipped: "fake game only") |
| `game: true` | runs only in the real game (the fake game reports it skipped: "real game only") |
| `timeout` | the frames the test may take in the real game (default 3600, a minute at 60 fps) |
| `skip` | never runs; the reason is reported |

Inside a test, `game.isReal` tells the two apart, and `game.skip("why")` ends a test as skipped (a feature the build
lacks: `if (!game.hasFeature("world.ray")) game.skip("world.ray is not in this build")`).

Import only types from `longshot/testing` in a test (`import type`): it is a module of declarations, which
`Longshot.exe mod types` writes into `types/longshot-testing.d.ts` for your editor and tsgo; nothing of it runs. A test may import your
mod's own modules by their real name (`../src/format.ts`), as your mod's own imports do.

## The setup API

The same calls in both places. In the fake game they set its state; in the real game they act through the API and the
controller, and wait for the game to answer.

| Call | The fake game | The real game |
|---|---|---|
| `await game.loadSave(name)` | Link where the repository save puts him (`kokiri-start`: Kokiri Forest, child, 3 hearts) | goes on once in play when the run started from that save (`--save name`); skipped otherwise. The game cannot load a save on request |
| `await game.teleport(map, position?)` | `enterMap(map)`, then Link placed | the Debug tab's teleport to the destination with that map, the load waited for, then `player.setPosition` |
| `await game.setPosition(pos)` | Link placed | `player.setPosition`, two frames waited |
| `await game.switchAge(age)` | the map entered at that age | the Debug tab's Switch age, the reload waited for |
| `await game.press(button, frames = 6)` (`button` a `PadButton`, `"a"` or `"dpadLeft"`, or a replay's name, `"A"` or `"LEFT"`, any case; another throws `TypeError` at the call) | the button held on the fake pad | held through a filter on what the game reads (`input.pad.intercept`) |
| `game.hold(button, frames)`, `game.release()` | held from the next frame, not waited for | the same |
| `await game.replay(script)` | a replay played on the fake pad | the same replay, frame for frame |
| `await game.record(frames)` | what the game read, as a replay | what the player holds (before any filter, so not the setup API's own presses): play a route once by hand, replay it in a test |
| `await game.waitFor(event \| predicate, frames = 600, filter?)` | an event's next payload (`"actors.damaged"`, `"game.mapLoaded"`, `"game.textShown"`), or a predicate's first truthy value | the same, subscribed through the API |
| `game.state()`, `game.player()`, `game.actors(query?)` | the fake game's state | `game.state()`, `player.state()`, `actors.list()` |
| `game.give(item, count?)` | as `items.grant` would | `items.grant` (the runner holds it, so your mod need not) |
| `game.setFlag(name, value)`, `game.flag(name)` | the fake game's flags (a name set is made) | `game.flags.set` / `get`: only a flag the game's list has (another name is `UnknownNameError`). A flag of your mod's own for a test to set is a [content flag](content.md#flags), named `":Seen"` by its id in both |
| `game.setPlayer({ life, rupees, position, airPeakY })` | Link's fields (a position given puts his `airPeakY` at its y, as he stands; `airPeakY` after it, the top of a jump he is in) | `player.set`, `player.setPosition`; `airPeakY` (and `velocity`) throw `FakeOnlyError`: make a real jump or drop (`game.press`, `player.setPosition` up high) and reset it with `player.resetAirPeak()` |
| `game.logs`, `game.faults` | your mod's log and faults | your mod's log and faults from its start (the test mode keeps the last 4000 lines) |
| `await game.frames(n)`, `await game.start()` | steps the fake game | waits `n` frames; `start()` waits for play |

The fake game alone also gives `game.speedRate`: Link's speed rate as his next update takes it with his gait now (1:
his own), the Cheats mod's Movement speed times the mods' rates on every path and their rates for his gait
(`player.setSpeedRate`); in the real game, compare `player.state()`'s `position` over a walk instead.
`game.setGait(gait)` (`"walk"`, `"run"`, `"sprint"` or `null`) makes Link move at that gait from then on, as the
game's speed sites would class him: `player.state().gait` reads it (while a mod wants his gait: one requires
`player.state.gait` or holds a rate for a gait, as in the game) and `game.speedRate` is the rate for it. In the real
game, walk or run him (`game.press`, a replay's stick) and read `gait`. `game.setEquipment(slot, item, { worn })`
makes him wear `item` in a slot (`"weapon"`, `"shield"`, `"tunic"`, `"accessory"`, `"boots"`; `item` the actor's
name, `null` for nothing; `worn`, true when left out, whether the mask or the boots are on), as his `PlayerStatus`
flags show it: `items.equipmentChanged` tells the change at the next frame. In the real game, `items.setEquipment`
and `setEquipmentWorn` make the change. Both throw `FakeOnlyError` there. `game.lockOnBlocked`: whether Link's
lock-on is blocked now (`player.blockLockOn`); in the real game, hold the target button and read `player.target()`.
And `game.scriptTime`: your mod's script time in each frame since it started, `{ frames: [ms,
...], maxMs }`, as the runtime counts it for the [budgets](scripting.md) (its callbacks', its UI flushes' and its
collector's), on the OS's CPU clock for the script's thread (the fake game's own clocks are the test's, and never run
out a budget): CPU time, not the wall's, so a busy PC's wait for a core is not in it. A ceiling on it is multiplied by
`game.cpuScale`, how much slower this PC runs a fixed piece of work now than the project's dev PC quiet (at least 1), so
a busy PC moves the ceiling with the mod's time and a real 2x slowdown still fails. It is this PC's time, so a ceiling on it is a cost check with room to spare, not an exact budget: system/menu's test holds a frame
of its open page under 1 ms and a tab or page switched to under 3 ms. `game.optimized` is false in a debug build of the fake game, whose script engine runs several times slower than the release's (cpuScale does not see that): hold a ceiling only when it is true, and log the numbers either way. `game.watched` says what the game reads every frame for the running mods, `{ flags, items }`: how many flags `flagChanged` and `flagsChanged` have it read (all mods together), and whether it compares the save's places (the items' watch, on while a running mod listens to `items.checked`, `checksReset` or `granted` and holds `items.read`, or holds `items.grant`): what a mod costs the game's frame while it only waits. `mod test --echo` prints what a test file logs
too, as `[test info]` lines: a cost test's numbers.

### Pause pages

Use `game.menu` in a `fake: true` test. Let the mod register its pages on the first frame.
This test runs against the [blank Test page](examples/pause-page/) with no other mod pages.

```ts
import type { Tests } from "longshot/testing";

export default {
  "Test sits between Equipment and Items and has only Back": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      const tab = { owner: "local/pause-page-test", id: "test", label: "Test" };
      assert.deepEqual(menu.pausePages, ["collection", "equipment", tab, "items", "system"]);
      menu.openPause().selectPage({ id: "test" });
      await game.frames(1);
      assert.deepEqual(menu.activePage, tab);
      assert.deepEqual(menu.pauseFooter, []);
      menu.closePause();
      await game.frames(1);
      assert.equal(menu.activePage, null);
    },
  },
} satisfies Tests;
```

| Member of `game.menu` | What it does |
|---|---|
| `pausePages` | Lists visible tabs in navigation order. Each `FakePausePage` is a lowercase stock name or `{ owner, id, label }`. |
| `openPause(page?)` | Opens a fresh menu on Items by default. A `FakePauseTarget` can be a stock name or `{ id, owner? }`. The default owner is the mod under test. `"map"`, or a page placed `{ after: "map" }`, opens the [Minus menu](pause-menu.md#a-page-in-the-minus-menu) on it; its pages are not in `pausePages`. |
| `selectPage(page)` | Jumps to a visible tab in the open menu. Pass a row from `pausePages` to target its exact owner. |
| `activePage` | Returns the current tab, or `null` when closed. |
| `pauseFooter` | Lists visible mod actions as `{ label, button, enabled }` starting next to Back. A missing shortcut gives `button: null`. Disabled actions stay in the list. Back itself is excluded. |
| `pressFooter(index)` | Clicks the action at that zero-based index in `pauseFooter`. A valid click cancels a held row, closes a dropdown and finishes text editing. Disabled or missing actions do nothing. |
| `pressFooterButton(button)` | Presses and releases `"a"`, `"x"`, `"y"`, `"zl"` or `"zr"`. Hidden and disabled actions ignore input. |
| `closePause()` | Closes the menu and discards pending presses. |
| `pauseButtons` | Lists the labels added by `pauseMenu.addButton()` on the stock System page. |

Fake turns finish immediately, including Inspector jumps and returns to a stock tab when a page
is hidden or released. Reading `activePage` only reports the selection. Advance a frame after each
change whose events you want to observe.

After `openPause` or `selectPage`, use `await game.frames(1)` to lay out the selected body,
then use `game.ui.layout(node)` or `game.ui.click(node)`. Only the selected owner's body is
drawn, even when two mods use the same local page id. Direct actions such as
`game.ui.activate(node)` reject controls on inactive pages. The fake uses a fixed
1920 × 1080 viewport. Check the native header, footer placement and transitions in the game.

With a body dropdown open, `game.menu.pressFooterButton("a")` confirms its selection.
Advance two frames to observe the change handler. A subsequent press can trigger the
page's A shortcut once the dropdown closes.

With a `ReorderList` row focused, `game.menu.pressFooterButton("y")` picks up or drops
the row unless a visible, enabled footer action reserves Y.

If a test registers its own page, pass its row from `pausePages` to `openPause` or `selectPage`.
The runner can mount a body with `page.mount(...)` and test it through `game.ui` just like the
mod's body. Advance a frame after clicking to deliver the event to the runner.

The runner follows the mod's optional `ui.pausemenu` grant.
Calling `game.revoke("ui.pausemenu")` cancels pending presses for both owners, even if you call
`game.grant("ui.pausemenu")` before advancing a frame. Restoring access leaves the page unselected.
Mounted bodies still receive pending `onLayout` and `onRange` notifications.
The runner also loses inherited access on `game.turnOff()` and follows the mod's grants again
on `game.turnOn()`. If a runner-owned list had a row grabbed, advance a frame after restoring
access to receive one `onGrab(-1)`. The cancelled move stays discarded.
A new game started with `game.fresh()` has no cached pause screen.

To test a cached screen, open a page, then call `game.setGamePaused(false)` followed by
`await game.frames(1)`. Repeat with `true` to reopen the same page. Expect one `onExit` and one
`onEnter`. Pending input from the earlier visit expires even when the same body stays mounted.
If a footer listener leaves and reopens its page, the remaining presses from that visit expire too.
The [JSX tests](examples/pause-page/test/actions.test.tsx) mount `PauseMenu`, update actions and verify
shortcut cleanup. Advance the fake game after a render before inspecting the footer.
See the [complete tests](examples/pause-page/test/page.test.ts) for cancellation, release
and reusing an id across mods. Check animations, sounds and hit targets
[in the running game](pause-menu.md#checking-a-page-in-the-game).

### The fake game is strict: a fault fails `frames()`

When your mod throws in the fake game (in a listener, a timer, its entry, a callback the API calls), the
`await game.frames(n)` that stepped through that frame **rejects** with the fault: `the mod threw in <where> at frame
<n>: <name>: <message>`. Each fault rejects once, the first in the frame that met it, so a test fails at the frame
something went wrong, not later at an assertion about its consequences. `game.faults` lists every one.

A test about a fault expects the rejection (`await assert.rejects(game.frames(1), /TypeError/)`), or asks for a
lenient game: `game.fresh({ strict: false })` starts the game again for the mod (a new world, its disk kept), and from
then on no fault rejects `frames()`: the game's own rules act on them, and you read them from `game.faults`. [misbehaving](examples/misbehaving) shows both.

A replay is `HOS_INPUT_SCRIPT`'s names timed in game frames: `"<at>:<input>[+<input>...][/<frames>],..."` (frames 6
when left out). Inputs: `A B X Y L R ZL ZR PLUS MINUS LS RS LEFT UP RIGHT DOWN`, the sticks at their edge `LUP LDOWN LLEFT
LRIGHT RUP RDOWN RLEFT RRIGHT`, an axis `LX=0.5` (`LY= RX= RY=`, -1 to 1). `"0:LUP/90,100:A"` walks forward for a second
and a half, then presses A. Or give the steps: `[{ at: 0, frames: 90, left: { x: 0, y: 1 } }, { at: 100, buttons: ["a"] }]`.

What the real game refuses: the fake game's own helpers (`setActor`, `damage`, `enterMap`, `setState`, `showText`,
`setHeld`, `game.ui`, `game.input`, `game.camera`, the storage and slot helpers, `addMod`, ...). They throw
`FakeOnlyError: game.setActor: fake game only`, so a test that uses them by mistake fails at once and says why.

### The player on your UI: `game.ui`, and the menus: `game.menu`

`game.ui` acts as the player on your mod's UI, laid out and drawn as the game does: presses, clicks, drags, the
pointer, the keys and the pad, read back as trees, boxes and pictures ([the full list](ui.md#testing-it-gameui)). The
mouse wheel is `game.ui.wheel(target, notches)`: the pointer moved onto `target` (a node, its id or a text shown; `null`
turns it where the last `hover`, `press`, `click` or `drag` left the pointer) and the wheel turned there. The UI gets
it with the next frame, as the game's input comes, and scrolls the `Scroll` or `List` under that place. `notches` count
down (1 when left out; up is negative). A whole number is a mouse's notches: each flings the list, which glides about
100 virtual px over the frames after, so step a few frames before you read `game.ui.scroll(target)`. A fraction is the
fake game's alone, since the game's renderer gives the UI whole notches today: it drives the UI's touchpad path, which
moves the list 40 virtual px a unit at once and then glides on a little. Like `game.ui` itself, a test of the wheel
runs in the fake game only (`fake: true`):

```ts
"the wheel scrolls the list": { fake: true, run: async (game, assert) => {
  const list = game.ui.find({ kind: "List" });
  game.ui.wheel(list, 3);         // three notches down
  await game.frames(30);          // (the next frame, then the glide)
  assert.ok(game.ui.scroll(list).offset > 250);
  game.ui.wheel(null, -3);        // back up, where the pointer still is
} },
```

`game.menu` sets the menus' languages (`setLang`, `setGameLang`) and reads the buttons mods put on the pause menu
(`pauseButtons`), for any mod. The rest of it (`declare`, `systemSettings`, `setRow`, `status`, `open` and the others,
each typed in `longshot-testing.d.ts`) is the Insert menu as the renderer hosts it, for the system mods that draw it
(`settings.host`, [system mods](system-mods.md)); the Mods tab's is `game.modsTab`.

### The map screens: `game.map`

`game.map` is the game's two map screens for [`longshot/map`](map.md). A page's map space is the world's x and z (a
point of the world is at `[x, z]` on any page); the pause map draws it from (640, 360) HUD pixels at one pixel a metre,
the minimap from (1180, 140) at a quarter, unless `open` or `minimap` say otherwise (`origin`, `scale`). Each change of
a screen is `map.changed` at the next frame.

```ts
"ticks a note when chosen": async (game, assert) => {
  game.map.places({ "*": { page: "Field" } });               // what pageAt answers, for any map
  game.map.page("Field", { icons: [{ kind: "chest", xz: [5, 5], placement: "00000000000000a1" }] });
  game.map.open("Field");                                    // the pause map, on its area page
  await game.frames(2);
  assert.equal(game.map.markers.length, 1);                  // the mod's markers, as the game draws them
  game.map.moveCursor({ x: 650, y: 340 });                   // focused at the next frame
  game.map.choose();                                         // chosen at the next frame
  await game.frames(1);
},
```

- `open(page, { floor, view, origin, scale })` and `close()`: the pause map; `minimap(page, ...)` the minimap (`null`
  hides it). A page opens on its first floor unless `floor` says.
- `page(page, { floors, icons })`: a page's floors and the game's icons on it (`gameIcons`), each `{ kind, xz,
  placement?, floor?, shown?, done?, drawn? }` (`shown` true and `done` false unless said; a `facility` not found yet,
  `shown: false`; `drawn` where it is drawn, its `drawnAt` and the cursor's target, while an open screen shows its area
  page; left out, `xz`), answered as the game answers `gameIcons` (an open screen first, the pause map's before the minimap's; the
  minimap shows no `skull` or `heart` but those an override shows `"always"`; a `skull` or `heart` not `done`, not
  taken, is not shown); `places({ map: { page, floor } })`: what `pageAt` answers for a map (`"*"`: any).
- `markers`: every marker the mods' layers hand the game, as it draws them (`{ layer, order, id, page, xz, floor, icon,
  done, state, pause, minimap, scale, badges, shadow }`, a PNG's icon `{ texture }`), read after a frame; `overrides`:
  the overrides of the game's icons (`{ kind | placement, show, done, screen }`, `screen` null for both) and the
  counters' totals.
- `cursor` (`{ on, snap, at }`), `moveCursor({ x, y })` (it must be on and the pause map open; `focused` when what it
  is on, within 24 pixels, changed) and `choose()` (`chosen`; false when the cursor is on nothing).
- `naviLines(lines)` and `naviSaid`: Navi's lines (`hey`, `listen`, `look`, `watchOut` until set) and what she was asked
  to say. `say` plays only in play: put Link in a map first (`enterMap`).

## In the game

The real game runs a mod's tests in its test mode. `Longshot.exe mod test --game [--save NAME] [--window]` plays your
profile in it and prints the results the way `mod test` does; `Longshot.exe mod test --live` runs them now in the game
`mod run` started ([the tools](tools.md#test)). Or start it yourself with the mod's folder:

```sh
./Longshot -- --mod-tests ~/mods/my-mod    # or HOS_MOD_TESTS=~/mods/my-mod ./Longshot
```

(`Longshot` is Longshot's own program, `Longshot.exe` on Windows: it starts the game with the arguments after `--`.) Nothing is built first: the game
compiles your `src/` and your tests as it loads them. `HOS_HEADLESS=1` runs it with no window. In a Longshot checkout,
`python -I scripts/dev.py game-tests <mod folder> [--save NAME] [--window]` does it for you, from a copy of a repository
save, as one job of the PC's queue, and prints the results the way `mod test` does ([run the game for a
test](../dev/developing.md#run-the-game-for-a-test)).

In its test mode the game:

- loads that mod alone (or every mod of a folder of mods), from where it is, in [dev mode](dev.md) (`dev.enabled()`
  true), granted what its manifest lists, as development mods (`LONGSHOT_DEV_MODS`): your profile's own mods are not loaded, and its
  `profile.json` is neither read nor written;
- loads your newest save, as Skip title screen does, and waits until Link is in play;
- runs each test file of `test/` (`*.test.ts`, `.mts`, `.tsx`, `.js` or `.mjs`), as it is, in a script runtime of the
  runner's own, beside your mod's, with a mod's budgets: a test that runs too long faults, fails, and the next one runs.
  Your tests' own code holds your mod's permissions, as the mod holds them, and no more
  ([what a test run grants](#what-a-test-run-grants));
- writes `logs/mod-tests/results.json` and `logs/mod-tests/junit.xml` in the game folder, and quits: exit code 0 when
  every test passed, 1 when one failed, 2 when the run did not finish (`HOS_MOD_TESTS_TIMEOUT`, 3600 s), its report
  could not be written whole, or a folder's path is too long for it (the game then starts nothing).

The tests share one playthrough, in file and name order: each test reaches its own state with the setup API rather
than counting on the one before. They play the game for real: use a save you can lose, and keep a test's changes small
(a test that gives items or sets flags changes that save only if the game saves it).

`game.loadSave(name)` goes on only when the run says it started from that save (`HOS_MOD_TESTS_SAVE=<name>`, which
`dev.py game-tests --save` sets); load that save yourself, so it is the newest, and set it.

### What a test run grants

A test run grants each mod it tests the permissions its manifest lists, with no prompt, but of the unsafe tier
(`native`, `memory.read`, `memory.write`, `hooks.unsafe`, `hooks.call`, `exefs`) only those the player's trust file grants that mod: running
someone else's tests never gives their mod your PC. The trust file is the `trust.json` of the profile the game was started
with (`LONGSHOT_PROFILE`); a test run reads it and never writes it. Without a profile there is none, and no unsafe
permission is granted.

Your tests' code holds what your mod holds, as it changes: an API your mod may not call throws `PermissionError` in a
test too. The setup API (`game.press`, `game.teleport`, `game.give`, `game.waitFor` and the others) holds the runner's
own permissions beside yours for its calls alone (`state.read`, `state.write`, `actors.read`, `actors.write`,
`items.read`, `items.grant`, `input.read`, `input.write`, `camera.write`, `content.read`, `mods.inspect`), so it works
whatever your manifest lists; what it subscribes to (its pad filter, the events `waitFor` waits for) keeps reaching it.
This keeps a test from passing on a permission its mod lacks; it is no sandbox against a test's own code, which can
reach those permissions through the setup API.

What your tests' code writes to the game (`flags.set`, `player.set`, `player.setPosition`, an actor's fields, an
`actors.answer` hook, `actors.spawn`) is made as your mod's own, while the mod runs and holds the permission; what the
setup API writes is made with its own permissions. When the run ends, its actors are removed, and a flag it wrote is put
back unless the game has saved it or something else (the game, your mod) has changed it since; Link stays where a test
put him, and a life of 0 a test wrote is his defeat, which is not undone. Three things do nothing from a test's code, so
test them through your mod: `memory.write`, a timer (`time.after`, `time.every`) and a rule (`longshot/rules`).

A grant your tests make (`items.grant`, `game.give`) is your mod's, as if the mod had made it: counted in
`items.pending()`, its keys the mod's (a key the mod used settles your test's grant `known`; one only your tests used
never stops the mod's own grant), given while the mod runs and holds `items.grant`. One `game.give` made is given while
the mod runs and that test run goes on, though the mod lacks `items.grant`: `game.give` needs no `items.grant` in your
manifest (your mod's other grants still do). Its Promise says what became of it, in the game too; `game.grants`, the
queue's rows, is the fake game's alone. It lasts for the test run only: when the run ends its grants go, keys and all,
so the next run in the same game starts without them, and the game keeps no record of them for a later start, so a
test's grant never comes back in play.

## What a result says

`results.json` holds every mod's tests: `{ "passed", "failed", "skipped", "exit", "mods": [{ "mod", "tests": [{ "file",
"name", "status", "message", "stack", "frames", "ms" }] }] }`, with `status` one of `passed`, `failed` (an assertion),
`error` (a throw, a timeout, a fault) and `skipped`. A mod that did not start has an `error` and no tests. `junit.xml`
is the same as JUnit XML, one testsuite a mod, for CI tools.
