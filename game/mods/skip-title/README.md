# Skip title screen (`system/skip-title`)

A system mod.

Skip title screen starts a launch straight in the most recent saved game: no title screen, no file list, no check
and no presses. With no save yet, it turns itself off, says why in the log, and the title screen shows as always.
Skip opening skips the new-game opening (the story movie and Navi waking Link) and leaves later cutscenes alone.

## How

The engine does it (`game/crates/api/src/title_skip.rs`), armed at the game's start, before the game reads its title,
by the mod's `system = { titleSkip = "skip_title_screen" }` in `mod.toml` while the row is on. The mod's script only
reads the result (`saves.titleSkip()`) and turns the row off when there was no save to start in:

1. **Candidates** need nonempty `progress.sav` and `caption.sav` files. The game checks its six Normal records.
   With Save slots it checks all 50 Normal records (folders 00–05 and even numbers 12–98).
   Title skip excludes Master Quest. A Normal candidate can still be unavailable if its record lacks a usable
   caption when the live list is ready.
2. **An explicit launcher slot** (`HOS_START_SLOT`) keeps the original title graph. At the title's button wait
   the game selects that card before redirecting Continue to load. If the card cannot be selected the title
   stays interactive (`refused`). The skip never substitutes another save.
3. **Automatic start** takes the newest candidate by progress file time. It changes the title graph to bypass
   the button wait. If the live list disagrees, it can fall back to the newest usable card. The skip reports
   the selected slot and file. A failed automatic pick leaves the game to load its previous selection.
   The pick expires after 10 seconds with an incomplete list or 90 seconds overall.

`storage.saves.titleSkip()` says where it is: `none`, `waiting`, `changed`, `picked`, `refused` or `failed`, with the
slot and why. The engine's log lines all begin `skip title:`.

## Settings and keys

- `skip_title_screen` (toggle, off; Gameplay tab; applies after a restart; legacy id 44). The mod turns it off when
  there is no save it can start in, or the pick failed.
- `skip_opening` (toggle, off; Gameplay tab; legacy id 52).

Both are kept in `longshot_options.ini`. No keys.

## For tests and development

`HOS_START_SLOT=<n>` (the launcher's save picker; a profile's `start_slot`) picks the save the run starts in while
the row is on; with the row off the title screen shows, whatever the slot (the launcher keeps the save last picked for
every run). A slot with no save the list can load leaves the title screen, with a log line.

## API and permissions

- `system.titleSkip` in `mod.toml` (system mods only): the engine's title skip, armed by its toggle.
- `longshot/storage`'s `saves.titleSkip()` and `saves.start()` (**`state.read`**).
- `longshot/rules`'s `skips`, under **`state.write`**: the opening's two events skipped.
- `longshot/settings`, `longshot/log`.

## Testing

```sh
Longshot.exe mod test game/mods/skip-title
Longshot.exe mod check game/mods/skip-title
```

The engine's parts have their own tests: `cargo test -p content ainb::title`, `cargo test -p api title_skip`.

## Known gaps

- **A failed automatic pick has no way back to the title.** If the list has no usable card or never becomes
  ready, the game can load its previous selection. The row turns off so the next start shows the title.
  An explicit launcher slot keeps the title interactive if the requested card cannot be selected.
- **Back to title loads the save again while the row is on.** The game keeps the changed title graph it loaded at the
  start and does not read the file again, so its save branch goes straight to the load once more (as in #2464;
  putting the links back while the title's selector runs takes the picture and the input in play). Turn the row off
  and restart to reach the title.

## Why it is built in

It replaces the C host's autoload, keeping its settings' keys and rows; the launcher's start slot goes through it.
