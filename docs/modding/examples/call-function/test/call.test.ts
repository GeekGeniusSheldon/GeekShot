// Call Function's tests, against the fake game: its sites.toml as the build reads it, the function stood in for by the
// test (game.sites.answer: what it gives back; game.sites.calls: what it was called with).

import type { FakeGame, Tests } from "longshot/testing";

const said = (game: FakeGame) => game.logs.filter((l) => l.level !== "debug").map((l) => l.text);

export default {
  "the function is called once with the text's address, and its answer logged": async (game, assert) => {
    await game.frames(1);
    game.sites.answer("textLength", { length: 5 });
    await game.frames(90);
    const calls = game.sites.calls("textLength");
    assert.equal(calls.length, 1);
    assert.equal(calls[0].max, 64);
    assert.equal(typeof calls[0].text, "number");
    assert.deepEqual(said(game).filter((t) => t.startsWith("the game says")), [
      'the game says "Hylia" is 5 bytes long',
    ]);
  },

  "a game not built with the function says so": async (game, assert) => {
    game.sites.notBuilt("textLength", "not found in this game's code");
    await game.frames(90);
    assert.ok(said(game).some((t) => t.startsWith("textLength could not be called: ")));
  },
} satisfies Tests;
