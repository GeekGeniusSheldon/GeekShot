# Making mods with a coding agent

A coding agent (Claude Code, Codex, any agent that runs commands) can make a Longshot mod with you from nothing but the
launcher's builder and your game: no Longshot checkout, no Node, no Python. The builder is the tool: `Longshot.exe mod
<command>` makes a mod, checks and type-checks it, runs its tests over a fake game, plays the game with it linked in,
and packs it ([the tools](tools.md)).

This page is for you and for the agent. Tell the agent "I want to make a mod for Longshot: read
https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/modding/agents.md", and it has what it needs.

## The builder's command line

The builder is the program the launcher runs to build your game: `Longshot.exe` on Windows, the builder's binary of the
same name elsewhere. It answers `Longshot.exe mod <command>`; `Longshot.exe mod help` lists every command. A command
that takes a mod's folder takes it as its first argument (default: the folder you are in).

| Command | What it does |
|---|---|
| `Longshot.exe mod init [folder] [--id OWNER/NAME]` | A new mod: `mod.toml`, `src/main.ts` (it logs Link's hearts), `tsconfig.json`, the API's types, a `.gitignore` and a README |
| `Longshot.exe mod types [folder]` | The API's types written again: `types/longshot.d.ts`, `types/longshot-testing.d.ts`, `types/longshot-env.d.ts` |
| `Longshot.exe mod check [folder] [--types]` | The mod as the game would take it: its manifest and the lint rules, its modules compiled and linked, its assets and sites; `--types`: TypeScript 7's type check too (tsgo) |
| `Longshot.exe mod format [folder] [--check]` | Its sources formatted |
| `Longshot.exe mod schema` | `mod.toml`'s JSON Schema (`init` and `types` write it to `types/mod.schema.json`; `mod.toml`'s `"$schema"` names it) |
| `Longshot.exe mod test [folder] [--filter TEXT] [--echo]` | Its tests, headless, on the game's engine over a fake game: seconds, no game run |
| `Longshot.exe mod run [folder] [-- game arguments]` | The game played with the mod's folder linked in, in dev mode, reloaded when a file changes |
| `Longshot.exe mod pack [folder]` | The `.lsmod` a player installs |
| `Longshot.exe mod vendor`, `anim`, `publish`, `data` | [The tools](tools.md) |

With `--output json` before `mod` (`Longshot.exe --output json mod check`), a command prints one JSON document and
nothing else: `{"ok", "command", "result", "notes"}`, or the failure's `error`. The exit status is 0, 1 (a problem
found, a test failed), 2 (a usage error) or 77 (`check --types` without tsgo); `run`'s is the game's ([the
tools](tools.md)).

## Where things are

- These guides, in Longshot's repository ([`docs/modding/`](https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/modding)). Start with
  [getting-started.md](getting-started.md), [scripting.md](scripting.md) and [the API guide](api-guide.md).
- The examples, forty-one small mods with their tests ([`docs/modding/examples/`](https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/modding/examples); [the
  list](examples.md)). The game folder carries neither.
- In the game folder, `logs/longshot_log.txt`: the game's log, where a mod's log lines and faults go.

The API's types are the mod's own: `mod init` writes them into its `types/`, and `mod types` writes them again after a
Longshot update or a change of `mod.toml`'s `requires` or `settings`.

## The loop

1. `Longshot.exe mod init my-mod` writes `my-mod/`: `mod.toml`, `src/main.ts`, `tsconfig.json` for TypeScript 7 and
   `types/`. Tests go in `test/` (`*.test.ts`, their types from `"longshot/testing"`: [testing](testing.md)).
2. `mod check --types` after each change: what would stop the game loading the mod, the permissions it uses against
   those it declares, and the types. `--types` needs tsgo (TypeScript 7), the mod's own in `node_modules/.bin` or one
   on the PATH; without it the command says so and exits 77, and `mod check` alone still does the rest.
3. `mod test`: the mod's tests over the fake game, in seconds. This is the agent's main way to see what the mod does.
4. `mod run` plays the game with the mod's folder linked in, in dev mode. The game asks you to turn the mod on and to
   accept its code: you answer it, in the game. While it runs, saving a file reloads the mod by itself (a change of
   `mod.toml` waits for the next start). The command ends when the game does; the mod's log lines and faults are in
   the game's log.
5. `mod pack` for the `.lsmod`.

Keep the mod's folder under version control (`git init` in it).

## What an agent can no longer drive

The game exe's own `longshot mod` commands are gone, and with them the control bridge's: an agent cannot read a running
mod's state or log through a command (`status`, `log`), reload or restart it (`reload`, `restart`), run code in it
(`eval`), take a screenshot (`shot`), drive the game (`press`, `stick`, `sequence`, `teleport`, `wait`, `raw`) or close
it (`stop`). Nor are there `dev`, `doctor`, `where`, `new` (use `init`), `lint` (part of `check`) or `allow`. The ones
with no replacement are not in the builder's tools yet ([what they do not
do yet](tools.md#what-the-builders-tools-do-not-do-yet)).

So what the mod does in the game is yours to see: the agent works from `check --types`, `test` and the game's log, and
asks you to play and say what you saw. The tests in the real game run in its test mode, which you start
([testing](testing.md#in-the-game)).

## What stays yours

Some things only you do, in the game, with your own keys, mouse or controller:

- turning a mod on, and accepting a mod's code when it is new or changed;
- granting a permission the mod asks for.

No command and no agent can answer those questions for you, and the tools never write your `mods.json` or any trust
file. An agent tells you before a question will come, asks before it adds a permission, and never adds an unsafe one
(`native`, `memory.read`, `memory.write`, `hooks.unsafe`, `exefs`) unless you ask for it by name
([permissions](permissions.md), [unsafe mods](unsafe.md)).

**`mod test` runs the mod's code on your PC**, outside the game's sandbox, and `check --types` runs tsgo: run them only
on mods you trust ([what the tools run](tools.md#what-the-tools-run-on-your-pc)).

**Nothing of the game leaves your PC**: no dump, model, texture, sound or text of the game in the mod, its history or
anything posted. Tests use made-up map names. `mod data` prints your game's names: they never go in a mod
([data](tools.md#data)).
