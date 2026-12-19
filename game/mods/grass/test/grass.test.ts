// Grass's tests in the real game (README.md, Tests: no runner starts it yet): its row only, Grass distance following
// the setting and kept in the options file; what the site does is the crate's tests'. It needs grass's own
// Rust code running, which the fake game of `Longshot.exe mod test` has not (it holds the built-in Rust mods'
// manifests, not their code): there it is reported skipped. What runs without the game is the crate's own tests
// (src/tests.rs: the reach, the words the site scales and the site's hit, the row).

import type { Tests } from "longshot/testing";

export default {
  "Grass distance follows the setting at its site": { game: true, run: async (game, assert) => {
    await game.frames(2);
    assert.deepEqual(game.faults, [], "no fault");
    assert.ok(game.menuRow("grass_distance"), "its row in the Insert menu");
    for (const choice of [0, 3, 1, 2]) {
      game.setSetting("grass_distance", choice);
      await game.frames(2);
      assert.equal(game.setting("grass_distance"), choice);
    }
    assert.equal(game.optionsLine("grass_distance"), "2", "kept in longshot_options.ini");
    game.setSetting("grass_distance", 0);
    await game.frames(2);
    assert.deepEqual(game.faults, [], "still no fault");
  } },

} satisfies Tests;
