// The gallery through the fake game's UI: each control reached by the keys and the pad, changed by them and by the
// pointer, and drawn in each Menu theme.

import type { FakeGame, Tests } from "longshot/testing";

/** The window given the focus, as the player's click on it gives it (on its first button) */
const focusWindow = async (game: FakeGame) => {
  await game.frames(2);
  game.ui.click(game.ui.find({ focusKey: "default" }).id);
  await game.frames(1);
};

export default {
  "every control is reached by the keys and the pad": async (game, assert) => {
    await focusWindow(game);
    const missed = game.ui.reachable().missed;
    assert.deepEqual(missed, [], `every enabled control reached: ${JSON.stringify(missed)}`);
  },

  "a Choice steps with Left and Right and opens as a dropdown with a click": async (game, assert) => {
    await focusWindow(game);
    const choice = game.ui.find({ kind: "Choice", label: "Choice" });
    for (let i = 0; i < 20 && game.ui.focused().control !== choice.id; i++) {
      game.ui.nav("down");
      await game.frames(1);
    }
    assert.equal(game.ui.focused().control, choice.id, `Down reaches it: ${JSON.stringify(game.ui.focused())}`);
    game.ui.nav("right");
    await game.frames(2);
    const now = game.ui.find({ kind: "Choice", label: "Choice" });
    assert.equal(now.value, 2, "Right: the next option");
    assert.equal(game.ui.text(game.ui.find({ kind: "Choice", label: "Choice" })), "High", "its value, the kit's Text");
    game.ui.click(choice.id);
    await game.frames(1);
    assert.ok(game.ui.dropdown(), "a click opens its list");
    game.ui.pick(0);
    await game.frames(1);
    assert.equal(game.ui.find({ kind: "Choice", label: "Choice" }).value, 0, "the option picked");
  },

  "the HelpLine shows the help of the control the player is at": async (game, assert) => {
    await focusWindow(game);
    const choice = game.ui.find({ kind: "Choice", label: "Choice" });
    for (let i = 0; i < 20 && game.ui.focused().control !== choice.id; i++) {
      game.ui.nav("down");
      await game.frames(1);
    }
    await game.frames(2);
    const help = "Left and Right step; A or a click opens its list.";
    assert.ok(game.ui.text().includes(help), `the focused Choice's help: ${game.ui.text()}`);
  },

  "it draws in each theme": async (game, assert) => {
    for (const theme of [0, 1, 2] as const) {
      game.ui.theme(theme);
      await game.frames(2);
      const png = game.ui.snapshot();
      assert.ok(png.length > 8 && png[0] === 0x89, `a picture in theme ${theme}`);
    }
  },
} satisfies Tests;
