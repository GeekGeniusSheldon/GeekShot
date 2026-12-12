// The Progress window's tests, run with `Longshot.exe mod test game/mods/progress` over the fake game (also run by
// `cargo test -p modtool`): its rules alone (view.ts), on made-up lines and the catalogue's own texts, and the window
// and its companions as the player sees them, the lines' states from longshot/progress over the fake game's flags and
// placements.

import type { FakeGame, Tests, UiTreeNode } from "longshot/testing";
import log from "longshot/log";
import { LimitError } from "longshot";
import { lists, text } from "longshot/progress";
import { PlacementReads, Texts, areaOf, catalogueOf, cell, groups, kindCount, marks, nearestArea, zones } from "../src/view";
import type { Line, Show, State } from "../src/view";

const TITLE = "Done and left";

/** The player presses the window's key (F2) once */
async function pressKey(game: FakeGame): Promise<void> {
  await game.frames(1);
  game.input.holdKey("F2");
  await game.frames(1);
  game.input.releaseKey("F2");
  await game.frames(2);
  await drawn(game);
}

/** Frames until the window is drawn whole and a read of the game reached it */
async function drawn(game: FakeGame): Promise<void> {
  for (let i = 0; i < 90; i++) {
    const c = game.ui.commits;
    await game.frames(1);
    if (game.ui.commits === c && !game.ui.pending && i > 20)
      return;
  }
}

/** Frames until the text on screen has `part`. Fails after 3000 */
async function untilText(game: FakeGame, part: string): Promise<void> {
  for (let i = 0; i < 3000; i++) {
    if (game.ui.text().includes(part))
      return;
    await game.frames(1);
  }
  throw new Error(`"${part}" not on screen in 3000 frames: ` + game.ui.text().slice(0, 300));
}

/** Frames until the catalogue is resolved and read, which the corner panel shows by naming the area's lines */
const catalogueRead = (game: FakeGame): Promise<void> => untilText(game, "feasible");

/** Made-up placements of Gerudo Valley's map, as the player's game would give them (every other map missing, its lines
 *  never done): its two Pieces of Heart, the one behind the waterfall (a place's done key, no flag) and the Cliff
 *  Chest's (its chest's flag, named by its placement's id), neither needing anything */
const FALL = "00000000000c0001", CHEST = "00000000000c0002";
const CLIFF_CHEST = `IsTreasureBoxOpen.${0xc0002}`;
const VALLEY = "GerudoValley_Adult";

/** Link in Gerudo Valley, its Cliff Chest closed; `texts`, the game's texts (content.read's) */
function valley(game: FakeGame, texts?: Parameters<FakeGame["contentData"]>[0]["texts"]): FakeGame {
  game.contentData({ ...(texts ? { texts } : {}), placements: { [VALLEY]: [
    { id: FALL, actor: "Obj_GerudoValley_Heart_Piece", position: [0, 0, 10] },
    { id: CHEST, actor: "Obj_TBox_A_02", position: [5, 0, 0] },
  ] } });
  // (the corner panel on entering an area and the labels on: off by default, a player turns them on)
  game.setSetting("progress_corner", 1);
  game.setSetting("progress_marks", true);
  game.enterMap(VALLEY);
  game.setFlag(CLIFF_CHEST, 0, { kind: "bool" });
  return game;
}

/** Frames for a change of the game to reach the screen: the game reads the save's values once a second while
 *  Progress follows them, over some 7 frames, then the event and the frame after it */
const READ = 90;

/** Made-up lines (chapter 0 in area A unless said) with the catalogue's own lists */
function cat(lines: Partial<Line>[]): ReturnType<typeof catalogueOf> {
  return catalogueOf(lines.map((l, i) => ({ id: `chest.a.l${i}`, kind: "chest", area: "A", place: "A", chapter: 0,
    reward: "item", placements: [], ...l })), lists());
}

/** The catalogue's texts in a language, `own` over them (a made-up line's) */
const texts = (language: string, own: Record<string, string> = {}): Texts =>
  new Texts((k) => own[k] ?? text(k, { language }));
const EN = texts("en"), FR = texts("fr");
const WORDS = { done: "Done", later: "Later" };

