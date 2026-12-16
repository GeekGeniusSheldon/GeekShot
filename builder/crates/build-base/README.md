# build-base

What the builder's crates and the game's Rust both take from the builder: the errors a player reads, safe file writes,
the cache keys and the folders' locks. Nothing here starts a program, confines one or talks to it (that is
[build-core](../build-core/README.md)), so a change to the builder's sandbox, channel or controllers rebuilds no crate of
the game.

## Main parts

- [`src/error.rs`](src/error.rs): `Error` (`Error::Player`: the sentence a player reads with a stable code; or a plain
  error with its cause), `IoContext`, `Result`.
- [`src/fsx.rs`](src/fsx.rs): `write_atomic`, `write_if_changed`, `rename` (tried again while Windows holds a file),
  copies and links safe against a stopped run, a full disk or another program in the folder.
- [`src/key.rs`](src/key.rs): `Key`, fed named parts in a fixed order, and `fingerprint`, the short form the log prints.
- [`src/lock.rs`](src/lock.rs): one build at a time in a work folder, and in a game folder; one game per profile
  (`ProfileLock`, play's); a save's lock.
- [`src/sys.rs`](src/sys.rs): a file's copy-on-write clone, its identity (Windows) and its removal at a restart
  (Windows).

## Used by / uses

Used by `build-core`, `game-files`, `image`, `blobstore`, `mod-store` (and through them the game's `api`, `script` and
`code-mods`), `lift`, `build-compile`, `build-assets`, `build-driver`, `crash`, `modtool`, `longshot-builder` and
`longshot-packager`. Uses `build-tools` (its path rules alone), sha1_smol and thiserror; libc on Linux, windows-sys on
Windows.

## Rules it keeps

- **A key holds every input that changes the output, and nothing else**, its parts in a fixed order, so two builds'
  keys differ exactly where their inputs do. SHA-1.
- A file the build writes is whole or not there (written beside its place and renamed in); a file the same as before
  is not touched.
- A lock, not a marker file: it goes with the process that held it, so a stopped build never keeps the next one out.
- `unsafe` is denied in the workspace; `sys.rs` and `fsx.rs`'s link count (Windows) are where this crate allows it,
  each a plain call on a file this process opened.

## Tests

```
cargo test -p build-base
```

Keys' parts kept apart and their SHA-1, atomic writes, links and copies, a second build refused until the first lets go.
