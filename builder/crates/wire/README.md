# wire

What the builder and the game both write on the game's connections to its builder, so both ends hold one codec: the
frames of every connection (`frame.rs`: the 8-byte header, the builder channel's JSON messages split and joined), a poll
of the pads (`pads.rs`: the request, its commands and the motion wanted, the records' sizes, the pad outputs' ops) and
the file service's requests (`files.rs`: the ops, the head, the paths).

## Main parts

- [`src/frame.rs`](src/frame.rs): `parse` (the slots' rule), `parse_builder`, `put`, `split`, `Joiner`,
  `MessageReader`, `write_message`; the types (`BUILDER_JSON`, `SWITCH2`, `PAD_OUT`) and limits.
- [`src/pads.rs`](src/pads.rs): `Request` (`put`, `parse`: checked whole), `Command`, `MotionWant`, the records' sizes
  and `op`.
- [`src/files.rs`](src/files.rs): `Op`, `put` (unchecked: each side checks what it sends), `parse` (checked).

## Used by / uses

Used by `build-core` (the services), `build-driver` and `longshot-builder` (the channel), and the game's
`longshot-game` (`builder_link`). Uses nothing but std: the game links it.

## Rules it keeps

- **Bytes on the wire do not change** without both sides changing together: the pads' request carries its `VERSION`.
  Both sides pin a request's, a snapshot's and a file request's bytes in their tests (build-core's `pads.rs` and
  `files_rules.rs`; longshot-game's `builder_link/pads.rs` and `builder_link/files.rs`).

## Tests

```
cargo test -p wire
```

The frames' test vectors (the old C test's).
