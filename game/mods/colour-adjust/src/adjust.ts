// Picture adjustment's rows and its output effect, as data: what main.ts makes of the settings (and its tests check).

import type { OutputEffectOptions } from "longshot/gfx";

/** The rows' ids, in the menu's order. */
export const KEYS = ["picture_brightness", "picture_contrast", "picture_saturation", "picture_gamma"] as const;
/** Its place among the output effects: after the CRT filter's (-10), before Colour vision's (10), which recolours it. */
export const ORDER = 0;
/** The most the Brightness row moves the picture, in stops, at either end (its 100). */
export const STOPS = 1.5;

/** What the four rows hold (their values as the manifest declares them: brightness -100 to 100, the others percents). */
export interface Values {
  brightness: number;
  contrast: number;
  saturation: number;
  gamma: number;
}

/** The shader's params for the rows' values: brightness in stops, the others as factors. */
export function paramsOf(v: Values) {
  return {
    brightness: (v.brightness / 100) * STOPS,
    contrast: v.contrast / 100,
    saturation: v.saturation / 100,
    gamma: v.gamma / 100,
  };
}

/** Whether the picture is left as it is: every row at its default, so no effect is made and no GPU time is spent. */
export const isNeutral = (v: Values): boolean =>
  v.brightness === 0 && v.contrast === 100 && v.saturation === 100 && v.gamma === 100;

/** The output effect: one pass in nits while the game presents HDR (it takes the picture over the paper white), in
 *  half floats (a grade has no use for more). */
export function options(v: Values): OutputEffectOptions {
  return {
    passes: [{ shader: "effects/adjust.glsl", params: paramsOf(v) }],
    hdr: true,
    order: ORDER,
  };
}
