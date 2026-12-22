# Benchmark (`system/benchmark`)

A system mod, required (#2501).

The same short run through demanding areas, timed, so players can compare settings and PCs. A run plays a new game of
its own: the player's saves are never opened, nothing it does is kept, and Link takes no damage. After the new game,
each area of the script (`src/script.ts`) in turn:

1. **The Market** (its crowd), then **Hyrule Field (Market side)**: Hyrule Field as Link comes out of the Market, a
   teleport point of its own (`game_core::travel::DESTINATIONS`; the Cheats page's Teleport lists it too).
2. The teleport, until Link has been in play in the map for 2 s; 4 s more to settle (not measured). The game holds a new
   game's clock at 6:00 until Link first walks into Hyrule Field, and a teleport does not count: so every area is measured
   in the same light, early morning, with the clock still. The hour is not set (`benchmark.noon()` is there and not
   called: #4459): setting it lets the clock go, and results would not compare with those before.
3. 40 s measured: 10 s still, 5 s running forward (the left stick held up), 10 s still, 5 s forward, 10 s still.
   Every frame the renderer presented in it is read back (`stats.history(since, true)`).
4. **Zora's Domain**, by its recorded route (`routes/zora-domain.jsonl`, `benchmark.play`): recorded from where Link stood in
   Zora's Domain (`dev.py route record --here`): the playback teleports there, puts Link and the camera at the
   recording's start, then follows it (the replay's Follow mode): at real speed, Link pinned to the recorded path and
   speed and the camera to its angles by game time, so every PC sees the same walk.
   Frames count in every map it plays in (`maps` narrows them), a row each in the results (`MAP_NAMES`), and not for
   the first `ROUTE_SETTLE_S` (2 s) after each load (its start's teleport, a door, a loading zone), each still or moving by
   Link's own movement (over 0.5 m/s across 250 ms), placed by its own time between polls of about a frame
   (`routeFrames`). A route that cannot start, ends before its last frame or diverges stops the run, as does a scene
   with no frames in any pass. The benchmark's controller filter stays on throughout: the recording's pad is given to
   the game over every filter while it plays.

The whole run takes about three minutes.

A run of several passes goes round the areas again; an area's frames from every pass count together. The results are
per area and for the whole run (`src/measure.ts`): the average frame rate, the 1% and 0.1% lows (the rates of the
slowest 1% and 0.1% of frames), the 99th percentile frame time, the slowest frame, hitches (a frame over 50 ms and over
three times the median), and the average and 1% low of the still and the moving steps apart. They say what drew the
frames: the benchmark's version (`BENCHMARK_VERSION` in `src/script.ts`, the same as `mod.toml`'s: raised when a
change makes results not compare), Longshot's, the GPU and driver, the CPU, the size drawn, the upscaler, the preset.
The window shows them as `longshot-builder play --benchmark` prints them; Copy puts that text on the clipboard
(`benchmark.copy`), Open logs opens the game's logs folder (`benchmark.openLogs`, through Longshot Builder).

A run takes no input: the controller is the benchmark's (`pad.intercept`, exclusive, the keyboard's controller keys
with it), the mouse camera is off (`mouse_camera` 2 for the run), and the game takes the menu's keys and buttons and
does nothing with them (`api::services::menu_input`). "Benchmark v0.1" (and the preset) shows at the top left
(`ui.hud`). A stage that takes too long (no new game in 10 minutes, a map not loaded in 3) stops it, with why; so does
anything the run did not expect.

## Starting one

- **The menu**: Graphics tab, Benchmark: choose the settings (Your settings, or a preset), then Run benchmark. The mod
  writes the request beside the player's saves and asks for Restart now (`benchmark.request`); Longshot Builder takes
  the request at the next start (deleting it first, so a crash never starts it again) and starts the game into the run.
  At its end the game starts again into the player's own game, and the results window shows. Last results shows it again (the row is hidden until a run has left results: the hidden `benchmark_has_results`, set as the mod starts).
- **The command line**: `longshot-builder play --benchmark [--passes N] [--preset 720p|1080p|1440p|4k]
  [--benchmark-out FILE]`. The game quits at the end; the builder prints the results as a table (and writes their
  JSON to the file), exit 0; 1 when the run stopped or left no results.

A **preset** holds for the run alone (the builder's `LONGSHOT_SET` for that start): that output resolution, no upscaler,
no dynamic resolution, a 100% render resolution, no frame generation; under them every setting on the Graphics and Display tabs at
its default and Quality preset Custom (the game's `run_set::benchmark_standard`), but for the screen's and device's rows
and the HUD's placement, so two PCs' runs of one preset draw the same. Without one the run measures the player's own
settings. Every run, preset or not, has V-Sync off, no frame rate cap, Autosave off, Skip cinematics on, the FPS counter on Dev, the mouse
camera off and Skip opening on (`system/skip-title`) for its start: a cap would measure the cap, not the PC.

The engine's side is `api::benchmark` (the run armed at the start from `LONGSHOT_BENCHMARK`, `_PASSES`, `_PRESET`; its
own save profile `system~benchmark`, emptied at its start; Link's hearts) and `longshot/benchmark`
([reference](../../../docs/modding/reference.md#longshotbenchmark)). The builder's is `longshot-builder`'s `benchmark.rs`.

## Settings and keys

- `benchmark_preset` (choice: Your settings, 720p, 1080p, 1440p, 4K; 1080p: a preset compares PCs; Graphics tab, Benchmark): kept in
  the options file.
- `run_benchmark` and `last_benchmark` (buttons): no value.

The results are kept in the mod's global storage: `history` (the newest 10, newest first, each with its time `at`) and
`unseen` (a run the menu asked for, shown at the next start).

## API and permissions

- **`benchmark`** (system only): `longshot/benchmark`'s `run`, `request`, `noon`, `finish`, `stop`, `copy`,
  `openLogs`.
- **`stats.read`**, **`stats.system`**: the frames, the render lines, the GPU's and driver's names for the results.
- **`state.read`**, **`state.write`**: `game.state()`, `player.state()`, `world.travel()` (by a destination's name).
- **`input.read`**, **`input.write`**: the controller taken for the run.
- **`ui.window`**: the results window. **`ui.hud`**: the run's "Benchmark v0.1". **`storage`**: the results kept.

## Sites and hooks

None.

## Testing

```sh
Longshot.exe mod test game/mods/benchmark
```

The fake game checks the numbers, the script, the presets the row names and the results' line. A run itself is a game
run: `longshot-builder play --benchmark` (through the job queue on a shared PC).
