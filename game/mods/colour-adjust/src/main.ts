// Picture adjustment, a system mod: brightness, contrast, saturation and gamma sliders for a screen that shows the game
// too dark, too flat or too dull (issue #186). TypeScript, through the public API alone: an output effect of
// longshot/gfx (docs/modding/gfx.md#output-effects) and four settings, rows of the Display tab's Picture section.
//
// One pass, effects/adjust.glsl (compiled beside it by `Longshot.exe mod shaders`), after the CRT filter and before
// Colour vision's correction. It is over the whole finished picture, the HUD with it: a screen that is too dark is too
// dark for the hearts too. It takes nits (`hdr: true`), so the same sliders move an HDR picture. While every row is at
// its default the mod makes no effect at all, so it costs nothing until a player moves one; a row moved sets the params
// of the effect there is (`set`), nothing is made again.

import type { Effect } from "longshot";
import gfx from "longshot/gfx";
import log from "longshot/log";
import settings, { changed } from "longshot/settings";
import { isNeutral, KEYS, options, paramsOf, type Values } from "./adjust.ts";

let effect: Effect | null = null;

const values = (): Values => ({
  brightness: settings.get("picture_brightness"),
  contrast: settings.get("picture_contrast"),
  saturation: settings.get("picture_saturation"),
  gamma: settings.get("picture_gamma"),
});

function update() {
  const v = values();
  if (isNeutral(v)) {
    effect?.release();
    effect = null;
  } else if (effect) {
    effect.set(paramsOf(v));
  } else {
    effect = gfx.outputEffect(options(v));
  }
}

update();
for (const key of KEYS) {
  changed.on(key, () => {
    try {
      update();
    } catch (e) {
      // (a refused effect leaves the picture as it is; the next change tries again)
      log.warn(`the picture adjustment could not be made: ${e instanceof Error ? e.message : String(e)}`);
    }
  });
}
