# Grass (`system/grass`)

Decorative grass covers short blades, tufts and moss. The simulated grass around the character has its own
renderer and sliders in system/graphics. Both appear under Graphics → View Distance & Vegetation.

## Settings and keys

The profile keeps `grass_distance` in the system/grass table. Original, 2×, 3× and 4× keep indices 0 through 3.
Auto (4, the default) follows the distance preset. For example, `LONGSHOT_SET=system/grass:grass_distance=1`
sets double distance for one run.

## API and permissions

The mod uses **`hooks.unsafe`** for the grass distance site in `sites.toml` and **`gfx.constants`** for flower motion.

Above 60 FPS, purple flowers can bend all the way to the ground. The flower update uses the same blend twice around a length limit and carries the result into the next frame. The mod sets a minimum of `1 - 0.866`, the blend for a 60 Hz step, on word 42 of the flower program's c3 buffer. The renderer applies it to the uploaded copy, so other programs still read the original foliage view. Damping and grass distance remain independent.

The game's foliage view makes the short blades' radius (22 m, 30 m in Zora's Domain) and their two fades for each
view every frame, in a block it then copies to the view's constants: the radius is word 75 there, the fades'
reciprocals words 46 and 47. The site `foliage.grassReach` is just before that copy: at n times the reach the radius is
n times as large and both fades n times as far. At Game's it changes nothing.

Every program of the blades reads the words from that copy: the patch picker and the game's GPU culling (8 variants
each, which the game switches between, such as on a sword swing's first frames), 4 small cell-culling programs, and
the 24 programs that draw the blades. The mod once scaled each program's copy (`gfx.programs.scaleConstant`); a
variant it didn't name kept the game's radius on the frames it ran, and the blades past it flashed out (#4186 in
Hyrule Field, then the Lost Woods, Kokiri Forest, the Sacred Forest Meadow and Zora's River).

The site is checked by its guards: the stores of the three words where the handler finds them (`sp+0x204`, `sp+0x190`,
`sp+0x194`), the fade pair's `stp` and `ldp` and the radius's `ldr`. If a build moves them, the site doesn't place and
the mod is held back, the grass at the game's reach. The radius's `fmov #22, #30` is not a guard, so that a code patch
that changes the radius still applies (its radius is scaled like the game's).

## Tests

`cargo test -p sysmod-grass` (the reach, the words the site scales, its guards, the row), and
`test/grass.test.ts` (the setting followed in the game, kept in the options file). It needs the real game: the fake
game skips it, and `dev.py game-tests` can't run it yet, since the game's test mode loads its target as a local mod and
refuses a `system/` id.

## In the game

At the first view the log says `grass: the foliage view's radius 22, fades 0.002634859 0.0014420771; the radius made
88` at 4x (the game's words, 30 in Zora's Domain, then the radius the site made). Grass distance at Game's, 2x and 4x
in a field (Hyrule Field, Kokiri Forest's tufts): the blades reach that much further.

A sword swing at 4x, by a mossy stone wall in Hyrule Field or in the Lost Woods, Kokiri Forest, the Sacred Forest
Meadow or Zora's River: swing a few times. The moss and tufts past the game's reach stay through every swing.
