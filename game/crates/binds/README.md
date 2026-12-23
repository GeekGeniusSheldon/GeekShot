# binds

The controls' bindings: which gamepad inputs and keys press each control, and the rules they change by (the defaults,
what a rebind takes from the other controls, Sprint's layout, the Layout presets, the Keyboard layouts, Reset). It reads no file, keeps no state
of its own and depends on nothing.

## Main parts

- [`src/lib.rs`](src/lib.rs): `Table` (the bindings and what Sprint's layout moved), `Slots` (what the host copies),
  `NAMES` (the controls by number, as in their settings and lines).

## Used by / uses

Used by `longshot-game` (it keeps the table beside the settings and hands the host a copy) and `host-sys` (the controls'
names). Uses no other crate.

## Tests

```
cargo test -p binds
```
