# Picture adjustment (`system/colour-adjust`)

A system mod.

Brightness, contrast, saturation and gamma sliders for the whole picture, for a screen that shows the game too dark,
too flat or too dull (laptop screens, mostly, which have no such controls of their own). One pass,
`effects/adjust.glsl`, runs after the CRT filter and before Colour vision's correction, in SDR or HDR. While every row
is at its default the mod makes no effect at all, so it costs nothing until a player moves one.

The pass is over the finished picture, the HUD included: a screen that is too dark is too dark for the hearts too. Its
sharpness is the Graphics tab's **Sharpness** row, which sharpens the 3D before the HUD; this mod has none of its own.

## Settings and keys

All four are rows of the Display tab's **Picture** section, kept in `settings.toml` (`store = "options"`), left alone by
the Quality presets.

- `picture_brightness` (slider, -100 to 100%, step 5; 0%): the picture lighter or darker, up to 1.5 stops either way.
- `picture_contrast` (slider, 50 to 150%, step 5; 100%): around mid grey, in log light, so the highlights do not clip.
- `picture_saturation` (slider, 0 to 200%, step 5; 100%): 0% is black and white.
- `picture_gamma` (slider, 0.50 to 2.00, step 0.05; 1.00): moves the middle tones and keeps black and white where they
  are; above 1.00 lifts the shadows, the usual fix for a screen that is too dark.

No keys.

## How it grades

In light, in this order: brightness, contrast (in log light around mid grey, no cut-off near black), gamma (on the
luminance with one scale for the channels, so a colour keeps its hue and HDR highlights above white are left alone),
then, when brightness or contrast can have raised the light past SDR white (HDR: the peak brightness), a roll-off of the
brightest channel above 80% of it, in log light, and last saturation (moved away from grey only as far as the gamut that
is left allows, so it neither brightens nor darkens a colour). The roll-off puts the brightest light the grade can make
from an input at SDR white (HDR: at the peak) exactly back on that level: that endpoint stays where it is for inputs up
to it, no channel clips on its own, bright tones stay apart instead of clipping together, and the curve is the identity as
the two sliders return to their defaults. Brighter HDR inputs, past the peak, continue through the shoulder, slowly and
in order, so the output can exceed the configured peak. In HDR the paper white can move with the sliders.

## Known limit

On Windows with NVIDIA Streamline DLSS Frame Generation, any active output effect (this one with a slider moved, the CRT
filter, Colour vision) makes the renderer withhold the HUD-less picture Streamline is otherwise given, so the HUD can
move with the scene in generated frames. At the defaults the mod makes no effect, so nothing changes.

## API and permissions

- `longshot/gfx`, an output effect, under **`gfx.shader`**: the grade. It requires the feature `gfx.outputEffect`.
- `longshot/settings`, `longshot/log`.

## Sites and hooks

None.

## Testing

```sh
Longshot.exe mod test game/mods/colour-adjust
```

The fake game checks the effect each row makes and the rows' places; the pixels are the shader's.

## Why it is built in

[#186](https://git.magicbean.dev/MagicBeanDev/Longshot/issues/186): players on screens with no brightness controls
had only the ReShade presets, a fixed list, or an imported shader edited by hand. Built in, the sliders are there in
every profile.
