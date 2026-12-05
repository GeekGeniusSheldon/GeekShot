# Colour vision (`system/colour-vision`)

A system mod.

Recolours the finished picture for red-green (Protan, Deutan) or blue-yellow (Tritan) colour vision deficiency. One
pass, `effects/correct.glsl`, runs after the CRT filter and before Longshot's overlays, in SDR or HDR. Off holds no
effect.

## Settings and keys

- `colour_vision` (choice: Off, Protan, Deutan, Tritan; Off; Graphics tab, Accessibility): kept in `longshot_options.ini`. The renderer reads the same row for the Insert menu's own palette.

No keys.

## API and permissions

- `longshot/gfx`, an output effect, under **`gfx.shader`**: the recolouring pass. It requires the feature `gfx.outputEffect`.
- `longshot/settings`, `longshot/log`.

## Sites and hooks

None.

## Testing

```sh
Longshot.exe mod test game/mods/colour-vision
```

## Why it is built in

It replaces the Insert menu's colour vision row (`gpu/vk/settings/colour_vision.cpp`), keeping its key, so players' files read the same. Built-in, it is there in every profile.
