// The props and the event's two editors, on the fake game (cargo test -p modtool runs these too).
import type { FakeGame, Tests } from "longshot/testing";
import shipped from "../data/props.json" with { type: "json" };

const day = (game: FakeGame, text: string) => game.systemMod("seasonal-events").setSetting("mock_now", text);
const flying = (game: FakeGame) => game.camera.view?.overridden === true;
const buttons = (game: FakeGame) => game.menu.pauseButtons.length;

const props = (game: FakeGame) => game.gfx.world.shapes.filter((s) => s.kind === "model").length;

async function play(game: FakeGame, date: string) {
  day(game, date);
  game.setSetting("props_editor", true);
  game.setPlayer({ position: { x: 0, y: 0, z: 0 } });
  game.camera.set({ position: { x: 0, y: 2, z: 5 }, target: { x: 0, y: 1, z: 0 }, fov: 50 });
  game.enterMap("Market_Child");
  await game.frames(10);
}
// (the models load off the frame, as long as the PC takes)
async function propsUp(game: FakeGame): Promise<boolean> {
  for (let i = 0; i < 2000 && !props(game); i++) await game.frames(1);
  return props(game) > 0;
}
async function press(game: FakeGame, key: string) {
  game.input.tapKey(key);
  await game.frames(10);
}

export default {
  // (Market_Child's street is about 100 m; the wayward wreath s-mkt-wreath hung at 109.112, 9 m above it)
  "the Market_Child wreaths stay at shopfront height: the wayward high one is gone": async (_game, assert) => {
    const high = (shipped as { id?: string; map: string; prop: string; y?: number }[])
      .filter((p) => p.map === "Market_Child" && p.prop === "wreath" && (p.y ?? 0) > 103);
    assert.deepEqual(high.map((p) => p.id), [], "no Market_Child wreath hangs high above the street");
  },

  "Build mode does not start while the event is off, and has no button": async (game, assert) => {
    await play(game, "2026-07-25");
    assert.equal(buttons(game), 0);
    await press(game, "F6");
    assert.equal(flying(game), false);
  },

  "the event over takes the props down and gives the view back; on again, the button is back": async (game, assert) => {
    await play(game, "2026-12-25");
    assert.ok(await propsUp(game), "props are up");
    assert.equal(buttons(game), 1);
    await press(game, "F6");
    assert.equal(flying(game), true, "Build mode flies");
    day(game, "2026-07-25");
    await game.frames(10);
    assert.deepEqual([flying(game), buttons(game), game.gfx.world.shapes.length], [false, 0, 0]);
    day(game, "2026-12-25");
    await game.frames(10);
    assert.equal(flying(game), false, "it does not start by itself");
    assert.equal(buttons(game), 1);
    assert.ok(await propsUp(game), "props are up again");
  },

  "starting one editor stands the other down, either way round": async (game, assert) => {
    await play(game, "2026-12-25");
    game.setSetting("lights_editor", true);
    const said = (text: string) => game.logs.filter((l) => l.text.includes(text)).length;
    await press(game, "F6");
    assert.deepEqual([flying(game), said("props builder: on")], [true, 1]);
    await press(game, "F5");
    assert.deepEqual([flying(game), said("props builder: off"), said("lights helper: on")], [true, 1, 1]);
    await press(game, "F6");
    assert.deepEqual([flying(game), said("lights helper: off"), said("props builder: on")], [true, 1, 2]);
    await press(game, "F6");
    assert.equal(flying(game), false, "the game has its camera back");
  },

  "a cutscene and a pause borrow the view from Build mode, and an edit pressed there is not made": async (game, assert) => {
    await play(game, "2026-12-25");
    assert.ok(await propsUp(game), "props are up");
    await press(game, "F6");
    for (const mode of ["movie", "paused"] as const) {
      game.setState({ mode });
      await game.frames(5);
      assert.deepEqual([flying(game), game.menu.pauseButtons], [false, ["Build mode: on"]], mode);
      await press(game, "MouseLeft");
      game.setState({ mode: "play" });
      await game.frames(5);
      assert.equal(flying(game), true, `after ${mode}`);
    }
    assert.equal(game.logs.filter((l) => l.text.includes("props: placed")).length, 0);
  },

  "Build mode asked for in a pause says so at once, and starts when play goes on": async (game, assert) => {
    await play(game, "2026-12-25");
    game.setState({ mode: "paused" });
    await press(game, "F6");
    assert.deepEqual([flying(game), game.menu.pauseButtons], [false, ["Build mode: on"]]);
    await press(game, "F6");
    assert.deepEqual(game.menu.pauseButtons, ["Build mode: off"], "and taken back");
    await press(game, "F6");
    game.setState({ mode: "play" });
    await game.frames(5);
    assert.equal(flying(game), true);
  },

  "nothing is placed until the map's props are loaded and counted": async (game, assert) => {
    await play(game, "2026-12-25");
    const said = (text: string) => game.logs.some((l) => l.text.includes(text));
    await press(game, "F6");
    let pressed = 0;
    for (; pressed < 4000 && !said("props: hung"); pressed++) {
      assert.ok(!said("props: placed"), `press ${pressed}, props still loading`);
      game.input.tapKey("MouseLeft");
      await game.frames(1);
    }
    await game.frames(30);
    if (!said("props: placed")) await press(game, "MouseLeft");
    assert.ok(said("props: placed"), "and then it is");
  },

  "an old save's prop the mod has no model of is not waited for": async (game, assert) => {
    game.seedStorage("global", { props_placed: [{ id: "u1", map: "Market_Child", prop: "gone", x: 9, y: 0, z: 9 }] });
    await play(game, "2026-12-25");
    const said = (text: string) => game.logs.some((l) => l.text.includes(text));
    for (let i = 0; i < 4000 && !said("props: hung"); i++) await game.frames(1);
    assert.ok(said("props: gone:"), "its load failed");
    await press(game, "F6");
    for (let i = 0; i < 400 && !said("props: placed"); i++) await press(game, "MouseLeft");   // (the ghost loads first)
    assert.ok(said("props: placed"));
  },

  "a Tektite that comes later wears its hat too, and takes it along": async (game, assert) => {
    day(game, "2026-12-25");
    game.setPlayer({ position: { x: 0, y: 0, z: 0 } });
    game.enterMap("KokiriForest_Child");
    const hung = () => game.logs.some((l) => l.text.includes("props: hung"));
    for (let i = 0; i < 4000 && !hung(); i++) await game.frames(1);
    assert.ok(hung(), "every prop is up");
    const without = props(game);
    game.setActor("late", { type: "Enemy_Tektite", position: { x: 1, y: 0, z: 1 } });
    await game.frames(90);
    assert.equal(props(game), without + 1);
    game.removeActor("late");
    await game.frames(90);
    assert.equal(props(game), without);
  },
} satisfies Tests;
