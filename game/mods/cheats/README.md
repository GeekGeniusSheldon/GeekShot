# Cheats (`system/cheats`)

A system mod.

The Debug tab's tools (heart protection, no-clip flight, a free camera, movement speed, marking and returning to a
position, the clock, teleports, switching age, the inventory) and the mods' Atmosphere cheat files.
Each mod that was on at the start may hold `cheats/<build id>.txt`. Its data cheats run in a VM modelled on
Atmosphere's dmnt (opcodes 0 to A and C0 to C3) at every frame while their switch is on. A cheat that writes the game's
code is listed as not supported: the code is compiled ahead of time (an ExeFS patch can do it).

## Settings and keys

The Debug tab's Cheats page: `debug_tools` (toggle, off), which the other rows and other mods (`system/damage`) follow;
Link's `heart_protection` (off), `movement_speed` (1x to 3x, 1x) and `switch_age`; Movement's `no-clip_flight`,
`double-tap_to_fly` (off: two presses of Jump flip `no-clip_flight`, host/nn_hid.c), `free_camera` (off),
`mark_position` and `return_to_mark`; World's `set_time`, which picks from `clock_hour`, `freeze_day_passage`
(off: the clock takes no step while it is on, and `set_time` still sets it) and `teleport`, which picks from `teleport_to` (headed as `debug.json`'s `teleportSections`). While a save is loaded
`clock_hour` follows the world's clock, so Time of day shows it; without one `set_time` is locked.

The story holds the clock at 6:00 until Link first comes to Hyrule Field (`HyruleField_ArriveEntrance`), and at 20:00 on
the first adult night (`HrlField_HasEnteredFirstTime_Adult`), and drops a time set meanwhile. `set_time` lets the lock go
through the game's own setter, so the save keeps it, and sets the hour once it has. Until the event `Dm_HrlField_0020`
has played, the game's clock also stops when it comes to 15:00; an hour set past it runs on.

The inventory is a row a thing, `inv_*`, on the pages `inv_equipment`, `inv_items`, `inv_masks`, `inv_upgrades` and
`inv_quest`: a toggle for a thing Link has or not, a slider for a count, a choice for one in tiers. `debug.json`'s
`rows` names each row's pouch names. The mod keeps each row at what the game says Link holds (locked with no save), and
a player's change queues the game's edits, one at each of Link's updates. A tiered row gives the tier picked and takes
away those above it.

Buttons do their action when pressed. The cheats' own switches are kept in the mod's storage, by each cheat's key.

## API and permissions

A Rust system mod.
- **`memory.read`** and **`memory.write`**: the cheat VM and the cheats read and write the game's memory.
- **`input.read`**: cheats conditioned on the buttons held.
- **`storage`**: each cheat's switch.
- **`ui.hud`**: No-clip flight switched on or off is said on screen (a [notice](../../../docs/modding/ui.md#notices), its
  texts in `strings/`).

## Sites and hooks

None.

## Testing

```sh
cargo test -p sysmod-cheats
Longshot.exe mod check game/mods/cheats
```

## Why it is built in

It replaces `host/cheats.c` and the cheat rows of the old renderer menu. Raw memory access is of the unsafe tier, which a built-in mod holds without the player's code warning.
