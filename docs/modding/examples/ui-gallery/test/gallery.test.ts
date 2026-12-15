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

  "a list is put in order by the keys, the pad and its handles": async (game, assert) => {
    await focusWindow(game);
    const row = (name: string) => game.ui.find({ focusKey: `order:${name}` });
    for (let i = 0; i < 30 && game.ui.focused().control !== row("First").id; i++) {
      game.ui.nav("down");
      await game.frames(1);
    }
    await game.frames(30);   // (the page scrolled to it)
    const shows = async (order: string) => {
      await game.frames(30);
      assert.ok(game.ui.text().includes(order), `the order is ${order}: ${game.ui.text()}`);
    };
    // (Ctrl+Space grabs, Down moves, Enter drops)
    game.ui.key(0x20, { ctrl: true });
    await game.frames(2);
    assert.deepEqual(game.ui.hints().map((h) => h.label), ["Move", "Drop", "Cancel", "Drop"], "held: its hints");
    game.ui.nav("down");
    game.ui.nav("confirm");
    await shows("Second, First, Third");
    assert.equal(game.ui.focused().control, row("First").id, "the focus stays on it");
    // (the pad's Y, then B: put back)
    game.ui.nav("compact");
    game.ui.nav("down");
    game.ui.nav("back");
    await shows("Second, First, Third");
    // (the pad's Y, Up, Y)
    game.ui.nav("compact");
    game.ui.nav("up");
    game.ui.nav("compact");
    await shows("First, Second, Third");
    // (the third dragged by its handle onto the first; the focus walked to it first, so the page shows it)
    game.ui.nav("down");
    game.ui.nav("down");
    await game.frames(30);
    const handles = game.ui.findAll({ kind: "Box" }).filter((n) => n.props?.part === "handle");
    assert.equal(handles.length, 3);
    game.ui.drag(handles[2]!, row("First"));
    await shows("Third, First, Second");
  },

  "it draws in each theme": async (game, assert) => {
    for (const theme of [0, 1, 2] as const) {
      game.ui.theme(theme);
      await game.frames(2);
      const png = game.ui.snapshot();
      assert.ok(png.length > 8 && png[0] === 0x89, `a picture in theme ${theme}`);
    }
  },

  "a pad Keybind takes the controller's buttons held, not a key": async (game, assert) => {
    await focusWindow(game);
    const pad = () => game.ui.find({ focusKey: "pad" });
    game.ui.click(pad().id);
    await game.frames(1);
    game.ui.key(0x71);   // (F2: no button)
    await game.frames(2);
    assert.equal(pad().value, "", "a key is no button");
    game.input.setPad({ buttons: { l: true } });
    await game.frames(2);
    game.input.setPad({ buttons: { r: true } });
    await game.frames(2);
    assert.equal(pad().value, "", "nothing while a button is held");
    game.input.setPad({ buttons: { l: false, r: false } });
    await game.frames(3);
    assert.equal(pad().value, "l+r", "L and R, held together, then let go");
  },
} satisfies Tests;
