// Cheats' smoke test, on the fake game (Longshot.exe mod test game/mods/cheats): it starts with no fault, its rows are
// in the Debug tab, and its settings read back as set. Its tools themselves are the Rust crate's tests.

import type { Tests } from "longshot/testing";

export default {
  "it starts, its rows are the Debug tab's, and its settings read back": async (game, assert) => {
    await game.frames(2);
    assert.deepEqual(game.faults, [], "no fault");
    assert.equal(game.menuRow("debug_tools")?.tab, "debug");
    assert.equal(game.setting("debug_tools"), false, "Debug tools: off at first");
    assert.equal(game.setting("movement_speed"), 0);
    game.setSetting("debug_tools", true).setSetting("movement_speed", 2);
    await game.frames(1);
    assert.equal(game.setting("debug_tools"), true);
    assert.equal(game.setting("movement_speed"), 2);
    assert.deepEqual(game.faults, [], "still no fault");
  },
} satisfies Tests;
