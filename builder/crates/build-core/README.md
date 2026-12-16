# build-core

What every stage of the builder (`longshot-builder`) shares, so the stages say the same things the same way: the
build's events, how many workers a step runs, the memory gate, the programs a build starts, and the game's start (its
sandbox, its channel, its controllers). It sits under every builder crate and holds no stage of its own. The errors a
player reads, safe file writes, the cache keys and the locks are [build-base](../build-base/README.md)'s, which the
game's Rust takes too; this crate says its `Error` and `Result` again.

## Main parts

- [`src/report.rs`](src/report.rs): `Event`, `Reporter` (shared by every worker), `Format`: JSON Lines with `--output json`,
  text for a person otherwise; `VERSION`, the events' `"v"`.
- [`src/jobs.rs`](src/jobs.rs): how many workers a step may run (`--jobs`, `LONGSHOT_JOBS`, a ceiling for every step).
- [`src/memory.rs`](src/memory.rs): the memory gate: a big job starts only when the memory free holds it.
- [`src/game_args.rs`](src/game_args.rs): the game's command line read as the game reads it, for the user folder and
  both sandboxes.
- [`src/res.rs`](src/res.rs): Windows `.res` and `.ico` files, as the builder writes them.
- [`src/vulkan.rs`](src/vulkan.rs): the Vulkan loader asked for its GPUs as the game asks at its start (`doctor`'s,
  in a process of its own); with `sys.rs`, the one other module that allows `unsafe`.
- [`src/sys.rs`](src/sys.rs): what only the system can tell (the memory free, a process tree, the registry, the
  programs running), `stay_awake`, and a game's window brought to the front.

## Used by / uses

Used by `lift`, `build-compile`, `build-assets`, `build-driver`, `crash`, `modtool`, `release`, `longshot-builder`
and `longshot-packager` (and the tests of `longshot-game` and `synthetic-game`). Uses `build-base`, `wire`,
`launcher-profile`, tracing, tracing-subscriber, serde, serde_json, toml; libc on Unix, windows-sys on Windows.

## Rules it keeps

- **The events are a launcher's contract.** With `--output json` stdout carries the events and nothing else, each line whole
  and flushed at once, from any thread. An error's and a warning's `code` is stable; a change an older reader would
  misread raises `VERSION`. Every event and code a launcher reads is listed in
  [build-events.md](../../../docs/dev/reference/build-events.md).
- `unsafe` is denied in the workspace; `sys.rs`'s Windows module is where this crate allows it, each call a plain query
  on memory the module owns.

## Tests

```
cargo test -p build-core
```

The worker count's sources and order, the game's command line, the memory gate's limits and patience, JSON Lines with
the version and the overall progress, text once a percent, `.res` and `.ico` read back.

See [the events](../../../docs/dev/reference/build-events.md), [the compiler memory gate](../../../docs/dev/reference/build.md#the-compiler-memory-gate)
and [the stores and the work folder](../../../docs/dev/reference/builder.md#the-stores-and-the-work-folder).
