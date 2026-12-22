// The lying snow, on the fake game (cargo test -p modtool runs these too): the coat follows the map, the switch and the
// event, and the maps' rooms are named to it where the rooms' own numbers have them. What the coat looks like is the
// renderer's (gpu/vk/tests/coat) and a run's.

import type { FakeGame, Tests } from "longshot/testing";
import { shelters } from "../src/rooms.ts";
import rooms from "../data/rooms.json" with { type: "json" };

/** The day the seasonal events mod takes it to be: it says whether the event is on. */
const on = (game: FakeGame, day: string) => game.systemMod("seasonal-events").setSetting("mock_now", day);

const lying = (game: FakeGame) => game.gfx.coat.amount;

async function snowyMap(game: FakeGame) {
  on(game, "2026-12-25");
  game.enterMap("KokiriForest_Child");
  await game.frames(3);
}

export default {
  "the content module, which patches in the engine's own snow, loads: it may hear no event": async (game, assert) => {
    game.setSetting("weather", true);   // (the patches themselves are a run's to see: no other mod runs at this stage here)
    await game.frames(1);
    assert.equal(game.content?.error, null);
  },

  "it lies on a snowy map at once, and not on another": async (game, assert) => {
    await snowyMap(game);
    assert.equal(lying(game), 1);
    const [r, g, b] = game.gfx.coat.color;
    assert.ok(r > 0.4 && r <= g && g <= b && b < 0.8, "a cold white that the sun does not burn out");
    game.enterMap("HountedWasteland_Child");
    await game.frames(3);
    assert.equal(lying(game), 0);
    game.enterMap("Market_Adult");
    await game.frames(3);
    assert.equal(lying(game), 1);
  },

  "its switch fades it where Link stands": async (game, assert) => {
    await snowyMap(game);
    game.setSetting("lie_snow", false);
    await game.frames(30);
    assert.ok(lying(game) > 0.1 && lying(game) < 0.9, `half gone after half a second: ${lying(game)}`);
    await game.frames(60);
    assert.equal(lying(game), 0);
    game.setSetting("lie_snow", true);
    await game.frames(90);
    assert.equal(lying(game), 1);
  },

  "the event's switch fades it where Link stands too, both ways": async (game, assert) => {
    await snowyMap(game);
    on(game, "2026-07-25");
    await game.frames(30);
    assert.ok(lying(game) > 0.1 && lying(game) < 0.9, `half gone after half a second: ${lying(game)}`);
    await game.frames(60);
    assert.equal(lying(game), 0);
    on(game, "2026-12-25");
    await game.frames(30);
    assert.ok(lying(game) > 0.1 && lying(game) < 0.9, `half there after half a second: ${lying(game)}`);
    await game.frames(60);
    assert.equal(lying(game), 1);
  },

  "a load back into the same map brings it back at once": async (game, assert) => {
    await snowyMap(game);
    game.setState({ mode: "loading", loading: true });
    await game.frames(5);
    assert.equal(lying(game), 0);
    game.enterMap("KokiriForest_Child");
    await game.frames(3);
    assert.equal(lying(game), 1);
  },

  "none without the event": async (game, assert) => {
    on(game, "2026-07-25");
    game.enterMap("KokiriForest_Child");
    await game.frames(5);
    assert.equal(lying(game), 0);
  },

  "a room is a shelter turned as it is, its way in another past its end": async (_game, assert) => {
    const quarter = Math.PI / 2;
    const [hall, way] = shelters([{ at: [10, 20], half: [2, 5], turn: quarter, floor: 0, top: 7, passage: { length: -4, half: 1 } }]);
    assert.deepEqual([hall.x, hall.z, hall.halfX, hall.halfZ, hall.top], [10, 20, 2, 5, 7]);
    assert.ok(Math.abs((hall.yaw ?? 0) + 90) < 1e-6);
    // (its second axis is (-1, 0) on (x, z): the way out, at the other end, lies towards +x)
    assert.ok(Math.abs(way.x - 17) < 1e-6 && Math.abs(way.z - 20) < 1e-6, JSON.stringify(way));
    assert.deepEqual([way.halfX, way.halfZ, way.top], [1, 2, 7]);
  },

  "every map's rooms are shelters the coat takes": async (_game, assert) => {
    for (const [map, list] of Object.entries(rooms)) assert.ok(shelters(list as never).length <= 512, map);
  },
} satisfies Tests;
