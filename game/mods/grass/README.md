# Grass (`system/grass`)

Decorative grass covers short blades, tufts and moss. The simulated grass around the character has its own
renderer and sliders in system/graphics. Both appear under Graphics → View Distance & Vegetation.

## Settings and keys

The profile keeps `grass_distance` in the system/grass table. Original, 2×, 3× and 4× keep indices 0 through 3.
Auto (4, the default) follows the distance preset. For example, `LONGSHOT_SET=system/grass:grass_distance=1`
sets double distance for one run.

## API and permissions

A Rust system mod. Grass distance holds six `gfx.programs.scaleConstant` hooks (**`gfx.constants`**), word 75 of the
compute programs `383a566958350efe`'s and `b612216258832b9c`'s `c3` (the radius: the patch picker's 22 m and, where that
one doesn't run, the game's GPU culling's 30 m) and words 46 and 47 of `43ec86f35fd937b9`'s and
`8a8304edb7bdf4bf`'s (the fades, each a reciprocal: `reciprocal`), on the copy the GPU reads; at Game's it holds none,
so the renderer copies nothing. A change sets their factor (`setFactor`).

## Tests

`cargo test -p sysmod-grass` (the hooks' options as the renderer takes them, the row), and
`python -I scripts/dev.py game-tests game/mods/grass` (the hooks' factor following the setting in the game).

## In the game

Grass distance at Game's, 2x and 4x in a field (Hyrule Field, Kokiri Forest's tufts): the blades reach that much
further, and the log says `vk: program hooks: program 383a566958350efe c3 word 75 22 -> 88` at 4x.
