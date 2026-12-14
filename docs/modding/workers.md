# Workers

A mod that has heavy work to do (generating a seed, pathfinding, parsing a big file) can start a worker: another
interpreter of the same mod, on a thread of Longshot's, that computes and answers by messages while the game goes on.
The module is `longshot/worker`. The design is the
[Modding API Spec](https://git.magicbean.dev/MagicBeanDev/Longshot/wiki/Modding-API-Spec), section 7.4.

```ts
// src/main.ts: the mod
import { start } from "longshot/worker";
import log from "longshot/log";

const gen = start("src/generate.ts");
gen.message.on((m) => {
  const { placements } = m as { placements: number[] };   // a Value: say its shape
  log.info(`placed ${placements.length} items`);
});
gen.error.on((e) => log.warn(`the generator failed: ${e.message}`));
gen.post({ seed: 1234 });
```

```ts
// src/generate.ts: the worker
import { parent } from "longshot/worker";
import { shuffle } from "./shuffle.ts";   // the mod's own src/shuffle.ts

parent.message.on((m) => {
  const { seed } = m as { seed: number };
  const placements = shuffle(seed);       // seconds of work, off the game's threads
  parent.post({ placements });
});
```

## What a worker is

- **Its own interpreter**, with its own globals: nothing is shared with the mod but messages. Its memory counts against
  the mod's 64 MB.
- **No game API.** A worker imports `longshot` (the version, `has()`, the error classes), `longshot/log`,
  `longshot/worker`, `longshot/files` (the mod's own files, read at the call: `files.textSync`,
  [a mod's own files](data-files.md)) and `longshot/content` for its `read` (the game's data as the mods left it,
  [reading the game's data](content.md#reading-the-games-data)), and the mod's own files, JSON ones too; importing
  anything else (`longshot/game`, `longshot/ui`, another mod's `mod:` exports) is refused, and the worker does not
  start. So it cannot race the game. The rest of `longshot/content` (declaring content) throws `ContextError` in a
  worker.
- **`content.read` in a worker** reads under the grant its mod held when it started the worker (a mod without
  `content.read` has a worker that is refused with `PermissionError`; one granted later reaches workers started after).
  Its Promises settle at the worker's next turn: a turn of their own when no message is waiting, so a worker can
  `await` several reads in one handler and post the result when they are done. A mod's own item is named by its id
  there too (`":Rupee7"`), as in its mod. In the fake game a worker's turns run only between frames, and the
  wait there covers its reads and the turns they give it, so what a worker reads and posts in answer to a message
  posted in one frame is there at the next, every run. `longshot/mods`,
  `longshot/net` and `longshot/ipc` throw `ContextError` in a worker: its mod does that. A worker starts no workers.
- **Messages are copied** as the API's structured values (JSON's data), at most 1 MB each. A message is a `Value`:
  say its shape in TypeScript (`m as { seed: number }`), or check it. While they wait, they count
  against the mod's heap. A worker's message reaches its
  mod at the next serial phase of the frame (after `update`); a mod's message reaches its worker at the worker's next turn.
- **Turns.** A worker runs its entry module, then one message at a time. One message's handling may take 10 seconds; the
  entry module 1 second, so do the heavy work in a message, not at the top of the module.
- **Faults** count as a mod's do: a throw, running out of time or memory. The mod hears each on `error`; at 3 in a
  minute the worker is stopped (`error` with `stopped: true`) and `running` turns false.
- **Threads.** Workers run on a small pool of low-priority threads Longshot sizes itself (two), not one each, because the
  CPU is what this game runs out of first.

## Limits

| Limit | | When passed |
|---|---|---|
| Workers running at once, a mod | 2 | `start()` throws `LimitError` |
| A message | 1 MB as JSON | `post()` throws `LimitError` (and `ArgumentError` for what is not a value) |
| Messages waiting, each way | 64, and 8 MB | `post()` throws `LimitError` |
| One message's handling | 10 s | interrupted; a fault |

`limits` of `longshot/worker` says them.

## Starting and stopping

- `start(path)` takes a module of the mod's own folder, by its path from the folder (where `mod.toml` is), not from the
  calling file: `"src/generate.ts"`, or the same as `"./src/generate.ts"`. It is a `.ts`, `.tsx` or `.mts` file, which
  the game compiles as it loads it, or a `.js` or `.mjs` one. No `..`, no `\`, no absolute path: `ArgumentError`.
- `terminate()` stops a worker at once; what it had not handled is dropped. A stopped mod's workers are stopped with it.
- The same `Worker` object posts (`post`), and hears `message` and `error`.

## Testing it

The fake game runs a worker in a realm of its own and its turns between frames, in order: see the
[worker-sum example](examples/worker-sum) and its tests.

## For contributors

`script::worker` (`game/crates/script/src/worker.rs`): a worker is another QuickJS-ng runtime of the same mod (context
`worker`, no grants, its allocations charged to its mod's heap counter), on a thread of a small pool the host owns. Only
one thread runs a worker at a time, and each entry anchors the interpreter's stack check. The mod's thread stops a
worker by cancelling it, which the interrupt handler reads (the watchdog, `script::watchdog`, has the interpreter look
at it at its next step). When a mod's runtime goes, a worker between turns is stopped at once; one in a turn is never
waited for, since it may be in one long builtin that nothing interrupts: it is cancelled and left to its pool thread
to end its turn, and the heap counter it still charges is shared (`Arc`), so it outlives the mod's runtime. The mod
hears what its workers posted at the together step ([mods together](mods-together.md#for-contributors)). The pool's
tests are beside it in the crate.