export default {
  "a line's cell says what it needs while locked, and done once done": async (_game, assert) => {
    const c = cat([{ id: "chest.a.x" }]);
    const tx = texts("en", { "chest.a.x": "Chest", "chest.a.x.needs": "iron boots", "chest.a.x.detail": "In the lake" });
    assert.equal(cell(c, tx, c.lines[0], "locked", WORDS).text, "Iron boots");
    assert.equal(cell(c, tx, c.lines[0], "locked", WORDS).tone, "missing");
    assert.equal(cell(c, tx, c.lines[0], "done", WORDS).tone, "done");
    const later = texts("en", { "chest.a.x": "Chest" });
    assert.equal(cell(c, later, c.lines[0], "locked", WORDS).text, "Later", "no needs: later in the story");
  },

  "a line's texts show as the catalogue writes them, a capital at their start": async (_game, assert) => {
    const c = cat([{ id: "chest.a.x" }]);
    assert.deepEqual(texts("fr", { "chest.a.x.reward": "rubis rouge", "chest.a.x.needs": "arc des fées · adulte",
      "chest.a.x.detail": "au lever du soleil" }).parts(c.lines[0]),
    ["Rubis rouge", "Arc des fées · adulte", "Au lever du soleil"], "each part on its own, its age kept");
    // (the night its detail says stays there, under the list: the cell says its needs alone)
    const bridge = cat([{ id: "skulltula.gerudo_valley.small_bridge", kind: "skulltula", reward: "skulltula" }]);
    assert.equal(cell(bridge, EN, bridge.lines[0], "available", WORDS).text, "Boomerang");
    assert.equal(cell(bridge, FR, bridge.lines[0], "available", WORDS).text, "Boomerang", "the French one's capital");
  },

  "inside Hyrule Field, Link's area is the one of the line nearest him, else the lake or the ranch the save last named": async (_game, assert) => {
    assert.equal(areaOf("HyruleField_Child", null), "HyruleField");
    assert.equal(areaOf("HyruleField", "LakeHylia"), "LakeHylia");
    assert.equal(areaOf("Market_Adult", "LakeHylia"), "Market");
    const c = cat([{ place: "HyruleField", placements: ["0000000000000001"] }, { place: "LakeHylia", placements: ["0000000000000002"] },
      { place: "LonLonRanch", placements: ["0000000000000003"] }, { place: "Story", placements: ["0000000000000004"] }]);
    const at = new Map<string, [number, number, number]>([["0000000000000001", [0, 0, 0]], ["0000000000000002", [-200, 0, 560]],
      ["0000000000000003", [-90, 0, 245]], ["0000000000000004", [-200, 0, 555]]]);
    const near = (x: number, z: number): string | null => nearestArea(c, at, [x, 0, z]);
    assert.equal(near(-100, 250), "LonLonRanch");
    assert.equal(near(-190, 540), "LakeHylia", "a story line is no area's");
    assert.equal(near(20, -30), "HyruleField");
    assert.equal(nearestArea(c, new Map(), [0, 0, 0]), null, "the map's placements not read yet");
    assert.equal(areaOf("HyruleField_Adult", "LakeHylia", "LonLonRanch"), "LonLonRanch", "the nearest line wins");
    assert.equal(areaOf("Market_Adult", null, "LonLonRanch"), "Market");
  },

  "the atlas lists the story, then the areas in the story's order, each with its counts": async (_game, assert) => {
    const c = cat([{ place: "Story", area: "Story" }, { area: "GerudoValley", place: "GerudoValley" },
      { area: "KokiriForest", place: "KokiriForest" }, { area: "KokiriForest", place: "KokiriForest" }]);
    const z = zones(c, ["available", "available", "done", "locked"]);
    assert.deepEqual(z.map((x) => x.key), ["Story", "KokiriForest", "GerudoValley"]);
    assert.deepEqual(z[1], { key: "KokiriForest", done: 1, feasible: 0, total: 2 });
  },

  "an area's lines come kind by kind, feasible first, then not yet, then done; a reward switched off is left out": async (_game, assert) => {
    const c = cat([{ id: "done" }, { id: "locked" }, { id: "feasible", reward: "rupees" }, { id: "heart", kind: "heart", reward: "heart" }]);
    const states: State[] = ["done", "locked", "available", "available"];
    const names = (show: Show, off: string[] = []): string[][] =>
      groups(c, states, "A", show, new Set(off)).map((g) => g.lines.map((i) => c.lines[i].id));
    assert.deepEqual(names("all"), [["feasible", "locked", "done"], ["heart"]]);
    assert.deepEqual(names("feasible"), [["feasible"], ["heart"]]);
    assert.deepEqual(names("left"), [["feasible", "locked"], ["heart"]]);
    assert.deepEqual(names("all", ["heart", "rupees"]), [["locked", "done"]]);
    assert.deepEqual(kindCount(c, states, "chest"), { done: 1, total: 3 });
  },

  "the marks are the feasible lines with a placement in the map, nearest first": async (_game, assert) => {
    const c = cat([{ placements: ["00000000000000ff"] }, { placements: ["0000000000000010"] }, { placements: ["0000000000000011"] },
      {}, { kind: "skulltula", placements: ["0000000000000020", "0000000000000022"] }]);
    const states: State[] = ["available", "available", "locked", "available", "available"];
    // a Gold Skulltula's placement in the map is its id + 2 (Lake Hylia's pipe), the second of its line's
    const at = new Map<string, [number, number, number]>([["00000000000000ff", [10, 0, 0]], ["0000000000000010", [2, 0, 0]],
      ["0000000000000011", [1, 0, 0]], ["0000000000000022", [5, 0, 0]]]);
    assert.deepEqual(marks(c, states, at, [0, 0, 0], 5).map((m) => m.line), [1, 4, 0], "the locked one has no mark");
    assert.deepEqual(marks(c, states, at, [0, 0, 0], 1).map((m) => m.line), [1]);
    // (none past the labels' reach from where they are seen: the renderer would not draw it, and it would take a slot)
    assert.deepEqual(marks(c, states, at, [0, 0, 0], 5, 6).map((m) => m.line), [1, 4]);
    assert.deepEqual(marks(c, states, at, [10, 0, 0], 5, 6).map((m) => m.line), [0, 4], "from elsewhere, its own nearest");
  },

  "F2 opens the window, which asks for a save on the title screen": async (game, assert) => {
    game.toTitle();
    await pressKey(game);
    await untilText(game, "Load a save");
    assert.ok(game.ui.window(TITLE)?.open, "the window is open");
    assert.ok(game.ui.text().includes("Load a save"), game.ui.text());
    await pressKey(game);
    assert.ok(!game.ui.window(TITLE)?.open, "its key again closes it");
  },

  "in play, the window lists the story and the areas, and a chest opened shows done": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    await drawn(game);
    assert.ok(/Gerudo Valley[\s\S]*feasible/.test(game.ui.text()), "the corner panel on entering the area: " + game.ui.text().slice(0, 300));
    // (the corner panel off: it names the same lines, so the window alone answers what follows)
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    assert.ok(!game.ui.text().includes("feasible"), "the corner panel gone with its setting off");
    await pressKey(game);
    const before = game.ui.text();
    assert.ok(before.includes("Gerudo Valley"), before.slice(0, 1400));
    assert.ok(before.includes("Cliff Chest"), "Link's area chosen, its feasible chest listed");
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    await drawn(game);
    assert.ok(!game.ui.text().includes("Cliff Chest"), "opened, it leaves what is feasible");
    game.ui.activate("All");
    await drawn(game);
    assert.ok(game.ui.text().includes("Cliff Chest"), "All shows it again, done");
  },

  "a place checked shows at the window's next read, and an area takes the game's own name when it has one": async (game, assert) => {
    valley(game, { USen: { "LocationMsg/Location.msbt": { GerudoValley: "Valley of the Gerudo" } } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(1);
    await pressKey(game);
    const before = game.ui.text();
    assert.ok(before.includes("Valley of the Gerudo"), "the game's name: " + before.slice(0, 600));
    assert.ok(before.includes("Cliff Chest"), before.slice(0, 600));
    // (the kit draws a list's scroll bar 12 px wide at its right end: the rows end before it, as the Insert menu's do)
    for (const focusKey of ["zones", "lines"]) {
      const list = game.ui.find({ focusKey }), box = game.ui.layout(list);
      const ends = game.ui.findAll({ kind: "Box" }, { within: list }).map((n) => {
        const r = game.ui.layout(n);
        return r.x + r.width;
      });
      assert.ok(ends.length > 0 && Math.max(...ends) <= box.x + box.width - 12,
        `${focusKey}: rows end at ${Math.max(...ends)}, the scroll bar starts at ${box.x + box.width - 12}`);
    }
    game.checkPlace(FALL, { map: VALLEY });
    await game.frames(READ);
    assert.ok(!game.ui.text().includes("Waterfall"), "checked, it leaves what is feasible at the next read");
  },

  // (the game's watches cost its main thread every frame: 365 flags followed and the save's whole list of places
  //  compared each frame took 0.13 to 0.18 ms of a laptop's frame, for a panel and a window that read a few times a second)
  "in play, panel, marks and window on, the game reads nothing every frame for the mod, and each change shows at the next read": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 2);
    game.setSetting("progress_marks", true);
    await catalogueRead(game);
    await game.frames(240);
    // (the flags only: the items are watched through every mod's tests since main's #3628, the runner's setup holding
    //  items.grant for the whole run so that game.give gives; the mod's manifest asks no items.read)
    assert.equal(game.watched.flags, 0, `panel and marks: nothing read every frame (${JSON.stringify(game.watched)})`);
    const feasible = (): number => Number(/(\d+) feasible/.exec(game.ui.text())?.[1] ?? -1);
    const was = feasible();
    assert.ok(was > 0, game.ui.text().slice(0, 600));
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    assert.equal(feasible(), was - 1, "the panel's count, a second later");
    game.setFlag(CLIFF_CHEST, 0, { kind: "bool" });
    await game.frames(READ);
    await pressKey(game);
    assert.ok(game.ui.text().includes("Cliff Chest"), game.ui.text().slice(0, 600));
    await game.frames(30);
    assert.equal(game.watched.flags, 0, `the window open: nothing read every frame (${JSON.stringify(game.watched)})`);
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    assert.ok(!game.ui.text().includes("Cliff Chest"), "the chest's flag set, it leaves what is feasible");
    game.setFlag(CLIFF_CHEST, 0, { kind: "bool" });
    await game.frames(READ);
    assert.ok(game.ui.text().includes("Cliff Chest"), "and comes back with it cleared");
    // (a place's done key, which no flag tells: the Piece of Heart behind the waterfall)
    assert.ok(game.ui.text().includes("Waterfall"), game.ui.text().slice(0, 600));
    game.checkPlace(FALL, { map: VALLEY });
    await game.frames(READ);
    assert.ok(!game.ui.text().includes("Waterfall"), "its place checked, it leaves what is feasible");
  },

  "a save loaded shows the loaded save's values, not the last one's": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    await pressKey(game);
    assert.ok(game.ui.text().includes("Cliff Chest"), game.ui.text().slice(0, 300));
    game.setState({ mode: "loading" });
    await game.frames(1);   // (the load seen, game.mapLoaded comes as it ends)
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    game.enterMap(VALLEY);
    await game.frames(READ);
    assert.ok(!game.ui.text().includes("Cliff Chest"), "the loaded save's chest, opened: " + game.ui.text().slice(0, 300));
  },

  "a flag that changes on the frame after the window's first read shows at its next read": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    // (the window's first read comes as it opens: a change on the next frame waits for the read after it)
    await game.frames(1);
    game.input.holdKey("F2");
    await game.frames(1);
    game.input.releaseKey("F2");
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    await drawn(game);
    assert.ok(game.ui.window(TITLE)?.open, "the window is open");
    assert.ok(!game.ui.text().includes("Cliff Chest"), "the chest's flag set a frame after the first read leaves what is feasible");
  },

  // (HUD roots are drawn under the windows and the window's card is 90% opaque: the panel showed through it)
  "the corner panel always shown goes while the window is open, and comes back once it closes": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 2);
    await catalogueRead(game);
    await game.frames(1);
    const corner = (): boolean => game.ui.tree().some((r) => r.surface === "hud");
    assert.ok(corner(), "the corner panel shown in play");
    await pressKey(game);
    assert.ok(game.ui.window(TITLE)?.open, "the window is open");
    assert.ok(!corner(), "no corner panel under the window");
    await game.frames(120);
    assert.ok(!corner(), "nor after the panel's next ticks");
    await pressKey(game);
    assert.ok(!game.ui.window(TITLE)?.open, "the window is closed");
    await game.frames(90);
    assert.ok(corner(), "the panel back once the window is closed");
  },

  // (an exit is drawn from the root's last picture for its time: it showed through the window's 90% card)
  "the corner panel goes at once as the window opens over it, no exit drawn under the window": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 2);
    await catalogueRead(game);
    await game.frames(1);
    const [hud] = game.ui.tree().filter((r) => r.surface === "hud" && !r.closed);
    const box = { ...hud.node, mod: hud.mod };
    assert.equal(game.ui.look(box).leaving, false, "the panel shown");
    game.input.holdKey("F2");
    await game.frames(1);
    game.input.releaseKey("F2");
    await game.frames(1);
    assert.ok(game.ui.window(TITLE)?.open, "the window is open");
    assert.throws(() => game.ui.look(box), undefined, "the panel gone, nothing of it drawn");
  },

  // (valley()'s: the panel on entering an area, for CORNER_SECONDS)
  "the panel shown on entering an area follows a chest opened while it shows, and goes once its time is over": async (game, assert) => {
    valley(game);
    game.setSetting("progress_marks", false);
    await catalogueRead(game);
    const feasible = (): number => Number(/(\d+) feasible/.exec(game.ui.text())?.[1] ?? -1);
    const was = feasible();
    assert.ok(was > 0, game.ui.text().slice(0, 600));
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(120);
    assert.equal(feasible(), was - 1, "the panel shown, its count a second later");
    // (8 s from when it showed, not from the change: drawn again in place, its seconds left as they were)
    await game.frames(8 * 60 - 120 + 40);
    assert.equal(feasible(), -1, "the panel gone: " + game.ui.text().slice(0, 300));
  },

  "the panel set to Off while it shows goes at once, the labels off too": async (game, assert) => {
    valley(game);
    game.setSetting("progress_marks", false);
    await catalogueRead(game);
    const huds = (): number => game.ui.tree().filter((r) => r.surface === "hud" && !r.closed).length;
    assert.ok(huds() > 0, "the panel on entering the area");
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    assert.equal(huds(), 0, "gone at the next tick, not when its seconds run out");
  },

  "an area's name the game gives in another language shows without a change of the save's values": async (game, assert) => {
    valley(game, { EUfr: { "LocationMsg/Location.msbt": { GerudoValley: "Vallée des Gerudo du jeu" } } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    await pressKey(game);
    assert.ok(game.ui.text().includes("Gerudo Valley"), game.ui.text().slice(0, 300));
    // (the window opened again in French: drawn once the game's names in French are read, which come after the opening)
    game.menu.setLang("fr");
    await pressKey(game);
    await pressKey(game);
    await game.frames(60);
    assert.ok(game.ui.text().includes("Vallée des Gerudo du jeu"), game.ui.text().slice(0, 400));
  },

  "a save loaded from the title in the area the last one showed shows the panel on entering it": async (game, assert) => {
    valley(game);
    game.setSetting("progress_marks", false);
    await catalogueRead(game);
    await game.frames(9 * 60);
    assert.ok(!game.ui.text().includes("feasible"), "the panel's seconds over");
    game.toTitle();
    await game.frames(120);
    game.enterMap(VALLEY);
    await untilText(game, "feasible");
  },

  // (a call refused at once, as read.placements with the content queue full refuses one: LimitError; here an
  //  ArgumentError, a map's name it does not take)
  "a map's placements refused at once are asked again, and the log says so once they keep failing": async (game, assert) => {
    game.setSetting("progress_marks", true);
    game.enterMap("test-field").setPlayer({ position: { x: 0, y: 0, z: 0 } });
    await game.frames(45 * 60);
    const told = game.logs.filter((l) => l.text.includes("the placements of test-field cannot be read"));
    assert.equal(told.length, 1, game.logs.map((l) => l.text).slice(-5).join(" | "));
  },

  "a map's placements refused at once (the content queue full) are read once it has room": async (_game, assert) => {
    const c = cat([{ placements: ["00000000000000ff"] }]);
    let clock = 0, asked = 0;
    const said: string[] = [];
    const reads = new PlacementReads((map) => {
      // (the queue full at the first call: LimitError at once; room at the next)
      if (++asked === 1)
        throw new LimitError("64 reads wait already");
      return Promise.resolve([{ id: "00000000000000ff", position: [1, 2, 3] as [number, number, number] }]);
    }, () => clock, (map) => said.push(map));
    assert.equal(reads.of(c, "Field").size, 0, "refused at once");
    await Promise.resolve();
    assert.equal(reads.of(c, "Field").size, 0, "not asked again before its wait");
    assert.equal(asked, 1);
    clock = PlacementReads.RETRY_MS;
    reads.of(c, "Field");
    await Promise.resolve();
    assert.equal(asked, 2, "asked again a second later");
    assert.deepEqual(reads.of(c, "Field").get("00000000000000ff"), [1, 2, 3], "read, once the queue had room");
    assert.deepEqual(said, [], "nothing said: one refusal is the queue full for a moment");
  },

  "a map's placements, once read, are told, so the window draws Link's area again": async (_game, assert) => {
    const c = cat([{ placements: ["00000000000000ff"] }]);
    let told = 0;
    const reads = new PlacementReads(
      () => Promise.resolve([{ id: "00000000000000ff", position: [1, 2, 3] as [number, number, number] }]),
      () => 0, () => {}, () => told++);
    reads.of(c, "Field");
    assert.equal(told, 0, "not before the read ends");
    await Promise.resolve();
    assert.equal(told, 1, "told once read: with no line's state changed since, nothing else would draw the window again");
    reads.of(c, "Field");
    await Promise.resolve();
    assert.equal(told, 1, "a map read is not read again");
  },

  "the line chosen stays chosen when a line above it is done and leaves the list": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    await pressKey(game);
    game.ui.activate("Left");
    await drawn(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    // (the text under the area's list: the line shown in full, then the controller's help)
    const under = (): string => {
      const all = game.ui.text(), inList = game.ui.text(lines());
      return all.slice(all.indexOf(inList) + inList.length).trim();
    };
    const CLIFF = "Piece of Heart: Cliff Chest";
    for (let k = 1; k < 60 && !under().startsWith(CLIFF); k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    assert.ok(under().startsWith(CLIFF), under().slice(0, 200));
    // (the Piece of Heart behind the waterfall, the line above it, checked: it leaves what is left, the rows move up)
    game.checkPlace(FALL, { map: VALLEY });
    await game.frames(READ);
    await drawn(game);
    assert.ok(!game.ui.text(lines()).includes("Waterfall"), "done, it left the list");
    assert.ok(under().startsWith(CLIFF), "still the line chosen: " + under().slice(0, 200));
  },

  "the line shown in full is the List's, when a filter leaves fewer lines than the place chosen": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    await pressKey(game);
    game.ui.activate("All");
    await drawn(game);
    // (the area's last line chosen: one not feasible yet)
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    for (let k = 1, was = 0; k < 300; k++) {
      try {
        game.ui.change(lines(), k);
      } catch {
        break;
      }
      await game.frames(3);
      const now = lines().props?.selected as number;
      if (now <= was)
        break;
      was = now;
    }
    await drawn(game);
    const chosen = lines().props?.selected as number;
    assert.ok(chosen > 3, `the list's last line chosen: ${chosen}`);
    game.ui.activate("Feasible");
    await drawn(game);
    const list = game.ui.find({ focusKey: "lines" });
    const texts = game.ui.findAll({ kind: "Text" }, { within: list }).map((n) => n.text ?? "");
    // (the List's chosen row now its last, a feasible line: its glyph, its name, its cell)
    const name = texts[texts.length - 2];
    const all = game.ui.text(), inList = game.ui.text(list);
    const after = all.slice(all.indexOf(inList) + inList.length);
    assert.ok(after.includes(name), `the line under the list is ${name}: ${after.slice(0, 300)}`);
  },

  // (a callback past 5 ms ends its every() for good: in play, the panel and the marks stopped for the session)
  "in play, the corner panel always shown and the marks on, a second's work stays far under a callback's 5 ms": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 2);
    game.setSetting("progress_marks", true);
    await game.frames(240);
    const from = game.scriptTime.frames.length;
    await game.frames(900);
    // (the frames that did something: each second's tick and its marks; the middle one, a busy PC's slow frame left out)
    const ticks = (game.scriptTime.frames as number[]).slice(from).filter((ms) => ms > 0.05).sort((a, b) => a - b);
    const ms = ticks[ticks.length >> 1] ?? 0;
    const cpuScale = game.cpuScale;
    log.info(`progress cost: a tick ${ms.toFixed(2)} ms (median; ceiling 1 ms) x${cpuScale.toFixed(2)} (cpuScale)`);
    // (a debug build's script engine is several times slower than the release's: the ceiling is the release's cost, so
    // it holds only in an optimised build; the number is logged either way)
    if (game.optimized)
      assert.ok(ms < 1 * cpuScale, `a tick ${ms.toFixed(2)} ms (ceiling ${cpuScale.toFixed(2)} ms)`);
  },
} satisfies Tests;
