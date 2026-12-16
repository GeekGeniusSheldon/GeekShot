# Grass (`system/grass`)

Decorative grass covers short blades, tufts and moss. The simulated grass around the character has its own
renderer and sliders in system/graphics. Both appear under Graphics → View Distance & Vegetation.

## Settings and keys

The profile keeps `grass_distance` in the system/grass table. Original, 2×, 3× and 4× keep indices 0 through 3.
Auto (4, the default) follows the distance preset. For example, `LONGSHOT_SET=system/grass:grass_distance=1`
sets double distance for one run.

## API and permissions

A Rust system mod. Grass distance holds seven `gfx.programs.scaleConstant` hooks (**`gfx.constants`**), word 75 of the
compute programs `383a566958350efe`'s, `b612216258832b9c`'s and `72de3bd84b077cc1`'s `c3` (the radius: the patch
picker's 22 m and, where that one doesn't run, the game's GPU culling's, 30 m in Zora's Domain and 22 m by Hyrule
Field's walls; `72de3bd84b077cc1` is a variant of that culling the game runs in its place on the 4 frames a sword
swing starts) and words 46 and 47 of `43ec86f35fd937b9`'s and
`8a8304edb7bdf4bf`'s (the fades, each a reciprocal: `reciprocal`), on the copy the GPU reads; at Game's it holds none,
so the renderer copies nothing. A change sets their factor (`setFactor`).

## Tests

`cargo test -p sysmod-grass` (the hooks' options as the renderer takes them, the row), and
`python -I scripts/dev.py game-tests game/mods/grass` (the hooks' factor following the setting in the game).

## In the game

Grass distance at Game's, 2x and 4x in a field (Hyrule Field, Kokiri Forest's tufts): the blades reach that much
further, and the log says `vk: program hooks: program 383a566958350efe c3 word 75 22 -> 88` at 4x.

A sword swing (#4186): at 4x by a mossy stone wall in Hyrule Field, swing a few times. The moss and tufts past the
game's 22 m stay through every swing, and the log says `program 72de3bd84b077cc1 c3 word 75 22 -> 88` at the first.
Without that hook they dropped out for the 4 frames each swing starts (69 patch groups drawn instead of 237).

## Programs not hooked

A culling program the radius hooks don't name keeps the game's radius on the frames it runs, so whatever is past it
drops out: the sword swing's flash above was one. Seen and left out:

- `a54f19e927d8faef`: it reads the same scene buffer words as `b612216258832b9c` and `72de3bd84b077cc1` (word 75 among
  them; their SPIR-V's `c3` reads are the same 161 words) and wrote the blades' patches (their indirect arguments)
  once, early in a run that started at the Hyrule Field wall, before any swing. Nothing was seen on screen from it, so
  it is not hooked (2026-12-16).

If short grass flashes or pops at the game's reach again, find the program that culls it then. Take `RX_VK_DRAW_STATS`
on a frame the grass is gone (`draw_stats.now`): the `args` line of the blades' `43ec86f35fd937b9` lists the programs
bound over their indirect arguments. Each `W:` is only a candidate (a writable binding, perhaps to another copy of the
buffer): keep those whose `vk <buffer>+<offset>` is the draw's `read from`. `RX_VK_WATCH_ADDRS=<the args address>`
confirms it: its list after each dispatch names the program that changed them. Then add that program's word 75 to
`PROGRAMS`, the way #4186 added `72de3bd84b077cc1`.
