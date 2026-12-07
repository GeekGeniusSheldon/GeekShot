// Quick Note's tests against the fake game: game.actionPrompt is what the action ring shows for the mod, and
// game.input.gameReads what the game reads from the controller after the mod's filter.

import type { Tests } from "longshot/testing";

export default {
  "Read on Y while Link is in play": async (game, assert) => {
    game.enterMap("test-room");
    await game.frames(2);
    assert.deepEqual(game.actionPrompt, { button: "Y", command: "QuickNote_Read" });
  },

  "a press of Y reads the note, and the game does not see it": async (game, assert) => {
    game.enterMap("test-room");
    await game.frames(2);
    game.input.setPad({ buttons: { y: true } });
    await game.frames(2);
    assert.equal(game.input.gameReads.buttons.y, false);
    game.input.setPad({ buttons: { y: false } });
    await game.frames(1);
    const read = game.logs.filter((l) => l.text.startsWith("note read")).map((l) => l.text);
    assert.deepEqual(read, ["note read: The Great Deku Tree wants to see you."]);
  },

  "out of play the ring is the game's again, and Y too": async (game, assert) => {
    game.enterMap("test-room");
    await game.frames(2);
    game.toTitle();
    await game.frames(2);
    assert.equal(game.actionPrompt, null);
    game.input.setPad({ buttons: { y: true } });
    await game.frames(1);
    assert.equal(game.input.gameReads.buttons.y, true);
  },

  "a game build without the ring's prompt: no prompt, and Y is the game's": async (game, assert) => {
    game.allowActionPrompt(false);
    game.enterMap("test-room");
    await game.frames(2);
    assert.equal(game.actionPrompt, null);
    game.input.setPad({ buttons: { y: true } });
    await game.frames(1);
    assert.equal(game.input.gameReads.buttons.y, true);
    assert.ok(game.logs.some((l) => l.text.includes("cannot show the note's prompt")));
  },
} satisfies Tests;
