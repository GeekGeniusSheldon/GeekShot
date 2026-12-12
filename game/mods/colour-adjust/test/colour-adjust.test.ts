// Picture adjustment's tests, on the fake game (Longshot.exe mod test game/mods/colour-adjust; cargo test -p modtool runs
// them too): no effect while every row is at its default, the output effect each row makes, its place among the output
// effects, the rows' places in the menu and their lines in the options file. The pixels are the shader's, which the
// fake game does not draw.

import type { FakeGame, Tests } from "longshot/testing";
import { isNeutral, KEYS, ORDER, paramsOf, STOPS } from "../src/adjust.ts";

const effects = (game: FakeGame) => game.gfx.effects.filter((e) => e.at === "output");
const near = (a: number, b: number) => Math.abs(a - b) < 1e-6;

export default {
  "every row at its default: no effect, so no GPU time": async (game, assert) => {
    await game.frames(2);
    assert.equal(effects(game).length, 0);
  },

  "a row moved makes one output effect: one pass over the picture, in nits in HDR": async (game, assert) => {
    await game.frames(1);
    game.setSetting("picture_gamma", 130);
    await game.frames(1);
    const all = effects(game);
    assert.equal(all.length, 1);
    const [e] = all;
    assert.equal(e.hdr, true, "it takes nits while the game presents HDR");
    assert.equal(e.order, ORDER);
    assert.ok(ORDER > -10 && ORDER < 10, "after the CRT filter's (-10), before Colour vision's (10)");
    assert.equal((e.passes ?? []).length, 1);
    const [pass] = e.passes ?? [];
    assert.equal(pass.shader, "effects/adjust.glsl");
    assert.deepEqual(pass.inputs, [{ from: "picture", filter: "linear", edge: "clamp" }]);
    assert.deepEqual(pass.fills, ["OutputSize", "hdr", "paperWhite", "peakNits"]);
    const p = pass.params;
    assert.ok(near(p.brightness[0], 0) && near(p.contrast[0], 1) && near(p.saturation[0], 1), JSON.stringify(p));
    assert.ok(near(p.gamma[0], 1.3), JSON.stringify(p));
  },

  "each row reaches its param, with no new effect": async (game, assert) => {
    game.setSetting("picture_gamma", 120);
    await game.frames(1);
    const first = effects(game)[0].id;
    game.setSetting("picture_brightness", 50);
    game.setSetting("picture_contrast", 80);
    game.setSetting("picture_saturation", 150);
    await game.frames(1);
    assert.equal(effects(game).length, 1);
    assert.equal(effects(game)[0].id, first, "a row is a param of the effect there is");
    const p = (effects(game)[0].passes ?? [])[0].params;
    assert.ok(near(p.brightness[0], 0.5 * STOPS), JSON.stringify(p));
    assert.ok(near(p.contrast[0], 0.8) && near(p.saturation[0], 1.5) && near(p.gamma[0], 1.2), JSON.stringify(p));
  },

  "every row back at its default takes the effect away": async (game, assert) => {
    game.setSetting("picture_brightness", -30);
    game.setSetting("picture_saturation", 50);
    await game.frames(1);
    assert.equal(effects(game).length, 1);
    game.setSetting("picture_brightness", 0);
    await game.frames(1);
    assert.equal(effects(game).length, 1, "one row still moved");
    game.setSetting("picture_saturation", 100);
    await game.frames(1);
    assert.equal(effects(game).length, 0);
  },

  "the rows are the Display tab's Picture section, kept in the options file, which the presets leave alone": async (game, assert) => {
    await game.frames(1);
    const places = KEYS.map((k) => {
      const row = game.menuRow(k);
      assert.ok(row, `the ${k} row`);
      assert.ok(row!.presetExempt, `${k} is kept by the Quality presets`);
      return [row!.tab, row!.section, row!.order];
    });
    assert.deepEqual(places, [["display", "picture", 0], ["display", "picture", 10], ["display", "picture", 20],
      ["display", "picture", 30]]);
    game.setSetting("picture_contrast", 120);
    await game.frames(1);
    assert.equal(game.optionsLine("picture_contrast"), "120");
  },

  "a player's line in the options file is its setting": async (game, assert) => {
    game.setOptionsLine("picture_saturation", "60");
    await game.frames(1);
    assert.ok(near(((effects(game)[0].passes ?? [])[0].params.saturation ?? [0])[0], 0.6));
  },

  "turned off, its effect goes": async (game, assert) => {
    game.setSetting("picture_gamma", 150);
    await game.frames(1);
    await game.turnOff();
    await game.frames(1);
    assert.equal(effects(game).length, 0);
  },

  "the defaults are neutral, and any row moved is not": async (_game, assert) => {
    const neutral = { brightness: 0, contrast: 100, saturation: 100, gamma: 100 };
    assert.ok(isNeutral(neutral));
    assert.deepEqual(paramsOf(neutral), { brightness: 0, contrast: 1, saturation: 1, gamma: 1 });
    for (const key of Object.keys(neutral) as (keyof typeof neutral)[]) {
      assert.ok(!isNeutral({ ...neutral, [key]: neutral[key] + 5 }), key);
    }
    assert.ok(near(paramsOf({ ...neutral, brightness: 100 }).brightness, STOPS), "100 is the most, STOPS stops");
    assert.ok(near(paramsOf({ ...neutral, brightness: -100 }).brightness, -STOPS));
  },
} satisfies Tests;
