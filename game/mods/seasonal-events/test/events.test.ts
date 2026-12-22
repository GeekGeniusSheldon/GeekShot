// The events' dates, the switch, the date pretended and the welcome, on the fake game (cargo test -p modtool runs these too).
import type { FakeGame, Tests } from "longshot/testing";
import { EVENTS, inDates, parseMock } from "../src/events.ts";

const welcomes = (game: FakeGame) => game.logs.filter((l) => l.text.includes("welcome shown")).length;

export default {
  "Christmas is 24 and 25 December, both days whole": (_game, assert) => {
    const on = (text: string) => inDates(EVENTS[0], parseMock(text)!);
    assert.deepEqual(["2026-12-23 23:59", "2026-12-24", "2026-12-25 23:59", "2026-12-26"].map(on), [false, true, true, false]);
  },

  "an event may run over the new year": (_game, assert) => {
    const on = (text: string) => inDates({ ...EVENTS[0], from: [12, 30], to: [1, 2] }, parseMock(text)!);
    assert.deepEqual(["2026-12-29", "2026-12-30", "2027-01-01", "2027-01-02 23:59", "2027-01-03"].map(on), [false, true, true, true, false]);
  },

  "only a real date and time is one to pretend": (_game, assert) => {
    for (const bad of ["", "christmas", "2026-13-01", "2026-02-30", "2026-12-25 24:00", "2026-12-25 18:75"]) assert.equal(parseMock(bad), null, bad);
    assert.equal(parseMock("2026-12-25T18:05")?.getMinutes(), 5);
  },

  "the date and the switch turn the event on and off in play": async (game, assert) => {
    game.enterMap("KokiriForest_Child");
    const now = async (day: string) => { game.setSetting("mock_now", day); await game.frames(3); return game.setting("christmas_live"); };
    assert.equal(await now("2026-07-25"), false);
    assert.equal(await now("2026-12-25"), true);
    game.setSetting("christmas_event", false);
    await game.frames(3);
    assert.equal(game.setting("christmas_live"), false);
    game.setSetting("christmas_event", true);
    await game.frames(3);
    assert.equal(game.setting("christmas_live"), true);
    assert.equal(await now("2026-12-26"), false);
  },

  "the switch is on its page all year, and on the Gameplay tab within the dates, one switch": async (game, assert) => {
    const shown = () => ["christmas_event", "christmas_event_now"].map((k) => game.menuRow(k)?.shown);
    const state = () => ["christmas_event", "christmas_event_now", "christmas_live"].map((k) => game.setting(k));
    const day = async (text: string) => { game.setSetting("mock_now", text); await game.frames(3); };
    await day("2026-12-23");
    assert.deepEqual(shown(), [true, false]);
    game.setSetting("christmas_event", false);
    await game.frames(3);
    await day("2026-12-24");
    assert.deepEqual(shown(), [true, true]);
    assert.deepEqual(state(), [false, false, false], "switched off before the day, it stays off");
    game.setSetting("christmas_event_now", true);
    await game.frames(100);
    assert.deepEqual(state(), [true, true, true], "on from the Gameplay tab");
    game.setSetting("christmas_event_now", false);
    await game.frames(100);
    assert.deepEqual(state(), [false, false, false], "off from there, its row still there");
    assert.deepEqual(shown(), [true, true]);
    game.setSetting("christmas_event", true);
    await game.frames(3);
    assert.deepEqual(state(), [true, true, true], "on from its page");
  },

  "the switch on the Christmas mod's own page is the same one": async (game, assert) => {
    const christmas = game.systemMod("christmas");
    const state = () => [game.setting("christmas_event"), game.setting("christmas_event_now"), christmas.setting("christmas_enabled"), game.setting("christmas_live")];
    game.setSetting("mock_now", "2026-12-24");
    await game.frames(5);
    assert.deepEqual(state(), [true, true, true, true]);
    for (const on of [false, true]) {
      christmas.setSetting("christmas_enabled", on);
      await game.frames(5);
      assert.deepEqual(state(), [on, on, on, on], "from the mod's page");
    }
    for (const id of ["christmas_event", "christmas_event_now"]) for (const on of [false, true]) {
      game.setSetting(id, on);
      await game.frames(5);
      assert.deepEqual(state(), [on, on, on, on], `from ${id}`);
    }
  },

  "switched off in an earlier run, every one of them starts off": async (game, assert) => {
    game.setSetting("mock_now", "2026-12-24");
    game.setSetting("christmas_event", false);
    await game.frames(5);
    assert.deepEqual([game.setting("christmas_event"), game.setting("christmas_event_now"),
      game.systemMod("christmas").setting("christmas_enabled"), game.setting("christmas_live")], [false, false, false, false]);
  },

  "a press on the Gameplay tab holds, whichever frame of the second it comes on": async (game, assert) => {
    game.setSetting("mock_now", "2026-12-24");
    await game.frames(3);
    for (let i = 0; i < 70; i++) {                   // (the dates are read again once a second)
      const on = i % 2 === 1;
      game.setSetting("christmas_event_now", on);
      await game.frames(2);
      assert.deepEqual([game.setting("christmas_event"), game.setting("christmas_event_now")], [on, on], `press ${i}`);
      await game.frames(i % 3);
    }
  },

  "no welcome to an event whose mod the player switched off": async (game, assert) => {
    game.systemMod("christmas", { off: true });
    game.setSetting("mock_now", "2026-12-25");
    game.enterMap("KokiriForest_Child");
    await game.frames(5);
    assert.equal(welcomes(game), 0);
  },

  "the welcome is shown once a run, whatever comes after": async (game, assert) => {
    game.setSetting("mock_now", "2026-12-25");
    await game.frames(5);
    assert.equal(welcomes(game), 0, "not before play");
    game.enterMap("KokiriForest_Child");
    await game.frames(5);
    assert.equal(welcomes(game), 1);
    game.enterMap("Market_Child");
    await game.frames(5);
    for (const on of [false, true]) { game.setSetting("christmas_event", on); await game.frames(5); }
    assert.equal(welcomes(game), 1);
  },
} satisfies Tests;
