# ui

The builder's windows, for a person (no `--output`, a desktop there): the first run's setup (the `.nup` and the optional modules, each with its licence), a build's progress, an error, the crash window's pages. They look like the Longshot Launcher's redesign, with its fonts (`fonts/`, each with its OFL and source note) and logo (`images/`). Slint with its winit back end and software renderer only (no GPU: a crash may have been the GPU's), on a thread of its own.

## Main parts

- [`src/lib.rs`](src/lib.rs): `Ui`, the handle any thread calls (`step`, `done`, `page`, `error`, `crash_window`, `setup`); `NoWindow` when none can open; `UiPages`, `Confirm`.
- [`ui/`](ui/): the `.slint` windows, built by `build.rs`.
- `examples/shots.rs`: screenshots of the windows.

## Used by / uses

Used by `longshot-builder`. Uses `crash`.

## Tests

```
cargo test -p ui
```
