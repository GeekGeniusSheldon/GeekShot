# CRT filter (`system/crt`)

A system mod.

A CRT look over the finished picture, the game's HUD included: one of four filters (Lottes aperture grille, Lottes
consumer TV, Hyllian Fast, zfast CRT) over a virtual raster of 240, 480 or 720 lines. After downsampling, the Lottes styles
decode that raster once into linear light. The filter then draws the output, after the window's scaling and before Longshot's overlays. With the
filter Off it holds no effect, so the renderer makes no pass and no image.

## Settings and keys

- `crt_filter` (choice, Off; Display tab, CRT filter): the filter.
- `crt_lines` (choice: 240, 480, 720; 240; shown while the filter is on): the virtual raster.

Both are kept in `longshot_options.ini`. No keys.

## API and permissions

- `longshot/gfx`, an output effect, under **`gfx.shader`**. It requires the feature `gfx.outputEffect`.
- `longshot/game`, `longshot/settings`, `longshot/log`.

## Sites and hooks

None.

## Testing

```sh
Longshot.exe mod test game/mods/crt
```

## Why it is built in

It replaces the Insert menu's CRT rows (`gpu/vk/settings/crt.cpp`), keeping their keys and places. The shaders are adapters of pinned libretro sources (`third_party/crt_shaders`); `Longshot.exe mod shaders` compiles them.
