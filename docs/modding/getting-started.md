# Your first mod

This tutorial makes a small script mod with nothing but Longshot: it writes Link's hearts to the log when they change,
shows them on the HUD, and turns them red at a number of hearts the player chooses. On the way it covers the mod tools
(`Longshot.exe mod`), the manifest, the game's reload, tests, a HUD, a setting, and packing the mod to share it. It
takes about half an hour, and needs no Longshot checkout, no Node and nothing installed but Longshot.

The finished mod is in Longshot's repository as
[`docs/modding/examples/first-mod`](examples/first-mod), with its tests: copy it if you would rather start from
the end.

> **The API is a preview (0.x).** Script mods run in the game, but few have been played with yet, and a new minor version
> of the API may change anything here. File mods (textures, models, texts) need none of this:
> [using mods](../user/using-mods.md) and [the file mod contract](../dev/reference/mods.md) cover them.

**Steps:** [1. What you need](#1-what-you-need) · [2. Make the mod](#2-make-the-mod) ·
[3. The manifest](#3-the-manifest-modtoml) · [4. A first script](#4-a-first-script) ·
[5. In the game](#5-run-it-in-the-game) · [6. Tests](#6-test-it) · [7. A HUD](#7-add-a-hud) ·
[8. A setting](#8-add-a-setting) · [9. Check and pack](#9-check-and-pack-it) · [Next](#where-to-go-next)

## 1. What you need

- **Longshot, with a game built by it.** The program you start Longshot with, `Longshot.exe` (`Longshot` on
  Linux, in [the folder you start Longshot
  from](../user/updates-and-saves.md#the-folder-you-start-longshot-from)), is also every mod tool:
  `Longshot.exe mod <command>` makes, checks, tests, plays and packs a mod, on the game's own manifest reader, compiler
  and script engine. The guides and the examples are in Longshot's repository, on the forge.
  [Where the launcher puts it](#where-the-launcher-puts-longshotexe) says where to find that program when the Longshot
  Launcher installed Longshot for you.
- **An editor**, any. One that knows TypeScript (VS Code, Zed, a JetBrains IDE) shows the API as you type, from the
  types the mod's folder carries.
- **Optionally, TypeScript 7** (`tsgo`), for full type checks: `Longshot.exe mod check --types` runs it. It is an npm
  package (`npm install -g @typescript/native-preview`, or in the mod's folder), so it needs Node to install; once
  installed it is a native program. Nothing else needs it: the game compiles a mod's TypeScript itself, and checks no
  types.

### Where the launcher puts `Longshot.exe`

The Longshot Launcher keeps each version of Longshot it installs in a folder of its own, in `versions/` of the
launcher's data folder. A fresh install uses these folders:

| System | The version's folder | The launcher's own folder (settings, lock) |
|---|---|---|
| Windows | `%LOCALAPPDATA%\Longshot\data\versions\<version>\` | `%LOCALAPPDATA%\LongshotLauncher\` |
| Linux | `~/.local/share/longshot/versions/<version>/` (`$XDG_DATA_HOME/longshot/...` when that is set) | `~/.local/share/longshot/launcher/` |

The launcher has no macOS build. Some setups move the data folder, and the version's folder with it:

- **A data folder you chose** (the launcher's Settings, **Game**, **Files and folders**, **Longshot data**) holds
  `versions/` instead.
- **An upgraded launcher** that already had versions or profiles in its own folder keeps using that folder as its data
  folder: `%LOCALAPPDATA%\LongshotLauncher\versions\<version>\` on Windows,
  `~/.local/share/longshot/launcher/versions/<version>/` on Linux.
- **A portable launcher** keeps everything in a `Longshot` folder beside itself (`LongshotLauncher.exe`, or the
  AppImage on Linux), marked by a `.portable` file in it: the versions in `Longshot/data/versions/<version>/`, the
  cache in `Longshot/cache/`. A portable copy from before that layout keeps its older folder:
  `LongshotLauncher-data\` beside the launcher on Windows, `<the AppImage>.home/` beside the AppImage on Linux.
- **`LONGSHOT_LAUNCHER_HOME`**, when set, is the launcher's folder and its data folder in one: the versions are in
  `$LONGSHOT_LAUNCHER_HOME/versions/<version>/`.

In a version's folder, `Longshot.exe` (`Longshot` on Linux) is Longshot's program, the builder (`longshot-builder`
in Longshot's repository): it builds and starts the game, and it is the program to run `mod` commands and `mod test`
with. The game it built is in `builds/default/`, as `longshot-game.exe` (`longshot-game` on Linux),
which only `Longshot.exe` starts; mods never need that one.

- **Which version:** the folder is named for the version (a release's or a nightly's), and each version has its own.
  Use the one you play: Home's **Version** picker names it, and the Versions tab shows the default. A version's game and
  its mod tools go together, so after an update, use the new version's folder.
- **Profiles** don't change the path: every profile plays the same version folders, each profile with its own saves and
  settings.
- **From the launcher:** a version's card in the Versions tab has **Open folder**, which opens its game folder,
  `builds/default/`; `Longshot.exe` is two folders up from there.

## 2. Make the mod

Open a terminal where you keep your mods (anywhere: a mod's folder need not be in the game's) and make it:

```sh
Longshot.exe mod init first-mod          # Windows (with Longshot's folder on your PATH, or its full path)
./Longshot mod init first-mod     # Linux
```

Below, `Longshot.exe mod` means that program with `mod`, whatever its name and place on your PC. A command that takes a
mod's folder takes it as its first argument, and the folder you are in by default; `Longshot.exe mod help` lists every
command ([the tools](tools.md)).

`init` makes the folder and writes the mod in it, with the id `local/first-mod` (from the folder's name; `--id
owner/name` gives another):

```text
first-mod/
  mod.toml                      the manifest (step 3)
  src/
    main.ts                     the script (step 4)
  tsconfig.json                 TypeScript for the game, with the API's types from types/
  types/
    longshot.d.ts               the API's types
    longshot-testing.d.ts       the test API's types (step 6)
    longshot-env.d.ts           the mod's own: its required features and settings, from mod.toml
    mod.schema.json             mod.toml's JSON Schema, for your editor
  .gitignore
  README.md
```

- **`mod.toml`** says what the mod is and what it may do: step 3 goes through it.
- **`src/main.ts`** is what the game runs. There is no `dist/` and nothing to build: the game compiles your TypeScript
  itself as it loads it ([How TypeScript runs](scripting.md#how-typescript-runs)).
- **`tsconfig.json`** sets TypeScript up for the game: the language the game runs (ES2023), ES modules, no DOM and no
  Node, TSX for longshot/ui, and `src`, `test` and `types` included, so your editor knows every module, member and
  permission with no npm install. `tsgo` only checks (`noEmit`); the game compiles whatever this file says.
- **`types/`** is written by `Longshot.exe mod types` (and `init`, and `check --types`): run it again after a Longshot
  update, or after you change `requires` or `settings` in `mod.toml`. The game never reads it.

Keep the folder under version control (`git init` in it). `.gitignore` leaves out what the tools write (`types/`'s
files, `*.lsmod`, `node_modules/`).

The rest of this page grows the mod into the tutorial's `first-mod`: change its files as each step says.

## 3. The manifest: `mod.toml`

Every mod has a `mod.toml`. `init` wrote this one (add `license`, which a release names):

```toml
#:schema https://longshot.magicbean.dev/schemas/mod.schema.json
id = "local/first-mod"
name = "First Mod"
version = "0.1.0"
license = "GPL-3.0-or-later"
api = "0.1"
runtime = "js"
entry = "src/main.ts"
permissions = ["state.read"]
requires = ["player.state.life", "player.state.maxLife"]

[game]
builds = ["*"]
```

| Field | What it says |
|---|---|
| `$schema` | The manifest's JSON Schema, so your editor completes and checks the fields; the game ignores it |
| `id` | `owner/name`. The owner is `local` until you publish: then it is your account's name |
| `name`, `version`, `license` | What the Mods tab shows. A version has three parts |
| `api` | The API version the mod is written for. While the API is 0.x, a mod written for another minor version stays off, and says so |
| `runtime`, `entry` | `"js"`, and the module that runs first: its source, `src/main.ts`, which the game compiles as it loads it |
| `game.builds` | The game builds the mod works with: `*` for any |
| `permissions` | What the mod needs. `state.read` reads the game ("Can see what happens in your game"); the player is asked for it when they turn the mod on |
| `requires` | Parts of the API the mod cannot run without. On a game build that lacks one, the mod stays off and its line says why. Here: Link's life and its maximum |

Every field is in [the manifest guide](manifest.md), and every permission in [the permission table](permissions.md).

## 4. A first script

`src/main.ts`, as `init` wrote it (its comments left out):

```ts
import { update } from "longshot/game";
import player from "longshot/player";
import log from "longshot/log";

let last: number | null = null;

update.on(() => {
  const p = player.state();
  if (!p) {                // no Link: the title screen, loading
    last = null;
    return;
  }
  if (p.life !== last) {
    log.info(`hearts: ${p.life / 4} / ${p.maxLife / 4}`);   // life is in quarter hearts
    last = p.life;
  }
});
```

What it does:

- **Imports, not globals.** The API is a set of modules: `longshot/game` (the game and its frame), `longshot/player`
  (Link), `longshot/log` and the others ([the module layout](api-guide.md#the-modules)). A mod reaches nothing it does
  not import. Your own files are imported by their real name: `import { format } from "./format.ts"`
  ([imports](scripting.md#the-script)).
- **The top level runs once**, when the mod starts. That is where you subscribe to events. After that, your code runs
  only in event callbacks, at fixed points of the game's frame.
- **`update`** fires once per game frame, where the game's state is read consistently (it needs `state.read`). `on()`
  returns a subscription; `off()` ends it ([events](api-guide.md#events-are-values)).
- **`player.state()`** is `null` when there is no Link (the title screen, loading): check it. Its values are the game's
  own units, here quarter hearts.
- `p.life` is a `number`, never `null`, because `mod.toml` requires `player.state.life`: `Longshot.exe mod types` (and
  `init`, and `check --types`) writes `types/longshot-env.d.ts` from `requires`, and the types drop the `null` a game
  build without it would give.

There is nothing to build: the game loads `src/main.ts` and compiles it. Check it (it is optional, and worth it). In the
mod's folder:

```sh
Longshot.exe mod check
```

```text
check: local/first-mod: no problems
```

`Longshot.exe mod check` reads `mod.toml` with the game's own reader and its lint rules (the permissions the code uses
against those `mod.toml` declares, its imports, its files), compiles the modules with the game's own compiler and links
them as the game does, without running them: so an import of a file that is not there, or of a name a module does not
export, fails here, not in the game. With `--types` it also writes `types/` again and runs TypeScript 7's
`tsgo --noEmit` (the mod's own `node_modules/.bin` one, else the PATH's); without tsgo it checks the rest, says so and
exits with 77. Your editor shows the same type errors as you type. The game checks no types: a type error it never
sees, it runs.

## 5. Run it in the game

**Play it.** In the mod's folder:

```sh
Longshot.exe mod run
```

`run` checks the mod as `check` does (a mod with a problem is not played), then plays your Longshot profile, building
the game first when it needs it, with the mod's folder **linked in, not copied**: the game reads the folder where it
is, on, without an entry in your mods list. The game starts in **dev mode** (`dev.enabled()` is true, `log.debug` lines
are kept: [dev mode](dev.md)). `--profile <folder>` before `mod` plays another profile; what follows `--` is passed to
the game. The command ends when the game does, with the game's exit code.

1. Open the menu (<kbd>F1</kbd>) and go to the **Mods** tab: **First Mod** is there, with its permissions and its log
   lines.
2. If the game asks "First Mod 0.1.0 asks to: Can see what happens in your game", choose **Allow**. That question, and
   any other a mod's code or permissions bring, is yours to answer, in the game, with your own keys or controller: no
   command answers it.
3. Load a save. The Mods tab and the game's log (`logs/longshot_log.txt` in the game folder) show `hearts: 3 / 3`.

**Change it while it runs.** The game watches every folder mod it runs, and a folder outside its `mods` folder is
looked at every 2 seconds. Change the script (say, `hearts left: ...`) and save: within two seconds the game compiles
and runs the new code, and the log says `script runtime: local/first-mod: reloading (its files changed)`. Code that
does not load is in the log and the Mods tab; run `Longshot.exe mod check` in another terminal for the details. A
change to `mod.toml` (its permissions, its settings) takes a restart of the game: close it, and `Longshot.exe mod run`
again.

**F8** opens the [mod inspector](system-mods.md#the-mod-inspector): what each mod is doing, its time each frame against
its budget, its faults and its last log lines. Its **Reload** reloads the folder mod chosen in its table;
<kbd>Shift</kbd>+<kbd>F8</kbd> reloads every folder mod.

## 6. Test it

A mod's tests are `test/*.test.ts` files: each test a function that reaches the state it needs and checks what the mod
did. `init` writes none: make `test/main.test.ts`:

```ts
import type { FakeGame, Tests } from "longshot/testing";

const hearts = (game: FakeGame): string[] => game.logs.filter((l) => l.text.startsWith("hearts:")).map((l) => l.text);

export default {
  // in both places: Link in play (made up in the fake game), then the mod's line of his hearts
  "logs Link's hearts once he is in play": async (game, assert) => {
    if (!game.isReal)
      game.enterMap("test-field").setPlayer({ life: 12, maxLife: 12 });
    await game.waitFor(() => hearts(game).length > 0, 600);
    assert.match(hearts(game)[0], /^hearts: [0-9.]+ \/ [0-9.]+$/);
  },

  // the fake game only: it sets Link's life to what the test wants
  "logs the hearts again when they change": { fake: true, run: async (game, assert) => {
    game.enterMap("test-field").setPlayer({ life: 12, maxLife: 12 });
    await game.frames(3);
    game.setPlayer({ life: 10 });
    await game.frames(3);
    assert.deepEqual(hearts(game), ["hearts: 3 / 3", "hearts: 2.5 / 3"]);
  } },
} satisfies Tests;
```

`longshot/testing` is a module of types alone (`types/longshot-testing.d.ts`): import it with `import type`. Run the
tests in the mod's folder:

```sh
Longshot.exe mod test
```

```text
ok - test/main.test.ts: logs Link's hearts once he is in play
ok - test/main.test.ts: logs the hearts again when they change
2 passed, 0 failed
```

`mod test` runs them headless against the **fake game**: your mod and its tests on the game's own script engine,
compiled by the game's own compiler, through the API's own services, with the game under them faked: no game, no
window and no Node, in seconds. A test sets any state it needs (a map, Link's life) and steps frames. `--filter TEXT`
runs the tests whose name has the text; `--echo` prints the mod's log lines as they come.

- The fake game is strict: a fault in the mod (a callback that throws) rejects the `await game.frames()` that met it,
  so the test fails there, with the mod's own stack ([the strict
  rule](testing.md#the-fake-game-is-strict-a-fault-fails-frames)).
- A test starts with the permissions of `mod.toml`.
- `mod test` runs your mod's code and its tests on your PC, with your rights, as any project's `npm test` does: it is
  not a sandbox. Run it on mods you trust ([what the tools run](tools.md#what-the-tools-run-on-your-pc)).

Every call of the fake game is in [testing](testing.md).

### In the game (optional)

The same tests also run in the real game, in its test mode: the game starts with the mod's folder, loads your newest
save, runs each test as Link plays, writes the results and quits. Start it yourself, with Longshot's own program
(`Longshot` on Linux, `Longshot.exe` on Windows), the game's arguments after `--`:

```sh
./Longshot -- --mod-tests ~/mods/first-mod
```

- A test plays the game for real: it uses your newest save, so use one you can lose. `HOS_HEADLESS=1` runs it with no
  window.
- The setup API (`loadSave`, `teleport`, `press`, `waitFor`, `game.logs`, `game.player()`...) is the same in the game
  and in the fake game; what only the fake game can make (a made-up map, Link's life set to a number) says
  `{ fake: true }`, and the game reports it skipped.

Where the results go and every option are in [testing in the game](testing.md#in-the-game).

## 7. Add a HUD

A mod draws its own UI with components in TSX, from `longshot/ui`: it is shaped like React (function components,
hooks), but it is Longshot's own, and the game draws it. TSX is in a `.tsx` file: rename `src/main.ts` to
`src/main.tsx`, and in `mod.toml` say `entry = "src/main.tsx"`. Add the permission there too:

```toml
permissions = ["state.read", "ui.hud"]
```

and the HUD to `src/main.tsx`, after the `update` listener:

```tsx
import { Text, mount, styles, useGame } from "longshot/ui";

const s = styles({
  hearts: { color: "$ink" },
  low: { color: "$danger", fontWeight: "bold" },
});

function Hearts() {
  // read at each `update`; the component renders again only when the value changes
  const hearts = useGame(() => {
    const p = player.state();
    return p ? { life: p.life, maxLife: p.maxLife } : null;
  });
  if (!hearts)
    return null;   // (nothing shown)
  const low = hearts.life <= 4;   // one heart or less
  return (
    <Text style={low ? s.low : s.hearts}>
      {hearts.life / 4} / {hearts.maxLife / 4} hearts
    </Text>
  );
}

mount(<Hearts />, { surface: "hud", region: "top-left", margin: 24 });
```

- `mount()` shows an element on a surface: on `"hud"` it is drawn over the game, in one of its regions. Its tree is
  kept by the game, and only what changes is sent, so an idle HUD costs nothing.
- `useGame(selector)` reads the game at each `update` and renders the component again only when what it returns
  changes.
- `styles()` names a node's look once; colours are the theme's tokens (`"$ink"`, `"$danger"`, `"$accent"`...) or
  `"#rrggbb"`.

Since `mod.toml` changed, restart the game (close it, and `Longshot.exe mod run` again): it asks for the new permission
("Can draw on your screen over the game") before the mod starts. In the fake game a test can read the UI's tree (a
`{ fake: true }` test: the real game draws it instead):

```ts
"shows the hearts on the HUD": { fake: true, run: async (game, assert) => {
  game.enterMap("test-field").setPlayer({ life: 12, maxLife: 12 });
  await game.frames(1);   // (the HUD shows from the end of the first frame)
  assert.equal(game.ui.text(), "3 / 3 hearts");
  assert.deepEqual(game.ui.look("3 / 3 hearts").color, game.ui.color("$ink"));
} },
```

Windows, lists, buttons, pictures, labels over the world and the mod's own settings page are in [Mods' UI](ui.md).

## 8. Add a setting

The player should choose when the hearts turn red. A mod declares its settings in `mod.toml`, and the game draws them on
the mod's page of the Mods tab, with the menu's own rows: there is no menu to write. Add to `mod.toml`:

```toml
[[settings]]
id = "warn_at"
type = "slider"
label = "Warn at"
min = 1
max = 10
step = 1
default = 1
unit = "hearts"
help = "The hearts on the HUD turn red at this many hearts or fewer."
```

and read it in the HUD with `useSetting`, which renders the component again when the player changes it:

```tsx
import { Text, mount, styles, useGame, useSetting } from "longshot/ui";

function Hearts() {
  const hearts = useGame(() => {
    const p = player.state();
    return p ? { life: p.life, maxLife: p.maxLife } : null;
  });
  const [warnAt] = useSetting("warn_at");   // in hearts
  if (!hearts)
    return null;
  const low = hearts.life <= warnAt * 4;
  // ... as before
}
```

`Longshot.exe mod types` (and `check --types`) writes the setting's type into `types/longshot-env.d.ts` (run it now):
`warnAt` is a `number`, and a misspelt id does not compile. Outside the UI, `get("warn_at")` of `longshot/settings`
reads it, and its `changed` event hears it change. Settings need no permission: they are the mod's own.

Restart the game (`mod.toml` changed), then open **First Mod** in the Mods tab: **Warn at** is there, under its switch
and its permissions. In the fake game, `game.setSetting` changes it as the player would:

```ts
"turns red at the hearts the player chose": { fake: true, run: async (game, assert) => {
  game.enterMap("test-field").setPlayer({ life: 8, maxLife: 12 });
  await game.frames(1);
  assert.deepEqual(game.ui.look("2 / 3 hearts").color, game.ui.color("$ink"));
  game.setSetting("warn_at", 2);
  await game.frames(2);
  assert.deepEqual(game.ui.look("2 / 3 hearts").color, game.ui.color("$danger"));
} },
```

Every type of setting (toggles, choices, text, colours, keys), their scopes and how they are kept is in
[Settings](settings.md).

## 9. Check and pack it

**Check** says what the game would say of the mod, without running it: besides compiling and linking (step 4), its
lint rules read the manifest by the game's own rules, the permissions the code uses against those `mod.toml` declares,
imports of other mods, and any of the game's own files in the mod.

```sh
Longshot.exe mod check
```

A permission the code uses and `mod.toml` does not declare is an error (the call would throw `PermissionError` in the
game); one declared and never used is a warning, since the player is asked for it. Errors fail the check; warnings and
hints do not.

**Pack** makes the one file players install:

```sh
Longshot.exe mod pack
```

```text
local/first-mod 0.1.0: packed 3 files into .../first-mod/local.first-mod_0.1.0.lsmod (... bytes)
  mod.toml
  README.md
  src/main.tsx
content hash: ...
```

`Longshot.exe mod pack` checks the mod first (a mod with a problem is not packed), then zips `mod.toml`, `src/` (what
the game compiles and runs) and your other files (pictures, sounds, a README, a LICENSE), and reads the package back
with the game's own archive reader. Tests, `types/`, `tsconfig.json`, `node_modules/` and dot files stay out. Its bytes
are the same whoever packs the same files. A player copies the `.lsmod` into their profile's `mods` folder ([installing
mods](../user/using-mods.md#install-a-mod)).

**Publish.** Before you publish, change the `local` owner in the id to your own name. `Longshot.exe mod publish` makes a
release of the mod (its package, or with `--git` a pin of the pushed commit of its git checkout) and its entry in a
repo's index: with `--repo <folder> --key <file>` it adds it to a static repo of your own and signs it; without, it
prints the entry, for a pull request to a repo kept in git ([the tools](tools.md#publish), [publishing](publishing.md)).

## Without TypeScript

Mods are written in TypeScript, but a mod can also be plain JavaScript: `mod.toml`, a `main.js` beside it
(`entry = "main.js"`) and tests in `test/*.test.js`. The game, `Longshot.exe mod test` and `Longshot.exe mod pack`
take the folder as it is. [The author's guide](scripting.md#plain-javascript) says how.

## Nothing needs Node

Every command on this page is the builder's own, with the game's compiler and engine inside: no Node, no npm, no
`package.json` and no Longshot checkout. Node comes in only if you want it: to install tsgo for `check --types`, or npm
packages for your mod, which `Longshot.exe mod vendor` copies into the mod's `vendor/` so the game loads them as the
mod's own files ([packages](packages.md#npm-packages-in-a-mod)).

## Where to go next

- [Using the Longshot API](api-guide.md): the modules, and the ideas they share (events, handles, features, filters,
  data rules, claims, the frame's order, budgets, permissions, multiplayer).
- [The example mods](examples.md): forty-one small mods with their tests, from a speedrun timer to a photo mode, a
  chest randomizer and a WebSocket client.
- The guides: [Mods' UI](ui.md), [Settings](settings.md), [Storage](storage.md) (a mod's own data, per save),
  [Input](input.md), [Camera](camera.md), [Actors](actors.md), [Rules](rules.md), [Content](content.md),
  [Audio](audio.md), [World drawing](world.md), [the network](net.md) and [the tools](tools.md).
- [The reference](reference.md): every module, function, event and type.
