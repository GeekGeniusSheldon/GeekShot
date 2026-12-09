# Widescreen UI (`system/widescreen`)

A system mod.

The game on a wide or ultrawide screen: its picture at the screen's shape, the HUD laid out for it, the menus kept in
the middle 16:9 or extended to the screen's edges, movies and their sides, the pause menu's background and the area
title card reaching the picture's sides. While it is off, the game is drawn as it shipped.

## Settings and keys

Gameplay tab, HUD (`hud_layout` first, then `ultrawide_menus` and `fill_title_screen`):
- `ultrawide_menus` (choice: Full width, Centred with blurred sides, Centred with black bars, Extended; Centred, blurred
  sides).
- `fill_title_screen` (toggle, on): the title screen's movies (`Event/Movie/Dm_Title_*.webm`) zoomed to a wider
  picture's width, their top and bottom cut off; off, in the middle 16:9 as the story movies. Which movie plays is told
  by the host's OpenFile once a movie file is open (`game.h`'s `hos_movie_opened`).
- `hud_layout` (choice: Screen's edges, Middle 16:9, Custom; Screen's edges).
- Custom placement, on the Customize HUD Placement page (its link shown from Middle 16:9 on): `hud_health_x`/`_y`/
  `_scale`, `hud_buttons_x`/`_y`/`_scale`, `hud_minimap_x`/`_y`/`_scale` (offsets 0, scales 100), and
  `reset_hud_placement`.

The HUD toggle's key reaches it through the host.

A picture of another shape always shows the whole 16:9 frame: a wider one more at its sides, a narrower one (16:10, 4:3)
more above and below. The mod gives the cameras the picture's ratio at its sites and tells the core's lens that ratio
(`game_core::camera::lens::set_picture`), which opens the angle on a narrower picture. The rule is Metal Goose Solid's.

## API and permissions

A Rust system mod. Under **`hooks.unsafe`** it handles its own sites, which change the game's sizes, ratios and UI
panes. The host reaches it through `game.h` at its start (`set_picture`), each present, the HUD screens' update, the
HUD toggle and each movie file the game opens (`hos_movie_opened`).

Under **`gfx.seen`** it watches the item wheel's background (`gfx.programs.watch`, `seen`; `src/sides.rs`); whether
the frame drew the world is the scene mod's (`system/scene`). A frame that draws neither is a menu (the pause and
system menus, the map, a loading screen, a movie): with Centred menus the renderer shows the middle 16:9's sides
blurred or black then, and at no other time. Each present it tells the renderer those sides (`game.h`'s
`GameWideSides`); the renderer knows no program and no menu. Without either watch there are no sides.

## Sites and hooks

Its own sites (`sites.toml`): the `wide.*` sites (output and scene sizes, camera and projection ratios, clearance, HUD, bubble, movie, save picture) and the `ui.*` sites (panes' dirtiness, parents, placement and size, picture constants and draw, layout built).

## Testing

```sh
cargo test -p sysmod-widescreen
Longshot.exe mod check game/mods/widescreen
```

## Why it is built in

It replaces `host/hos_wide_ui.c`, the C widescreen sites, the widescreen part of `host/hos_main.c` and the renderer's menu sides, and the host calls into it each present.
