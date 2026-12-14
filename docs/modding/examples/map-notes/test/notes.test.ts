// Map Notes' tests, run with `Longshot.exe mod test` on the game's engine over a fake game: no game needed. The fake
// map's pages are made up; a page's map space is the world's x and z, and the pause map draws it from (640, 360) at a
// pixel a metre (game.map: docs/modding/testing.md).

import type { FakeGame, Tests } from "longshot/testing";

/** In play on a made-up field whose page is "Field", Link at (10, 0, -20). */
async function inField(game: FakeGame) {
  game.enterMap("test-field").setPlayer({ position: { x: 10, y: 0, z: -20 } });
  game.map.places({ "*": { page: "Field" } });
  await game.frames(1);
}

export default {
  "leaves a note where Link stands, on both map screens": async (game, assert) => {
    await inField(game);
    game.input.tapKey("N");
    await game.frames(2);
    const [m] = game.map.markers;
    assert.equal(game.map.markers.length, 1);
    assert.deepEqual([m.layer, m.id, m.page, m.xz, m.state], ["notes", "note-1", "Field", [10, -20], "todo"]);
    assert.ok("texture" in m.icon, "its picture is the mod's PNG");
    assert.ok(m.pause && m.minimap);
    assert.deepEqual(game.logs.map((l) => l.text), ["map notes: Note 1 left on Field"]);
  },

  "leaves no note where there is no map page": async (game, assert) => {
    game.enterMap("test-field").setPlayer({ position: { x: 0, y: 0, z: 0 } });
    await game.frames(1);
    game.input.tapKey("N");
    await game.frames(2);
    assert.deepEqual(game.map.markers, []);
    assert.deepEqual(game.logs.map((l) => l.text), ["map notes: this place has no map page"]);
  },

  "turns the map's cursor on": async (game, assert) => {
    await game.frames(1);
    assert.equal(game.map.cursor.on, true);
    assert.equal(game.map.cursor.snap, true);
  },

  "shows a note's panel while the cursor is on it, and ticks it when chosen": async (game, assert) => {
    await inField(game);
    game.input.tapKey("N");
    await game.frames(2);
    game.map.open("Field");
    game.map.moveCursor({ x: 650, y: 340 });   // (the note: 640 + 10, 360 - 20)
    await game.frames(2);
    assert.equal(game.ui.text(), "Note 1 To do: A to tick");
    assert.equal(game.map.choose(), true);
    await game.frames(2);
    assert.equal(game.map.markers[0].state, "done");
    assert.equal(game.ui.text(), "Note 1 Done");
    game.map.moveCursor({ x: 100, y: 100 });   // (off it)
    await game.frames(2);
    assert.equal(game.ui.text(), "");
  },

  "does not start without map.draw": async (game, assert) => {
    game.revoke("map.draw");
    await assert.rejects(game.start(), /PermissionError/);
  },
} satisfies Tests;
