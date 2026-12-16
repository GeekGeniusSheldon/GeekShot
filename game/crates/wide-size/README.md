# wide-size

The widescreen picture's size, written once: the picture a shape (a monitor's, an output's, `HOS_ASPECT`'s) makes at
an Output resolution, the scene the game's upscaler takes in for it, the most pixels it may take (`HOS_WIDE_MAX_PX`),
the Output resolutions the game accepts and the one a new install starts at. The host's start, the renderer, the host's
Output resolution checks and the Insert menu all take their sizes from here, so none draws a picture another does not.

Every size is exact: a shape is a `Ratio`, two whole numbers (3440:1440 is 43:18), never a float, and a picture's
width is rounded half up to a whole multiple of 8. 1080 at a 3440 x 1440 monitor's shape, 2580, is 2584 wherever it is
worked out. (The host once passed that shape as a 32-bit float a hair under 3440/1440, and its start drew 2576 while
the menu said 2584.)

It owns no state and has no dependencies.

## Main parts

- `src/lib.rs`: `Ratio` (lowest terms; `shaped`, the picture takes it: more than 1 % off 16:9 and wider than tall;
  `clamp`, 5:4 to 48:9; `shaped_for` and `clamp_for`, the same for a headset, the VR Headset row on as the run starts,
  narrower too, to 3:4, square or taller: an eye's shape; `near`, within a share; `parse`, `HOS_ASPECT`'s `21:9`, `3440/1440` or `2.3889`), `width` (a
  height's width at a shape), `wide_size` (at most a pixel budget, the shape kept: an integer square root, 24 rows a
  step at 48:9; 640 wide at least, taller where narrower; the width kept within 5:4 to 48:9 when rounded to 8), `wide_picture` (an output already of the shape keeps its own pixels past the budget: 7680 x 2160),
  `picture` (a screen's and an output's shape to the picture, or `None` for the game's 16:9), `scene`, `shown`, the
  checks `own_shape`, `output_size_valid`, `output_default`, and the budget's reading (`max_switch`, `max_pixels`,
  read as C's `atof` for decimals; held from `LEAST_PX` to `MOST_PX`, the pictures the game draws, `max_capped` for
  the start's log).
- `src/ffi.rs`: the C side, `hos_output_size_valid`, `hos_output_default`, `hos_wide_ratio_parse`, `hos_wide_max_parse`
  (the renderer's budget read as the start reads it) and
  `hos_wide_shown` (`host/hos_wide_size.h`): the only `unsafe`. A null out-pointer is left alone; nothing panics.

## Who uses it

- The game's Rust library (`longshot-rs`, `pub use wide_size;`) carries the C side to `host/nn_applet.c` (the Output
  resolution's checks and default), `host/hos_main.c` (`HOS_ASPECT`'s shape) and `host/rx_backend.c` (the picture
  when the start made none).
- The widescreen system mod (`game/mods/widescreen`, `Picture::for_screen`), which `game_wide_picture`
  (`game/crates/longshot-game`, `game/game.h`) runs at the start.
- The Insert menu's Output resolution (`game/crates/api`, `services/output.rs`: each size's picture, the Aspect ratio's
  moves, Custom output size's check).

## Tests

`cargo test -p wide-size`: every screen's picture as the host's C drew it, the half-up rounding at every height for
the common monitors, `HOS_ASPECT`'s forms, the budget, sizes past any screen's (no overflow), and the C side.
`host/tests/output/resolution.cpp` (`mise run test -- host -R output_resolution`) calls the C side from C++, the crate
linked as the game links it. The widescreen mod's and the menu's tests check their pictures through it.
