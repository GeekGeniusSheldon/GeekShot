// The Progress window's tests, run with `Longshot.exe mod test game/mods/progress` over the fake game (also run by
// `cargo test -p modtool`): its rules alone (view.ts), on made-up lines and the catalogue's own texts, and the window
// and its companions as the player sees them, the lines' states from longshot/progress over the fake game's flags and
// placements.

import type { FakeGame, Tests, UiTreeNode } from "longshot/testing";
import log from "longshot/log";
import { LimitError } from "longshot";
import { catalogue, lists, text } from "longshot/progress";
import { registry } from "longshot/mods";
import { DOORS, PlacementReads, Texts, WINDOW_LEAST, areaMaps, areaOf, catalogueOf, cell, cornerLines, doorKey,
  bestMap, drawnWith, firstView, fitted, floorAt, floorOf, groups, headingOn, kindCount, kindOf, mapAreaOf, mapIconOf, mapPoints,
  marks, nearestArea, nearestFirst, onFrame, KeptReads, placeId, placeIn, placesOf, poesCaught, poeSpots, pointMarked, pointsIn, spotOf, spread, WOODS, woodsFit, woodsHidden, woodsLabelBox, withoutPlace, zones }
  from "../src/view.ts";
import type { Line, Show, State } from "../src/view.ts";
import s_de from "../strings/de.json" with { type: "json" };
import s_es from "../strings/es.json" with { type: "json" };
import s_es_419 from "../strings/es-419.json" with { type: "json" };
import s_fr from "../strings/fr.json" with { type: "json" };
import s_it from "../strings/it.json" with { type: "json" };
import s_ja from "../strings/ja.json" with { type: "json" };
import s_ko from "../strings/ko.json" with { type: "json" };
import s_nl from "../strings/nl.json" with { type: "json" };
import s_pl from "../strings/pl.json" with { type: "json" };
import s_pt_BR from "../strings/pt-BR.json" with { type: "json" };
import s_ru from "../strings/ru.json" with { type: "json" };
import s_zh_Hans from "../strings/zh-Hans.json" with { type: "json" };
import s_zh_Hant from "../strings/zh-Hant.json" with { type: "json" };

// (the window has no title of its own: its title bar is the mod's name alone)
const TITLE = "";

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

/** The player presses a shoulder of the controller (or Q, R) in the focused window: its Tabs' tab before or after, as
 *  the engine's navigation gives them (a focused window gets no other button of the controller than the D-pad, A, B) */
async function tab(game: FakeGame, to: "tabPrev" | "tabNext"): Promise<void> {
  game.ui.nav(to);
  await drawn(game);
}

/** The mark on the spot's button of the line chosen pressed */
async function markIt(game: FakeGame): Promise<void> {
  game.ui.activate(game.ui.find({ focusKey: "mark" }));
  await drawn(game);
}

/** The entries of Longshot's registry `markers` (the marks on the spot the game draws in the world) */
const markers = (): unknown[] => registry("markers").list().map((e) => e.entry);

/** The labels in the world, their text each */
const inWorld = (game: FakeGame): string[] => game.ui.tree().filter((r) => r.surface === "world" && !r.closed)
  .map((r) => game.ui.text(r.node));
/** How many texts `text` the window has (the labels in the world named so too left out) */
const inWindow = (game: FakeGame, text: string): number =>
  game.ui.findAll(text).length - inWorld(game).filter((t) => t === text).length;

/** The text of the line chosen's mark on the spot button, on the card itself (the header's has "Remove the marks") */
const cardMark = (game: FakeGame): string => game.ui.text(game.ui.find({ focusKey: "mark" }));

/** How many texts on screen read `label` whole (the hint bar's, beside a card button's of the same word) */
const saying = (game: FakeGame, label: string): number =>
  game.ui.findAll({ kind: "Text" }).filter((n) => n.text === label).length;

/** The save's place, as its caption names it (state().savedPlace: the area its last save was made in). A text flag,
 *  which setFlag's type leaves out */
const savedAt = (game: FakeGame, place: string): FakeGame =>
  game.setFlag("CaptionData.LocationName", place as unknown as number);

/** The text of the HUD roots shown (the corner panel's) */
const hudText = (game: FakeGame): string =>
  game.ui.tree().filter((r) => r.surface === "hud" && !r.closed).map((r) => game.ui.text(r.node)).join(" ");

/** An area chosen in the areas list: its name then over the right column, its counts after it */
async function chooseArea(game: FakeGame, name: string): Promise<void> {
  for (let k = 0; k < 60 && !game.ui.text().includes(`${name} 0 done`); k++) {
    game.ui.change(game.ui.find({ focusKey: "zones" }), k);
    await drawn(game);
  }
}

/** Hyrule Field's chests, the 2nd the lake's grotto's (@HyruleField_Adult:Obj_TBox_A_01_NoBake:2), south of the field's
 *  picture, in the lake's; with the two maps' frames */
const FIELD = "HyruleField_Adult";
const FIELD_CHESTS = [[0, 0, 0], [-215, 98, 640], [10, 0, 10]].map((position, i) => ({ id: (0xe0001 + i).toString(16)
  .padStart(16, "0"), actor: "Obj_TBox_A_01_NoBake", position: position as [number, number, number] }));
const FIELD_FRAMES = {
  [FIELD]: { location: "HyruleField", picture: `${FIELD}_00`, left: -534, right: 488, top: -171, bottom: 565 },
  LakeHylia_Adult: { location: "LakeHylia", picture: "LakeHylia_Adult_00", left: -493, right: 93, top: 279, bottom: 701 },
};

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
/** A bomb bag: what Impa's house's Piece of Heart takes as a child, to be feasible */
const BOMBS = "IsGet.Item_BombBag_Small";

/** The game's map icons the fake game has (made-up greys of their names) */
const MAP_ICONS = ["Treasure_00", "Treasure_01", "CollectHeartPiece_00", "CollectHeartPieceCheck_00", "CollectSkullSign_00",
  "CollectSkullSignCheck_00", "Boss_01", "MagicBean_00", "GreatFairy_00", "GhostShop_00"].map((n) => `MapIcon${n}`);

/** Link in Gerudo Valley, its Cliff Chest closed; `texts`, the game's texts (content.read's); `floors`, its map's (made
 *  up: a dungeon's map has them), the waterfall's Piece of Heart then in room 2 */
function valley(game: FakeGame, texts?: Parameters<FakeGame["contentData"]>[0]["texts"],
  floors?: { name: string; back: string | null; main: string | null; y?: number; places?: string[]; rooms?: number[] }[],
  child = false, drawn?: { left: number; top: number; right: number; bottom: number }): FakeGame {
  game.contentData({ ...(texts ? { texts } : {}), mapIcons: MAP_ICONS, placements: { [VALLEY]: [
    { id: FALL, actor: "Obj_GerudoValley_Heart_Piece", position: [0, 0, 10],
      ...(floors ? { params: { DefaultDungeonRoomIndex: 2 } } : {}) },
    { id: CHEST, actor: "Obj_TBox_A_02", position: [5, 0, 0] },
  ] }, mapFrames: { [VALLEY]: { location: "GerudoValley", picture: `${VALLEY}_00`, left: -20, right: 20, top: -10, bottom: 30,
    ...(floors ? { floors } : {}), ...(drawn ? { drawn } : {}) },
  // (child: the valley's child map too, its own picture)
  ...(child ? { "GerudoValley_Child": { location: "GerudoValley", picture: "GerudoValley_Child_00", left: -20, right: 20,
    top: -10, bottom: 30 } } : {}) } });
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

/** Made-up lines (chapter 0 in area A unless said) with the catalogue's own lists; `bosses`, the ids of the Heart
 *  Containers among them */
function cat(lines: Partial<Line>[], bosses: string[] = []): ReturnType<typeof catalogueOf> {
  return catalogueOf(lines.map((l, i) => ({ id: `chest.a.l${i}`, kind: "chest", area: "A", place: "A", chapter: 0,
    reward: "item", placements: [], ...l })), lists(), (l) => bosses.includes(l.id));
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
    assert.equal(near(-90, 345), "HyruleField", "100 m from the ranch's line, out in the field: the field");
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

  "what is left is every line not done, whatever its chapter": async (_game, assert) => {
    // (the story is in its first chapter: the area's lines all come later in it)
    const c = cat([{ id: "story", place: "Story", area: "Story" }, { id: "later", chapter: 2 }, { id: "now", chapter: 1 },
      { id: "done", chapter: 1 }]);
    const states: State[] = ["locked", "locked", "available", "done"];
    const names = (show: Show): string[] => groups(c, states, "A", show, new Set()).flatMap((g) => g.lines.map((i) => c.lines[i].id));
    assert.deepEqual(names("feasible"), ["now"]);
    assert.deepEqual(names("left"), ["now", "later"], "what is feasible, and what is not yet, from any chapter");
  },

  "on Left, a line its bean must be planted for shows once it is; one with another way shows all along; All lists every line": async (_game, assert) => {
    const BEAN = "bool IsPlantedMagicBean_SmallFarm.@A_Adult:Obj_SmallFarm_A_01 0", SWORD = "bool IsGet.Weapon_Sword_Master 0";
    const lines: Partial<Line>[] = [
      { id: "bean.a.plant", kind: "bean" },
      { id: "only", needs: [[[BEAN], [SWORD]]] },
      { id: "or", needs: [[[BEAN]], [["bool IsGet.Item_Longshot 0"]]] },
      { id: "plain", needs: [[[SWORD]]] },
    ];
    const tests = [BEAN, "", "", ""];
    const c = catalogueOf(cat(lines).lines, lists(), () => false, tests);
    const names = (show: Show, states: State[]): string[] =>
      groups(c, states, "A", show, new Set()).flatMap((g) => g.lines.map((i) => c.lines[i].id));
    assert.deepEqual(names("left", ["locked", "locked", "locked", "locked"]).sort(), ["bean.a.plant", "or", "plain"]);
    assert.deepEqual(names("left", ["done", "locked", "locked", "locked"]).sort(), ["only", "or", "plain"]);
    // (All keeps its word, every line, as the launcher's All: the wait is Left's)
    assert.deepEqual(names("all", ["locked", "locked", "locked", "locked"]).sort(), ["bean.a.plant", "only", "or", "plain"]);
    // (without the tests, nothing is held back)
    assert.equal(catalogueOf(cat(lines).lines, lists()).beans.size, 0);
  },

  "a line's name is short: its icon and its group say its kind": async (_game, assert) => {
    const c = cat([{ id: "heart.gerudo_valley.cliff_chest", kind: "heart" }, { id: "heart.inside_the_deku_tree.gohma", kind: "heart" },
      { id: "quest.kakariko_village.skulltula_house_10_tokens", kind: "quest" }, { id: "poe.a.x", kind: "poe" },
      { id: "quest.a.y", kind: "quest" }], ["heart.inside_the_deku_tree.gohma"]);
    const own = { "poe.a.x": "Big Poe 1", "quest.a.y": "The Race" };
    assert.deepEqual(c.lines.map((l) => texts("en", own).name(l)).slice(0, 3), ["Cliff Chest", "Gohma", "10 tokens"],
      "short in the list: the icon and the group say the kind");
  },

  "a line's icon is the game's map icon of its kind or its name, a Heart Container a boss's in a group after the chests": async (_game, assert) => {
    const c = cat([{ id: "heart.a.boss", kind: "heart" }, { id: "heart.a.piece", kind: "heart" }, { id: "chest.a.box" },
      { id: "quest.a.skulltula_house_10_tokens", kind: "quest" }, { id: "trade.a.happy_mask_shop_pay_for_the_bunny_hood", kind: "trade" },
      { id: "minigame.a.kakariko_shooting_gallery", kind: "minigame" }, { id: "minigame.a.horseback_archery_quiver", kind: "minigame" },
      { id: "trade.a.trade_1_of_12_pocket_egg", kind: "trade" }, { id: "story.a.x", kind: "story" }, { id: "heart.b.boss", kind: "heart", area: "B" }],
    ["heart.a.boss", "heart.b.boss", "chest.a.box"]);
    const of = (id: string): unknown => mapIconOf(c, c.lines.find((l) => l.id === id)!);
    assert.deepEqual(of("chest.a.box"), { icon: "MapIconTreasure_00", taken: "MapIconTreasure_01" }, "a chest is never a boss");
    assert.deepEqual(of("heart.a.piece"), { icon: "MapIconCollectHeartPiece_00", taken: "MapIconCollectHeartPieceCheck_00" });
    assert.deepEqual(of("heart.a.boss"), { icon: "MapIconBoss_01", taken: null }, "no taken variant: the mod's check");
    assert.deepEqual(of("quest.a.skulltula_house_10_tokens"), { icon: "MapIconSign_00", taken: null });
    assert.deepEqual(of("trade.a.happy_mask_shop_pay_for_the_bunny_hood"), { icon: "MapIconShopMask_00", taken: null });
    assert.deepEqual(of("minigame.a.kakariko_shooting_gallery"), { icon: "MapIconMiniGameTarget_00", taken: null });
    assert.deepEqual(of("minigame.a.horseback_archery_quiver"), { icon: "MapIconMiniGameArchery_00", taken: null });
    assert.equal(of("trade.a.trade_1_of_12_pocket_egg"), null, "none: its kind's built-in icon");
    assert.equal(of("story.a.x"), null);
    assert.deepEqual([kindOf(c, c.lines[0]), kindOf(c, c.lines[1])], ["boss", "heart"]);
    const states: State[] = c.lines.map(() => "available");
    assert.deepEqual(groups(c, states, "A", "all", new Set()).map((g) => g.kind),
      ["story", "quest", "minigame", "trade", "chest", "boss", "heart"], "the bosses after the chests, their ids still heart.*");
    assert.deepEqual(kindCount(c, states, "heart"), { done: 0, total: 3 }, "the header's hearts: containers too");
  },

  // (a line marked has its gold label: left out of the plain ones once the nearest 24 were taken, it left its place
  //  empty, and the 25th nearest with no label)
  "the plain labels leave the lines with a gold one out before taking the nearest": async (_game, assert) => {
    const c = cat(Array.from({ length: 25 }, (_, i) => ({ placements: [(i + 1).toString(16).padStart(16, "0")] })));
    const st: State[] = c.lines.map(() => "available");
    const at = new Map(c.lines.map((l, i) => [l.placements[0], [i, 0, 0] as [number, number, number]]));
    const got = marks(c, st, at, [0, 0, 0], 24, Infinity, (i) => i === 0).map((m) => m.line);
    assert.equal(got.length, 24, "24 labels still");
    assert.ok(!got.includes(0) && got.includes(24), "the nearest, marked, left out; the 25th in: " + got.join());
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
    // a Big Poe's point is for the Progress map alone: no label in the world
    const poe = cat([{ kind: "poe", placements: ["0000000000000010"] }, { placements: ["0000000000000011"] }]);
    assert.deepEqual(marks(poe, ["available", "available"], at, [0, 0, 0], 5).map((m) => m.line), [1], "no Big Poe label");
  },

  "the map tab's points lie at their places on the picture, fitted whole, Link turned the way the camera looks": async (_game, assert) => {
    const c = cat([{ placements: ["0000000000000001"] }, { placements: ["0000000000000002", "0000000000000003"] },
      { placements: ["0000000000000004"] }, {}]);
    // (a frame whose Z grows up the picture, as a map lying the other way over the world would have it)
    const f = { left: -100, right: 100, top: 50, bottom: -50 };
    // (one map's places, by id)
    const inMap = (at: Record<string, [number, number, number]>): Map<string, { at: [number, number, number]; map: string }[]> =>
      new Map(Object.entries(at).map(([id, p]) => [id, [{ at: p, map: "M" }]]));
    const at = inMap({ "0000000000000001": [0, 0, 0], "0000000000000003": [50, 9, 25], "0000000000000004": [150, 0, 0] });
    assert.deepEqual(onFrame(f, [-50, 0, 25]), [0.25, 0.25], "a quarter across and down");
    assert.deepEqual(mapPoints(c, [0, 1, 2, 3], (l) => placeIn(l, at, ["M"])?.at, f),
      [{ line: 1, x: 0.75, y: 0.25 }, { line: 0, x: 0.5, y: 0.5 }],
      "the first placement the map has, top first; off the picture or with none, no point");
    const inside = cat([{ id: "heart.market.treasure_chest_game" }]), door = doorKey("Market_MiniGame_ChoiceTreasure_FirstTalk");
    assert.deepEqual(placesOf(inside.lines[0]), [door], "a line done inside a game: its door");
    assert.deepEqual(mapPoints(inside, [0], (l) => placeIn(l, inMap({ [door]: [0, 0, 0] }), ["M"])?.at, f),
      [{ line: 0, x: 0.5, y: 0.5 }], "its point at the door");
  },

  "while a Big Poe is left, the spawns not caught show on the map, each for the next one; every spawn when not known": async (_game, assert) => {
    // (three Big Poes, each catalogue line at a spawn of its own, and a chest)
    const c = cat([...[1, 2, 3].map((n) => ({ id: `poe.hyrule_field.big_poe_${n}`, kind: "poe", placements: [`000000000000000${n}`] })),
      { placements: ["0000000000000009"] }]);
    const f = { left: -100, right: 100, top: 100, bottom: -100 };
    const at = new Map(Object.entries({ "0000000000000001": [-50, 0, 50], "0000000000000002": [0, 0, 50],
      "0000000000000003": [50, 0, 50], "0000000000000009": [0, 0, -50] } as Record<string, [number, number, number]>)
      .map(([id, p]) => [id, [{ at: p, map: "M" }]]));
    const place = (l: Line) => placeIn(l, at, ["M"])?.at;
    // (one sold: the game counts it, the first line done, but the Poe caught may have been any spawn's)
    const one: State[] = ["done", "available", "available", "available"];
    const spots = poeSpots(c, one, [1, 2, 3]);
    assert.deepEqual(spots, { line: 1, of: [0, 1, 2], from: [0, 1, 2] }, "the next Big Poe, at every spawn");
    // (the save's arrays read: the spawns caught left out, their lines still shown at no place of their own)
    const caught = poeSpots(c, one, [1, 2, 3], (i) => i === 2);
    assert.deepEqual(caught, { line: 1, of: [0, 1, 2], from: [0, 1] }, "the third spawn's Big Poe caught: the two others");
    assert.deepEqual(mapPoints(c, [1, 2, 3], place, f, caught).map((p) => p.spot ?? `line ${p.line}`), [0, 1, "line 3"],
      "the caught spawn shows for no line");
    assert.deepEqual(mapPoints(c, [1, 2, 3], place, f, poeSpots(c, one, [1, 2, 3], () => true)), [{ line: 3, x: 0.5, y: 0.75 }],
      "every spawn caught, a Big Poe left to sell: none on the map");
    assert.deepEqual(poesCaught([3, 7, 1, -1], [1, 0, 0, 0], ["Empty", "BigPoe", "Empty", "Empty"]), new Set([3, 7]),
      "sold, or in a bottle: caught; met only (its spot written, no bottle): not");
    assert.deepEqual(poesCaught([5, -1], [0, 0], [null, "Empty"]), new Set(),
      "a bottle the enum does not name: not taken for a Poe");
    assert.equal(poesCaught([1], null, ["Empty"]), null, "an array not read: not known");
    assert.deepEqual(mapPoints(c, [1, 2, 3], place, f, spots),
      [{ line: 1, x: 0.25, y: 0.25, spot: 0 }, { line: 1, x: 0.5, y: 0.25, spot: 1 }, { line: 1, x: 0.75, y: 0.25, spot: 2 },
        { line: 3, x: 0.5, y: 0.75 }],
      "the first line's spawn still shows, and the other lines' own spawns stand for the next one alone");
    assert.deepEqual(mapPoints(c, [0, 1, 2, 3], place, f, poeSpots(c, one, [0, 1, 2, 3])).filter((p) => p.line === 0), [],
      "on All, the line done shows at no spawn");
    assert.equal(poeSpots(c, ["done", "done", "done", "available"], [0, 1, 2, 3]), null, "all sold: the lines their own");
    assert.equal(poeSpots(c, one, [3]), null, "no Big Poe in the list (no bow yet, on Feasible): none");
    // (a Big Poe marked from the List is marked at its own line's spawn, and that spawn's point carries the pin)
    const points = mapPoints(c, [1, 2, 3], place, f, spots);
    const pins = (marks: Record<string, number | undefined>) => points.filter((p) => pointMarked(c, p,
      (id) => (id in marks ? marks[id] : null))).map((p) => p.spot ?? `line ${p.line}`);
    assert.equal(spotOf(c, 2), 2, "the List's mark of the third Big Poe: at its own spawn");
    assert.equal(spotOf(c, 3), undefined, "a chest's: at no spawn");
    assert.deepEqual(pins({ "poe.hyrule_field.big_poe_3": spotOf(c, 2) }), [2], "marked from the List: its spawn pinned");
    assert.deepEqual(pins({ "poe.hyrule_field.big_poe_2": 0 }), [0], "marked from the map at a spawn: that spawn alone");
    assert.deepEqual(pins({ "chest.a.l3": undefined }), ["line 3"], "a line of its own: its point");
    assert.deepEqual(spread([[100, 100], [100, 100], [300, 50]], 40), [[85, 100], [115, 100], [300, 50]],
      "a game and its reward at one door side by side, 30 px apart; a point alone stays");
    const ring = spread([[50, 50], [51, 50], [50, 51]], 40);
    const apart = [0, 1, 2].map((k) => Math.hypot(ring[k][0] - ring[(k + 1) % 3][0], ring[k][1] - ring[(k + 1) % 3][1]));
    assert.ok(apart.every((d) => Math.abs(d - 30) < 1e-9), `three round their middle, each 30 px from the next: ${apart}`);
    assert.deepEqual(pointsIn([[-50, 100], [-25, 100], [500, 500], [200, 150]], 400, 300, 40),
      [[20, 100], [50, 100], [380, 280], [200, 150]],
      "past the box's edge: kept inside it; two at one spot fanned out, the pair moved whole inside it, 30 px apart");
    assert.deepEqual(fitted(1000, 400, 2), { x: 124, y: 12, w: 752, h: 376 }, "contained, its proportions kept, a margin round");
    const d = { left: 0.1, top: 0.1, right: 0.8, bottom: 0.9 };
    assert.deepEqual(drawnWith(d, [{ x: 0.5, y: 0.5 }]), d, "a point inside the drawn part changes nothing");
    const far = drawnWith(d, [{ x: 0.3, y: 0.97 }]);
    assert.ok(far.bottom >= 0.97 + 0.03 - 1e-9 || far.bottom === 1, "a point past the drawn part's bottom is shown");
    assert.equal(far.left, 0.1, "only the side the point is past grows");
    assert.equal(drawnWith(undefined, [{ x: 0.5, y: 0.5 }]).right, 1, "no drawn part: the whole picture");
    const adult = { left: 0, right: 1, top: 0, bottom: 1, drawn: { left: 0.41, top: 0.12, right: 0.87, bottom: 0.93 } };
    const child = { left: 0, right: 1, top: 0, bottom: 1, drawn: { left: 0.12, top: 0.12, right: 0.87, bottom: 0.93 } };
    const pts = (west: boolean) => (): { x: number; y: number }[] => [{ x: 0.6, y: 0.5 }, ...(west ? [{ x: 0.2, y: 0.5 }] : [])];
    assert.equal(bestMap([adult, child], pts(true)), 1, "a point only the other age's map draws: that map");
    assert.equal(bestMap([adult, child], pts(false)), 0, "both draw them all: Link's age's");
    assert.equal(bestMap([adult], pts(true)), 0);
    assert.deepEqual(fitted(400, 1000, 2), { x: 12, y: 406, w: 376, h: 188 });
    assert.deepEqual(fitted(1000, 400, 1, { left: 0.25, top: 0.25, right: 0.75, bottom: 0.75 }), { x: 124, y: -176, w: 752, h: 752 },
      "a small map's drawn middle fills the box, the picture's empty edges past it");
    assert.ok(Math.abs(headingOn(f, 800, 400, 0, 1) + Math.PI / 2) < 1e-9, "+Z is up this picture");
    assert.ok(Math.abs(headingOn({ ...f, top: -50, bottom: 50 }, 800, 400, 0, 1) - Math.PI / 2) < 1e-9, "and down this one");
    assert.deepEqual(["LakeHylia", "LonLonRanch", "Graveyard"].map(mapAreaOf), ["HyruleField", "HyruleField", "Graveyard"]);
  },

  "the Lost Woods' map shows their way through, their names in every language": async (_game, assert) => {
    const frame = { left: -200, right: 200, top: -200, bottom: 200 }, v = WOODS.view;
    for (const [w, h] of [[800, 400], [300, 900]]) {
      const r = woodsFit(frame, w, h);
      const at = (x: number, z: number): [number, number] => {
        const [u, t] = onFrame(frame, [x, 0, z]);
        return [r.x + u * r.w, r.y + t * r.h];
      };
      const [l, top] = at(v.left, v.top), [right, bottom] = at(v.right, v.bottom);
      assert.ok(l >= -1e-9 && top >= -1e-9 && right <= w + 1e-9 && bottom <= h + 1e-9, `${w}x${h}: the view inside the box`);
      assert.ok(Math.abs(right - l - w) < 1e-9 || Math.abs(bottom - top - h) < 1e-9, `${w}x${h}: and filling it one way`);
      assert.ok(Math.abs((right - l) / (bottom - top) - (v.right - v.left) / (v.bottom - v.top)) < 1e-9, "its proportions kept");
      assert.ok(Math.abs(l + right - w) < 1e-9 && Math.abs(top + bottom - h) < 1e-9, "in the middle");
    }
    // (each name's box, not only its point, inside the map's box: a tall narrow pane too)
    for (const [w, h] of [[800, 400], [450, 650], [300, 900], [200, 200]]) {
      const r = woodsFit(frame, w, h);
      for (const [x, z, , , side, gap] of WOODS.labels) {
        const [u, t] = onFrame(frame, [x, 0, z]);
        const b = woodsLabelBox(side, r.x + u * r.w, r.y + t * r.h, gap, { width: w, height: h });
        assert.ok(b.left >= -1e-9 && b.left + b.width <= w + 1e-9 && b.top >= -1e-9 && b.top + 26 <= h + 1e-9,
          `${w}x${h}: the name at ${x},${z} inside the box (${JSON.stringify(b)})`);
      }
    }
    // (Zora's River's, at the right edge of a 450 x 650 pane: its room is what is left there, 36 px or the left side's)
    const zr = WOODS.labels.find((l) => l[6] === "ZoraRiver")!, rz = woodsFit(frame, 450, 650);
    const [zu, zt] = onFrame(frame, [zr[0], 0, zr[1]]);
    const zb = woodsLabelBox(zr[4], rz.x + zu * rz.w, rz.y + zt * rz.h, zr[5], { width: 450, height: 650 });
    assert.ok(zb.width >= 100, "it keeps room to be read");
    const inside = ([x, z]: readonly [number, number]): boolean => x >= v.left && x <= v.right && z >= v.top && z <= v.bottom;
    for (const at of [...WOODS.clearings, ...WOODS.way, ...WOODS.back, WOODS.theater.stage, ...WOODS.labels.map(
      (l): [number, number] => [l[0], l[1]])])
      assert.ok(inside(at), `${at} is in the view`);
    const words = [...WOODS.labels.filter((l) => l[2] !== "{place}").map((l) => l[2]), "An exit that leads back to {place}"];
    const all: Record<string, Record<string, string>> = { de: s_de, es: s_es, "es-419": s_es_419, fr: s_fr, it: s_it,
      ja: s_ja, ko: s_ko, nl: s_nl, pl: s_pl, "pt-BR": s_pt_BR, ru: s_ru, "zh-Hans": s_zh_Hans, "zh-Hant": s_zh_Hant };
    for (const [lang, strings] of Object.entries(all)) {
      for (const k of words)
        assert.ok(strings[k] && (!k.includes("{place}") || strings[k].includes("{place}")), `${lang}: "${k}"`);
    }
    // (Goron City's way hidden until bombs or the hammer, Zora's River's until a scale that dives deeper)
    const hidden = (items: string[]): string => [...woodsHidden((f) => items.includes(f))].sort().join(",");
    assert.equal(hidden([]), "GoronCity,ZoraRiver", "nothing: both hidden");
    assert.equal(hidden(["IsGet.Item_BombBag_Small"]), "ZoraRiver", "bombs: Goron City's shown");
    assert.equal(hidden(["IsGet.Item_Hammer", "IsGet.Item_Scale_Silver"]), "", "the hammer and the silver scale: both shown");
    assert.equal(hidden(["IsGet.Item_Scale_Gold"]), "GoronCity", "the golden scale: Zora's River's shown");
    assert.ok(WOODS.labels.some((l) => l[6] === "GoronCity") && WOODS.labels.some((l) => l[6] === "ZoraRiver"),
      "each hidden way has its label, hidden with it");
  },

  // (each point clamped into the box, then fanned round their middle: two of four fell back on one spot at the corner)
  "points at one corner of the map fan out inside it, each apart from the others": async (_game, assert) => {
    const size = 40, w = 400, h = 300;
    for (const corner of [[-5, -5], [410, -8], [395, 290], [-30, 320]] as const) {
      const at = pointsIn([0, 1, 2, 3, 4].map((k): [number, number] => [corner[0] + k, corner[1] - k]), w, h, size);
      for (const [x, y] of at)
        assert.ok(x >= size / 2 && x <= w - size / 2 && y >= size / 2 && y <= h - size / 2,
          `${corner}: each half its size inside the box: ${JSON.stringify(at)}`);
      const near = Math.min(...at.flatMap((p, i) => at.slice(i + 1).map((q) => Math.hypot(p[0] - q[0], p[1] - q[1]))));
      assert.ok(near > 30 - 1e-9, `${corner}: each 30 px from the next at least: ${JSON.stringify(at)}`);
    }
  },

  // (a door's anchor in both ages' maps, the windmill's chest in the adult's and its _Alternative: the child's first
  //  took the mark to a map Link was not in, where the game does not draw it)
  "a line's place is the one of the map Link is in, else of his age's, an _Alternative's too": async (_game, assert) => {
    assert.deepEqual(areaMaps("Town", true), ["Town_Adult", "Town_Adult_Alternative", "Town", "Town_Child",
      "Town_Child_Alternative"], "his age's first, the area's own name's, then the other age's");
    assert.deepEqual(areaMaps("Town", false, "Town_Adult_Alternative").slice(0, 3),
      ["Town_Adult_Alternative", "Town_Child", "Town_Child_Alternative"], "the map he is in before all");
    assert.equal(areaMaps("Town", false, "Elsewhere_Child")[0], "Town_Child", "one of another area's: his age's");
    const c = cat([{ placements: ["0000000000000001", "0000000000000002"] }, { id: "heart.market.treasure_chest_game" }]);
    const door = doorKey("Market_MiniGame_ChoiceTreasure_FirstTalk");
    const places = new Map([["0000000000000001", [{ at: [1, 0, 1], map: "Town_Adult" }]],
      ["0000000000000002", [{ at: [2, 0, 2], map: "Town_Adult_Alternative" }]],
      [door, [{ at: [3, 0, 3], map: "Town_Child" }, { at: [4, 0, 4], map: "Town_Adult" }]]]);
    const where = (line: number, here: string | null): unknown => placeIn(c.lines[line], places, areaMaps("Town", true, here));
    assert.deepEqual(where(0, "Town_Adult_Alternative"), { at: [2, 0, 2], map: "Town_Adult_Alternative" });
    assert.deepEqual(where(0, null), { at: [1, 0, 1], map: "Town_Adult" }, "elsewhere: his age's");
    assert.deepEqual(where(1, null), { at: [4, 0, 4], map: "Town_Adult" }, "a door: his age's, not the child's read first");
    assert.equal(placeIn(c.lines[0], new Map(), areaMaps("Town", true)), undefined, "none read");
  },

  // (a dungeon's floor showed none of its places: which floor each was on was not read)
  "a place's floor is the one whose map shows it, else its room's one floor; Link's, the one his height is on": async (_game, assert) => {
    // (made-up floors top to bottom: 2F from 20, 1F from 0, B1 from -15; room 4 on 1F and 2F)
    const floors = [{ y: 20, places: ["000000000000000a"], rooms: [4, 5] }, { y: 0, places: ["000000000000000b"], rooms: [1, 4] },
      { y: -15, places: [], rooms: [2] }];
    assert.equal(floorOf(floors, ["0000000000000009", "000000000000000b"], 5), 1, "shown on 1F's map: 1F, not its room's 2F");
    assert.equal(floorOf(floors, ["0000000000000009"], 2), 2, "shown on no floor's map: its room's one floor");
    assert.equal(floorOf(floors, ["0000000000000009"], 4), -1, "its room on two floors: not known");
    assert.equal(floorOf(floors, ["0000000000000009"], undefined), -1, "no room: not known");
    assert.equal(floorOf(floors, ["0000000000000009"], 7), -1, "a room on no floor: not known");
    assert.deepEqual([25, 20, 19.9, 0, -15, -15.1].map((y) => floorAt(floors, y)), [0, 0, 1, 1, 2, -1],
      "Link: the highest floor starting at or under him");
    assert.equal(floorAt([{ y: null, places: [], rooms: [] }], 5), -1, "no height known");
  },

  // (a dungeon the game has floor pictures of and no whole one opened on its whole view: points over nothing)
  "a map opens on its whole picture, else on Link's floor, else on its first floor pictured": async (_game, assert) => {
    const lv = (back: string | null, main: string | null) => ({ back, main });
    const floors = [lv(null, null), lv("D_1F_back", "D_1F"), lv(null, "D_B1")];
    assert.equal(firstView("D_00", floors, 2), 0, "the whole dungeon's picture: the whole");
    assert.equal(firstView(null, [], -1), 0, "an area: its picture");
    assert.equal(firstView(null, floors, 2), 3, "no whole picture: Link's floor (B1)");
    assert.equal(firstView(null, floors, -1), 2, "nor Link in it: the first floor pictured (1F)");
  },

  // (under its area's name, "Lost Woods, bridge" said the area again)
  "a line's name under its area's leaves the area's name out": async (_game, assert) => {
    const woods = ["Lost Woods", "Lost Woods"];
    assert.equal(withoutPlace("Lost Woods, bridge", woods), "Bridge");
    assert.equal(withoutPlace("Lost Woods, Sacred Forest Meadow stage", woods), "Sacred Forest Meadow stage");
    assert.equal(withoutPlace("Bois Perdus : pont", ["", "Bois Perdus"]), "Pont", "the catalogue's name, a space before the colon");
    assert.equal(withoutPlace("Lost Woods", woods), "Lost Woods", "nothing after it: as it is");
    assert.equal(withoutPlace("Lost Woodsman's gift", woods), "Lost Woodsman's gift", "no separator after it: as it is");
    assert.equal(withoutPlace("Waterfall", woods), "Waterfall", "another name: as it is");
  },

  "a map's placement is kept by its line's id, a facility's door by the name its map icon's anchor gives": async (_game, assert) => {
    const door = "Market_MiniGame_ChoiceTreasure_FirstTalk", wanted = new Set(["0000000000000001"]);
    assert.deepEqual([
      { id: "0000000000000009", actor: "MapIconFacilityAnchor", params: { MapIconFacilityIsOpen: door } },
      { id: "000000000000000a", actor: "MapIconFacilityAnchor", params: { MapIconAnchorType: 3 } },
      { id: "0000000000000001", actor: "Obj_TBox_A_02" },
      { id: "0000000000000002", actor: "Obj_TBox_A_02" },
    ].map((p) => placeId(p, wanted)), [doorKey(door), null, "0000000000000001", null],
    "an anchor with no name and a placement no line has: none");
    const ids = new Set((await catalogue()).map((l) => l.id));
    assert.deepEqual(Object.keys(DOORS).filter((id) => !ids.has(id)), [], "every line read at a door is in the catalogue");
    // (the Skull Kid's gift has its own anchor, by his stump: not at the door of the Skull Kids' ocarina game)
    assert.equal(DOORS["heart.lost_wood.skull_kids_gift"], undefined, "the Skull Kid's gift at no door");
  },

  // (X, Y, L and R were read from pad.state, which a focused window's held input leaves without the controller's
  //  buttons: they worked through the control bridge alone. The shoulders reach the window's Tabs)
  "the shoulders show the map: the area's picture whole, its lines at their places, Link; the D-pad moves the line chosen, its button marks it on the spot until it is done": async (game, assert) => {
    valley(game);
    game.setPlayer({ position: { x: 0, y: 0, z: 25 } });
    game.camera.set({ position: { x: 0, y: 3, z: 30 }, target: { x: 0, y: 1, z: 25 } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    await drawn(game);
    assert.equal(game.ui.image(`map:${VALLEY}_00`).state, "ready", "the area's picture");
    const [picture] = game.ui.findAll({ kind: "Image" }), p = game.ui.layout(picture);
    assert.ok(Math.abs(p.width - p.height) < 1, `its proportions kept (the frame's square): ${JSON.stringify(p)}`);
    const centre = (n: UiTreeNode): [number, number] => {
      const b = game.ui.layout(n);
      return [b.x + b.width / 2, b.y + b.height / 2];
    };
    const near = (got: [number, number], u: number, v: number, what: string): void =>
      assert.ok(Math.abs(got[0] - (p.x + u * p.width)) < 1.5 && Math.abs(got[1] - (p.y + v * p.height)) < 1.5,
        `${what} at ${u}, ${v} of the picture: ${JSON.stringify({ got, p })}`);
    const chest = game.ui.find({ kind: "Pressable", label: "Cliff Chest" });
    const fall = game.ui.find({ kind: "Pressable", label: "Waterfall" });
    near(centre(chest), 0.625, 0.25, "the Cliff Chest");
    near(centre(fall), 0.5, 0.5, "the waterfall");
    // (Link's arrow, the camera looking down -Z: up the picture)
    const link = game.ui.findAll({ kind: "Canvas" }).find((n) => game.ui.canvas(n).some((d) => d.op === "path"))!;
    assert.ok(link, "Link's arrow");
    const box = game.ui.layout(link);
    near([box.x + 32, box.y + 16], 0.5, 0.875, "Link (his arrow 32, 16 into its canvas)");
    const tip = (game.ui.canvas(link).find((d) => d.op === "path")!.points as unknown[]).flat() as number[];
    assert.ok(Math.abs(tip[0] - 32) < 0.01 && Math.abs(tip[1] - 3) < 0.01, `pointing up: ${JSON.stringify(tip)}`);
    // (the D-pad moves from point to point, the line shown in full and named on the map with it)
    game.ui.click(fall);
    await drawn(game);
    assert.equal(inWindow(game, "Waterfall"), 2, "named by its point and in full below");
    game.ui.nav("up");
    await drawn(game);
    assert.equal(game.ui.focused().control, chest.id, "Up: the point above");
    assert.equal(inWindow(game, "Cliff Chest"), 2, game.ui.text().slice(0, 900));
    // (its button: a mark in Longshot's markers, which the game draws in the world, until the chest is opened)
    await markIt(game);
    assert.deepEqual(markers(), [{ x: 5, y: 0, z: 0, map: VALLEY, color: "#e9b949" }], "its ring, no label: Progress labels it");
    assert.deepEqual(game.markers, [{ x: 5, y: 0, z: 0, map: VALLEY, label: null }], "drawn by the game's marker reader");
    assert.equal(cardMark(game), "Remove the mark", "the card says it is marked");
    const point = game.ui.find({ kind: "Pressable", label: "Cliff Chest" });
    assert.equal(point.children?.length, 2, "its point marked too (its icon, the mark's dot)");
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    assert.deepEqual(markers(), [], "done: its mark goes");
    // (the map kept between openings; the shoulder back to the list)
    await pressKey(game);
    await pressKey(game);
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 1, "the map again");
    await tab(game, "tabPrev");
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 0, "the list");
    assert.ok(game.ui.text().includes("Waterfall"), game.ui.text().slice(0, 600));
    // (a shoulder gives the lines the focus; walking the areas list keeps it there, whatever the areas show, on either tab)
    const focusOn = (key: string): boolean => game.ui.focused().control === game.ui.find({ focusKey: key }).id;
    const toAreas = async (): Promise<void> => {
      for (let i = 0; i < 6 && !focusOn("zones"); i++) {
        game.ui.nav("left");
        await drawn(game);
      }
      assert.ok(focusOn("zones"), "Left: the areas");
    };
    assert.ok(focusOn("lines"), "the shoulder: the lines");
    for (const [which, steps] of [["list", ["down", "down", "down", "up", "up", "up"]], ["map", ["down", "up"]]] as const) {
      if (which === "map") {
        await tab(game, "tabNext");
        assert.ok(!focusOn("zones"), "the shoulder: the map's point");
      }
      await toAreas();
      for (const step of steps) {
        game.ui.nav(step);
        await drawn(game);
        assert.ok(focusOn("zones"), `${which}: ${step}, the focus kept on the areas`);
      }
    }
  },

  "the controller starts on the lines, Left goes to the area shown, Right and A back to the lines": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    const focusOn = (key: string): boolean => game.ui.focused().control === game.ui.query({ focusKey: key })?.id;
    const zones = (): UiTreeNode => game.ui.find({ focusKey: "zones" });
    assert.ok(focusOn("lines"), "it opens on the lines");
    const at = zones().props?.selected as number;
    for (const back of ["right", "confirm"] as const) {
      game.ui.nav("left");
      await drawn(game);
      assert.ok(focusOn("zones"), "Left: the areas");
      assert.equal(zones().props?.selected, at, "on the area shown");
      game.ui.nav("down");
      await drawn(game);
      assert.ok(focusOn("zones"), "Down: the next area, the focus still on them");
      assert.equal(zones().props?.selected, at + 1);
      game.ui.nav("up");
      await drawn(game);
      game.ui.nav(back);
      await drawn(game);
      assert.ok(focusOn("lines"), `${back}: the lines`);
    }
    // (the name and the tabs on one line, the tabs at its right)
    const tabs = game.ui.layout(game.ui.find({ kind: "Tabs" })), name = game.ui.layout(game.ui.findAll("Gerudo Valley").at(-1)!);
    assert.ok(name.y >= tabs.y && name.y + name.height <= tabs.y + 52, `on the tabs' strip: ${JSON.stringify({ tabs, name })}`);
  },

  "with no line to focus, the areas take the focus, on opening, on either tab and as the last line goes": async (game, assert) => {
    valley(game);
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    const focusOn = (key: string): boolean => game.ui.focused().control === game.ui.query({ focusKey: key })?.id;
    const choose = async (name: string, has: boolean): Promise<void> => {
      for (let k = 0; k < 60; k++) {
        if (game.ui.text().includes(`${name} `) && (game.ui.query({ focusKey: "lines" }) !== null) === has)
          return;
        game.ui.change(game.ui.find({ focusKey: "zones" }), k);
        await drawn(game);
      }
      assert.fail(`no area with${has ? "" : "out"} lines`);
    };
    // (an area with none feasible: A stays on the areas; opened again there, the same)
    await choose("", false);
    game.ui.nav("left");
    await drawn(game);
    assert.ok(focusOn("zones"), "on the areas");
    game.ui.nav("confirm");
    await drawn(game);
    assert.ok(focusOn("zones"), "A with nothing to go to: still the areas");
    for (const to of ["tabNext", "tabPrev"] as const) {
      await tab(game, to);
      assert.ok(focusOn("zones"), `${to}: the areas, not the header`);
    }
    // (every line shown: A goes to them; then only the feasible ones, none: from the lines to the areas)
    game.ui.activate("All");
    await drawn(game);
    assert.ok(game.ui.query({ focusKey: "lines" }), "its lines, with All");
    await tab(game, "tabNext");
    await tab(game, "tabPrev");
    assert.ok(focusOn("lines"), "the lines have the focus");
    game.ui.activate("Feasible");
    await drawn(game);
    assert.equal(game.ui.query({ focusKey: "lines" }), null);
    assert.ok(focusOn("zones"), "the lines gone: the areas, not the header");
    // (every reward left out, kept between openings: nothing in any area, and the window opens on the areas)
    game.ui.activate("Rewards filter");
    await drawn(game);
    const row = game.ui.findAll({ kind: "Pressable" }).filter((n) => n.props?.label !== undefined);
    const from = row.findIndex((n) => n.props?.label === "Rewards filter");
    for (const n of row.slice(from + 1)) {
      const at = game.ui.query({ kind: "Pressable", label: n.props!.label as string });
      if (at && n.props!.label !== "Remove the marks" && !game.ui.query({ focusKey: "lines" })?.children?.some((k) => k.id === n.id))
        game.ui.activate(at);
      await game.frames(3);
    }
    await drawn(game);
    await pressKey(game);
    await pressKey(game);
    assert.equal(game.ui.query({ focusKey: "lines" }), null, "nothing to show");
    assert.ok(focusOn("zones"), "opened with nothing to focus: the areas");
  },

  // (the arrow's Canvas, drawn after the points, took the pointer over its whole box: a Canvas is hit with no onPointer)
  "a point under Link's arrow is chosen by a click": async (game, assert) => {
    valley(game);
    // (Link on the Cliff Chest)
    game.setPlayer({ position: { x: 5, y: 0, z: 0 } });
    game.camera.set({ position: { x: 5, y: 3, z: 5 }, target: { x: 5, y: 1, z: 0 } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    await drawn(game);
    const point = (name: string): UiTreeNode => game.ui.find({ kind: "Pressable", label: name });
    const arrow = game.ui.layout(game.ui.findAll({ kind: "Canvas" }).find((n) => game.ui.canvas(n).some((d) => d.op === "path"))!);
    const chest = game.ui.layout(point("Cliff Chest"));
    assert.ok(arrow.x < chest.x + chest.width / 2 && chest.x + chest.width / 2 < arrow.x + arrow.width
      && arrow.y < chest.y + chest.height / 2 && chest.y + chest.height / 2 < arrow.y + arrow.height,
    `the arrow over the chest's point: ${JSON.stringify({ arrow, chest })}`);
    game.ui.click(point("Waterfall"));
    await drawn(game);
    assert.equal(inWindow(game, "Waterfall"), 2, "the waterfall chosen: named by its point and in full below");
    game.ui.click(point("Cliff Chest"));
    await drawn(game);
    assert.equal(inWindow(game, "Cliff Chest"), 2, "the chest under the arrow chosen: " + game.ui.text().slice(0, 600));
  },

  "a dungeon's map shows the whole dungeon, or a floor whole over the whole dungeon faint, the views at its left": async (game, assert) => {
    const D = "InsideTheDekuTree";
    const floor = (name: string, main: boolean): { name: string; back: string; main: string | null } =>
      ({ name, back: `${D}_${name}_Back`, main: main ? `${D}_${name}_State00_Main` : null });
    game.contentData({ mapIcons: MAP_ICONS, mapFrames: { [D]: { location: D, picture: `${D}_All`, left: 0, right: 30, top: 0,
      bottom: 20, floors: [floor("2F", true), floor("1F", true), floor("B1", false)] } } });
    game.enterMap(D);
    await game.frames(2);
    await pressKey(game);
    await untilText(game, "feasible");
    await tab(game, "tabNext");
    await untilText(game, "Floors");
    await drawn(game);
    const lit = (): string[] => ["all", "2F", "1F", "B1"].filter((f) => game.ui.find({ focusKey: `floor:${f}` }).props?.selected === true);
    const show = async (f: string): Promise<void> => {
      game.ui.click(game.ui.find({ focusKey: `floor:${f}` }));
      await drawn(game);
    };
    assert.deepEqual(lit(), ["all"], "it opens on the whole dungeon");
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 1, "its picture alone");
    assert.ok(Math.abs(game.ui.look(game.ui.find({ kind: "Image" })).opacity - 1) < 0.01, "as it is");
    await show("1F");
    assert.deepEqual(lit(), ["1F"]);
    const images = game.ui.findAll({ kind: "Image" });
    assert.equal(images.length, 3, "the whole dungeon, then the floor's ground and rooms: " + game.ui.text().slice(0, 900));
    assert.ok(Math.abs(game.ui.look(images[0]).opacity - 0.22) < 0.01, "the other floors faint");
    for (const src of [`${D}_All`, `${D}_1F_Back`, `${D}_1F_State00_Main`])
      assert.equal(game.ui.image(`map:${src}`).state, "ready", src);
    const [a, b] = images.map((n) => game.ui.layout(n));
    assert.deepEqual([a.x, a.y, a.width, a.height], [b.x, b.y, b.width, b.height], "over the same edges");
    assert.ok(Math.abs(a.width / a.height - 1.5) < 0.01, "whole, its proportions kept");
    await show("B1");
    assert.deepEqual(lit(), ["B1"]);
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 2, "B1 has no rooms' picture");
    game.ui.activate(game.ui.find({ focusKey: "floor:2F" }));
    await drawn(game);
    assert.deepEqual(lit(), ["2F"], "A on one too");
    assert.ok(game.ui.text().includes("No line shown here has a place on this map."), game.ui.text().slice(0, 600));
  },

  // (which floor a place was on was not read: a floor showed none of its places, nor Link)
  "a dungeon's floor shows its own places, and Link when he is on it; the whole dungeon all of them": async (game, assert) => {
    // (the chest shown on 1F's map; the waterfall's room 2 on B1 alone; Link at 1F's height)
    valley(game, undefined, [{ name: "1F", back: `${VALLEY}_1F_Back`, main: null, y: 0, places: [CHEST], rooms: [1] },
      { name: "B1", back: `${VALLEY}_B1_Back`, main: null, y: -20, places: [], rooms: [2] }]);
    game.setPlayer({ position: { x: 0, y: 0, z: 25 } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    await drawn(game);
    const points = (): string[] => game.ui.findAll({ kind: "Pressable" }).map((n) => String(n.props?.label ?? ""))
      .filter((l) => l === "Cliff Chest" || l === "Waterfall").sort();
    const arrow = (): boolean => game.ui.findAll({ kind: "Canvas" }).some((n) => game.ui.canvas(n).some((d) => d.op === "path"
      || d.op === "circle"));
    const show = async (f: string): Promise<void> => {
      game.ui.click(game.ui.find({ focusKey: `floor:${f}` }));
      await drawn(game);
    };
    assert.deepEqual(points(), ["Cliff Chest", "Waterfall"], "the whole dungeon: all its places");
    assert.ok(arrow(), "and Link");
    await show("1F");
    assert.deepEqual(points(), ["Cliff Chest"], "1F: the place its map shows");
    assert.ok(arrow(), "and Link, at its height");
    await show("B1");
    assert.deepEqual(points(), ["Waterfall"], "B1: the place in its room");
    assert.ok(!arrow(), "not Link, on 1F");
    assert.ok(game.ui.text().includes("Mark on the spot"), "the line chosen still in full below, its mark at hand");
    await markIt(game);
    assert.equal(markers().length, 1, "marked from the floor's view too");
  },

  // (the List showed the line chosen in full with no mark: only the map tab read the area's places)
  "the line chosen is marked on the spot from the List too, by a click, the D-pad and A on its button, or A on its row": async (game, assert) => {
    const F = "FireTemple", NAME = "Red Rupee Chest on the Three-Chest Ledge, away from the Pillar";
    const chests = Array.from({ length: 11 }, (_, i) => ({ id: (0xf0001 + i).toString(16).padStart(16, "0"),
      actor: "Obj_TBox_A_01", position: [i, 0, i] as [number, number, number] }));
    game.contentData({ mapIcons: MAP_ICONS, placements: { [F]: chests },
      mapFrames: { [F]: { location: F, picture: `${F}_All`, left: -1, right: 11, top: -1, bottom: 11 } } });
    game.setSetting("progress_corner", 1);
    game.enterMap(F, { age: "adult" });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await pressKey(game);
    await untilText(game, "not yet");
    game.ui.activate("All");
    await drawn(game);
    // (the chest's row chosen in the List: the line shown in full under it)
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    const under = (): string => {
      const all = game.ui.text(), inList = game.ui.text(lines());
      return all.slice(all.indexOf(inList) + inList.length).trim();
    };
    for (let k = 1; k < 80 && !under().startsWith(NAME); k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    await untilText(game, "Mark on the spot");
    const boxes = (): number => game.ui.findAll({ kind: "Box" }, { within: lines() }).length;
    const before = boxes();
    await markIt(game);
    assert.deepEqual(game.markers, [{ x: 10, y: 0, z: 10, map: F, label: null }],
      "marked from the List, at the place the map shows");
    assert.equal(boxes(), before + 1, "its row has the map's dot of a mark");
    assert.equal(cardMark(game), "Remove the mark", "its button now takes it away");
    // (the controller: from the row, the D-pad to its button, A)
    const focusOn = (key: string): boolean => game.ui.focused().control === game.ui.query({ focusKey: key })?.id;
    await tab(game, "tabNext");
    await tab(game, "tabPrev");
    assert.ok(focusOn("lines"), "the shoulders: the lines");
    for (const [dir, key] of [["right", "mark"], ["up", "lines"], ["right", "mark"]] as const) {
      game.ui.nav(dir);
      await drawn(game);
      assert.ok(focusOn(key), `${dir}: the ${key === "mark" ? "row's button" : "row"}`);
    }
    game.ui.nav("confirm");
    await drawn(game);
    assert.deepEqual(markers(), [], "A on its button takes it away");
    game.ui.nav("confirm");
    await drawn(game);
    assert.equal(markers().length, 1, "and sets it again");
    // (A on the row itself, the line chosen: its button's press, one input fewer)
    game.ui.nav("up");
    await drawn(game);
    assert.ok(focusOn("lines"), "up: the row");
    game.ui.nav("confirm");
    await drawn(game);
    assert.deepEqual(markers(), [], "A on the row takes it away");
    assert.ok(under().startsWith(NAME), "the same line still chosen");
    game.ui.nav("confirm");
    await drawn(game);
    assert.equal(markers().length, 1, "and sets it again");
    // (A right after the D-pad's move, no frame between: the line reached toggled at once)
    game.ui.nav("up");
    game.ui.nav("down");
    game.ui.nav("confirm");
    await drawn(game);
    assert.ok(under().startsWith(NAME), "back on the chest's line");
    assert.deepEqual(markers(), [], "A right after the move takes its mark away");
    game.ui.nav("confirm");
    await drawn(game);
    assert.equal(markers().length, 1, "and sets it again");
    // (a click on another row, the list drawn again before its button is let go: the row chosen as the button goes
    //  down, and only chosen as it is let go. The fake aims at a node's middle as laid out, the list's scroll aside:
    //  the row checked is the one the List chose, a line, not the chest's)
    const chosenRow = (): unknown => lines().props?.selected;
    const onLine = (): boolean => saying(game, "Mark") === 1 || saying(game, "Pin") === 2
      || saying(game, "Remove the mark") === 2;   // (A's hint beside its card's button: a line chosen, not a heading)
    const chestRow = chosenRow();
    const held = game.ui.findAll({ kind: "Text" }, { within: lines() }).find((n) => n.text && n.text !== NAME
      && n.text.length > 20 && !n.text.startsWith("Later"));
    assert.ok(held, "another row");
    game.ui.down(held!);
    await drawn(game);
    const heldRow = chosenRow();
    assert.ok(typeof heldRow === "number" && heldRow !== chestRow, `another row chosen: ${heldRow} (the chest's ${chestRow})`);
    assert.ok(!under().startsWith(NAME) && onLine(), `a line chosen and drawn, the button held: ${under().slice(0, 60)}`);
    game.ui.up();
    await drawn(game);
    assert.equal(chosenRow(), heldRow, "the same row chosen once let go");
    assert.notEqual(cardMark(game), "Remove the mark", "the click's release marks nor pins its row");
    assert.deepEqual(game.markers.map((m) => [m.x, m.z]), [[10, 10]], "the mark stays the chest's");
    game.ui.change(lines(), 1);
    await drawn(game);
    assert.equal(saying(game, "Pin"), 2, "on a line, its card's button and A's hint");
    // (a click on another row only chooses it, as on the map: the mark stays the chest's)
    const other = game.ui.findAll({ kind: "Text" }, { within: lines() }).find((n) => n.text && n.text !== NAME
      && n.text.length > 20 && !n.text.startsWith("Later"));
    assert.ok(other, "another row");
    game.ui.click(other!);
    await drawn(game);
    assert.ok(!under().startsWith(NAME), `another row chosen: ${under().slice(0, 60)}`);
    assert.deepEqual(game.markers.map((m) => [m.x, m.z]), [[10, 10]], "the mark stays the chest's");
  },

  // (a mark stayed in the registry from the title screen into another save, where its line's state is that save's)
  // (the catalogue's longest name, 69 bytes with its kind's word: the registry took it, the marker reader refused it
  //  whole, and no mark showed in the world while the atlas said it was set. The mark has no label now: Progress
  //  draws its name)
  "a line marked with the catalogue's longest name is taken by the game's marker reader": async (game, assert) => {
    const F = "FireTemple", NAME = "Red Rupee Chest on the Three-Chest Ledge, away from the Pillar";
    // (its chest the 11th of its kind on the map, by id: @FireTemple:Obj_TBox_A_01:11)
    const chests = Array.from({ length: 11 }, (_, i) => ({ id: (0xf0001 + i).toString(16).padStart(16, "0"),
      actor: "Obj_TBox_A_01", position: [i, 0, i] as [number, number, number] }));
    game.contentData({ mapIcons: MAP_ICONS, placements: { [F]: chests },
      mapFrames: { [F]: { location: F, picture: `${F}_All`, left: -1, right: 11, top: -1, bottom: 11 } } });
    game.setSetting("progress_corner", 1);
    game.enterMap(F, { age: "adult" });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await pressKey(game);
    await untilText(game, "not yet");
    // (every line: the chest is of a chapter to come)
    game.ui.activate("All");
    await drawn(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    game.ui.click(game.ui.find({ kind: "Pressable", label: NAME }));
    await drawn(game);
    await markIt(game);
    assert.deepEqual(game.markers, [{ x: 10, y: 0, z: 10, map: F, label: null }], "the game's marker reader takes the mark");
  },

  // (the plain labels took the nearest 24, then left the marked ones out: a line marked among them left a place empty,
  //  and the 25th nearest with no label)
  "a line marked among the nearest gives its place among the plain labels to the next one": async (game, assert) => {
    // (two temples' lines placed in the Shadow Temple's map around Link, made feasible: 33 to label, 24 of them)
    const TEMPLES: Record<string, Record<string, number>> = {
      ShadowTemple: { Obj_TBox_A_01: 5, Obj_TBox_GlassTruth_A_01: 3, Enemy_Skulltula_Gold: 5, Obj_TBox_A_01_NoBake: 2,
        Obj_TBox_A_02_NoBake: 3 },
      ForestTemple: { Obj_TBox_A_01: 4, Enemy_Skulltula_Gold: 5, Obj_TBox_A_01_NoBake: 4, Obj_TBox_A_02_NoBake: 2 } };
    let n = 0;
    const of = (map: string) => Object.entries(TEMPLES[map]).flatMap(([actor, k]) => Array.from({ length: k }, () => ({
      id: (0xd0000 + ++n).toString(16).padStart(16, "0"), actor, position: [n % 7, 0, n / 7] as [number, number, number] })));
    const shadow = of("ShadowTemple"), forest = of("ForestTemple");
    game.contentData({ mapIcons: MAP_ICONS, placements: { ShadowTemple: [...shadow, ...forest], ForestTemple: forest } });
    for (const f of ["ForestTemple_DefeatMeg", "IsGet.Armor_Adult_HeavyBoot", "IsGet.Armor_Adult_HoverBoot", "IsGet.Armor_GlassTruth",
      "IsGet.Item_BombBag_Small", "IsGet.Item_DinFire", "IsGet.Item_Hookshot", "IsGet.Item_Longshot",
      "IsGet.Item_Melody_ScarecrowSong", "IsGet.Item_Melody_ShadowNocturne", "IsGet.Item_Melody_ZeldaLullaby",
      "IsGet.Weapon_Range_Bow", "IsGet.Weapon_Sword_Master"])
      game.setFlag(f, 1, { kind: "bool" });
    game.setSetting("progress_corner", 1);
    game.setSetting("progress_marks", true);
    game.enterMap("ShadowTemple", { age: "adult" }).setPlayer({ position: { x: 0, y: 0, z: 0 } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(READ);
    const plain = inWorld(game);
    assert.equal(plain.length, 24, "24 plain labels");
    // (a Shadow Temple's line marked from the List: near Link, among the 24)
    await pressKey(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    for (let k = 1; k < 40 && game.ui.query({ focusKey: "mark" }) === null; k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    await markIt(game);
    await pressKey(game);
    await game.frames(READ);
    // (the gold label: its name, then what it needs; the line's plain one gone, the next nearest's come)
    const now = inWorld(game), gold = now.filter((t) => !plain.includes(t) && plain.some((p) => t.startsWith(`${p} `)));
    assert.equal(gold.length, 1, "one gold label: " + JSON.stringify(now));
    const marked = plain.filter((p) => gold[0].startsWith(`${p} `)).sort((a, b) => b.length - a.length)[0];
    assert.ok(!now.includes(marked), `"${marked}" has no plain label`);
    assert.equal(now.length, 25, "24 plain labels still, and the gold one: " + JSON.stringify(now));
  },

  // (the labels said the kind before the name beside its icon, and a mark was the game's ring and text, in a look
  //  of its own: now one chip each, the short name by its icon, a mark's gold with what it needs, the labels on or off)
  "the labels in the world give the short name by its icon, and a line marked has a gold one, the labels off too": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(READ);
    assert.ok(inWorld(game).some((t) => t === "Cliff Chest"), "its short name: " + JSON.stringify(inWorld(game)));
    assert.ok(!inWorld(game).some((t) => t.includes(":")), "no kind's word before it");
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    game.ui.click(game.ui.find({ kind: "Pressable", label: "Cliff Chest" }));
    await drawn(game);
    await markIt(game);
    await pressKey(game);
    game.setSetting("progress_marks", false);
    await game.frames(READ);
    const cliff = (): string[] => inWorld(game).filter((t) => t.startsWith("Cliff Chest"));
    assert.deepEqual(cliff(), ["Cliff Chest A Cucco"], "the mark's label, the labels off, with what it needs: "
      + JSON.stringify(inWorld(game)));
    game.setSetting("progress_marks", true);
    await game.frames(READ);
    assert.deepEqual(cliff(), ["Cliff Chest A Cucco"], "once, the labels on: its gold one");
    // (the menu's language changed, the labels and the panel off: the catalogue read again in it, for the mark's label)
    game.setSetting("progress_marks", false);
    game.menu.setLang("fr");
    await game.frames(10 * 60);
    assert.deepEqual(inWorld(game), ["Le coffre de la falaise Une cocotte"], "the mark's label again, in the menu's language");
  },

  "a save loaded takes the marks on the spot away": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    await drawn(game);
    await markIt(game);
    assert.equal(markers().length, 1, "marked");
    await pressKey(game);
    game.toTitle();
    await game.frames(5);
    assert.deepEqual(markers(), [], "the title screen: no mark of the save left");
    valley(game);
    await game.frames(5);
    await pressKey(game);
    await untilText(game, "Mark on the spot");
    await drawn(game);
    await markIt(game);
    assert.equal(markers().length, 1, "marked in the next save");
    await pressKey(game);
    game.loadSlot(1);
    await game.frames(5);
    assert.deepEqual(markers(), [], "another save loaded: none");
  },

  // (the lake's and the ranch's lines are in Hyrule Field's map, but the game's map screen has a picture of each: the
  //  field's was shown, and the lake's lines past its frame were left out)
  "Lake Hylia's map is the lake's own picture, its lines at their places in Hyrule Field's map": async (game, assert) => {
    game.contentData({ mapIcons: MAP_ICONS, placements: { [FIELD]: FIELD_CHESTS }, mapFrames: FIELD_FRAMES });
    game.setSetting("progress_corner", 1);
    game.enterMap(FIELD, { age: "adult" });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await pressKey(game);
    await untilText(game, "Lake Hylia");
    game.ui.activate("All");
    await drawn(game);
    await chooseArea(game, "Lake Hylia");
    await tab(game, "tabNext");
    await drawn(game);
    // (past the field's picture: a point on the lake's only)
    assert.ok(game.ui.query({ kind: "Pressable", label: "Grotto" }), `the grotto's chest on the map: ${game.ui.text().slice(-200)}`);
  },

  // (the save's PoeBigInfoData: a slot's spot, its bottle, whether it was sold; a spot is its placement's PoeBig_FenceID,
  //  not its rank, so the spots here run the other way)
  "Hyrule Field's map leaves out the spawns whose Big Poe is bottled or sold; every spawn when the save's arrays are not read": async (game, assert) => {
    const poes = Array.from({ length: 10 }, (_, i) => ({ id: (0xb0001 + i).toString(16).padStart(16, "0"), actor: "Enemy_Poe_Big",
      position: [-400 + i * 80, 0, 100] as [number, number, number], params: { PoeBig_FenceID: 10 - i } }));
    game.contentData({ mapIcons: MAP_ICONS, placements: { [FIELD]: [...FIELD_CHESTS, ...poes] }, mapFrames: FIELD_FRAMES });
    const bottles = ["A", "B", "C", "D"].map((b) => `PlayerStatus.AssignableItem.BottleInfo.Bottle${b}.BottleItem`);
    const bottleA = bottles[0];
    game.setGameDataList({ enums: Object.fromEntries(bottles.map((b) => [b, ["Empty", "BigPoe"]])),
      enumArrays: { "PoeBigInfoData.BottleType": ["Empty", "BigPoe"] } });
    game.setSetting("progress_corner", 1);
    game.enterMap(FIELD, { age: "adult" });
    // (the game always has the bottles' flags: the map follows them from the start; an enum's value by its name, which
    //  setFlag's type leaves out)
    const bottle = (name: string, value: string): FakeGame => game.setFlag(name, value as unknown as number, { kind: "enum" });
    for (const b of bottles)
      bottle(b, "Empty");
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await pressKey(game);
    await untilText(game, "Hyrule Field");
    game.ui.activate("All");
    await drawn(game);
    await chooseArea(game, "Hyrule Field");
    await tab(game, "tabNext");
    await drawn(game);
    // (each spawn shown, by its placement's rank: its point's focus key ends with the index of the line whose placement it
    //  is, big_poe_<rank>)
    const lines = await catalogue();
    const spawns = (): number[] => game.ui.findAll({ kind: "Pressable", label: "Big Poe 1" })
      .map((n) => lines[Number(String(n.props?.focusKey).split(":").pop())]?.id ?? "")
      .map((id) => Number(id.replace("poe.hyrule_field.big_poe_", ""))).sort((a, b) => a - b);
    assert.deepEqual(spawns(), [1, 2, 3, 4, 5, 6, 7, 8, 9, 10], "no array read: every spawn, for the first Big Poe");
    // (spot 3 sold, 7 in a bottle, 1 met and still about, the rest not met yet)
    game.setFlag("PoeBigInfoData.FenceId", [3, 7, 1, -1, -1, -1, -1, -1, -1, -1], { kind: "intarray" })
      .setFlag("PoeBigInfoData.IsCompleted", [true, false, false, false, false, false, false, false, false, false], { kind: "boolarray" })
      .setFlag("PoeBigInfoData.BottleType", ["Empty", "BigPoe", ...Array(8).fill("Empty")], { kind: "enumarray" });
    bottle(bottleA, "BigPoe");
    await game.frames(3);
    await drawn(game);
    assert.deepEqual(spawns(), [1, 2, 3, 5, 6, 7, 9, 10],
      "the placements whose PoeBig_FenceID is 3 or 7 gone (ranks 8 and 4, not 3 and 7), the one met but not caught (spot 1, rank 10) still shown");
  },

  // (every area's: one in Gerudo Valley, taken away from Lake Hylia's map)
  "the header's button takes every mark on the spot away at once": async (game, assert) => {
    game.contentData({ mapIcons: MAP_ICONS, placements: { [VALLEY]: [
      { id: FALL, actor: "Obj_GerudoValley_Heart_Piece", position: [0, 0, 10] },
      { id: CHEST, actor: "Obj_TBox_A_02", position: [5, 0, 0] },
    ], [FIELD]: FIELD_CHESTS }, mapFrames: { [VALLEY]: { location: "GerudoValley", picture: `${VALLEY}_00`, left: -20,
      right: 20, top: -10, bottom: 30 }, ...FIELD_FRAMES } });
    game.setSetting("progress_corner", 1);
    game.setSetting("progress_marks", true);
    game.enterMap(VALLEY, { age: "adult" });
    game.setFlag(CLIFF_CHEST, 0, { kind: "bool" });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(90);
    await pressKey(game);
    assert.ok(!game.ui.text().includes("Remove the marks"), "no mark: no button");
    game.ui.activate("All");
    await drawn(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    game.ui.click(game.ui.find({ kind: "Pressable", label: "Cliff Chest" }));
    await drawn(game);
    await markIt(game);
    assert.ok(game.ui.text().includes("Remove the marks (1)"), "the header counts it");
    // (the areas list hears a change on the List)
    await tab(game, "tabPrev");
    await chooseArea(game, "Lake Hylia");
    await tab(game, "tabNext");
    await untilText(game, "Grotto");
    game.ui.click(game.ui.find({ kind: "Pressable", label: "Grotto" }));
    await drawn(game);
    await markIt(game);
    assert.equal(markers().length, 2, "a line marked in each area");
    assert.ok(game.ui.text().includes("Remove the marks (2)"), "the header counts both");
    const marksAt = game.ui.layout(game.ui.find({ kind: "Pressable", label: "Remove the marks (2)" }));
    const tabsAt = game.ui.layout(game.ui.find({ kind: "Tabs" })), showAt = game.ui.layout(game.ui.find({ kind: "Pressable", label: "Feasible" }));
    assert.ok(marksAt.y > showAt.y + showAt.height && marksAt.y < tabsAt.y + 60, "on the List and Map tabs' row, not the header's");
    game.ui.activate("Remove the marks (2)");
    await drawn(game);
    assert.deepEqual(markers(), [], "both areas' marks taken away");
    assert.ok(!game.ui.text().includes("Remove the marks"), "the button goes with them");
    assert.ok(game.ui.focused().control !== game.ui.query({ kind: "Pressable", label: "Feasible" })?.id,
      "the focus in the map or the lines, not on the header's first button");
    assert.equal(cardMark(game), "Mark on the spot", "the line chosen can be marked again");
  },

  // (a door's anchor is in both ages' maps: the child's, read first, took the adult's mark to the child's map)
  "a door's mark is the one in the map Link is in, of his age or its _Alternative": async (game, assert) => {
    const DOOR = "MiniGame_DiggingHole_MinigameIconOn", AREA = "Graveyard", ID = "heart.graveyard.dampes_grave_visit";
    const anchor = (x: number): { id: string; actor: string; position: [number, number, number]; params: object } =>
      ({ id: `00000000000d000${x}`, actor: "MapIconFacilityAnchor", position: [x, 0, x], params: { MapIconFacilityIsOpen: DOOR } });
    game.contentData({ mapIcons: MAP_ICONS, placements: { [`${AREA}_Child`]: [anchor(1)], [`${AREA}_Adult`]: [anchor(2)],
      [`${AREA}_Adult_Alternative`]: [anchor(3)] }, mapFrames: { [`${AREA}_Adult`]: { location: AREA, picture: `${AREA}_00`,
      left: -10, right: 10, top: -10, bottom: 10 } } });
    game.setFlag("GraveYard_DiggingHoleTour_Drop_HeartPiece", 0, { kind: "bool" });
    const name = text(ID, { language: "en" }) ?? ID;
    for (const [map, x] of [[`${AREA}_Adult`, 2], [`${AREA}_Adult_Alternative`, 3]] as const) {
      game.enterMap(map, { age: "adult" });
      await game.frames(5);
      await pressKey(game);
      await untilText(game, "feasible");
      game.ui.activate("All");
      await drawn(game);
      // (the map, kept between openings once shown)
      if (game.ui.find({ kind: "Tabs" }).props?.selected !== 1)
        await tab(game, "tabNext");
      await untilText(game, name);
      game.ui.click(game.ui.find({ kind: "Pressable", label: name }));
      await drawn(game);
      await markIt(game);
      const got = markers() as { x: number; map: string }[];
      assert.deepEqual(got.map((m) => [m.map, m.x]), [[map, x]], `${map}: its own anchor's`);
      await markIt(game);
      await pressKey(game);
    }
  },

  "F2 opens the window, which asks for a save on the title screen": async (game, assert) => {
    game.toTitle();
    await pressKey(game);
    await untilText(game, "No save loaded");
    assert.ok(game.ui.window(TITLE)?.open, "the window is open");
    assert.ok(game.ui.text().includes("Load a save to see"), game.ui.text());
    await pressKey(game);
    assert.ok(!game.ui.window(TITLE)?.open, "its key again closes it");
  },

  "at the Large Menu size the window fills the screen, its text a fifth larger; Small and Medium keep its size": async (game,
    assert) => {
    const menu = game.systemMod("interface");
    game.toTitle();
    const look = () => {
      const w = game.ui.window(TITLE)!;
      return { width: Math.round(w.width), height: Math.round(w.height), text: game.ui.layout("No save loaded").height };
    };
    await pressKey(game);
    await untilText(game, "No save loaded");
    const medium = look();
    assert.deepEqual([medium.width, medium.height], [1920, 1080], `Medium, the whole screen: ${JSON.stringify(medium)}`);
    menu.setSetting("menu_size", 2);
    await game.frames(4);
    const large = look();
    assert.deepEqual([large.width, large.height], [1920, 1080], `Large, the window open: ${JSON.stringify(large)}`);
    assert.ok(Math.abs(large.text / medium.text - 1.2) < 0.04, `a fifth larger: ${JSON.stringify([medium, large])}`);
    menu.setSetting("menu_size", 0);
    await game.frames(4);
    assert.deepEqual(look(), medium, "Small: as at Medium");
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
    // (each line's icon the game's map icon: a Piece of Heart's in colour while feasible, cut to its own box, centred;
    //  the header's hearts and Skulltulas the game's too)
    const [piece, taken] = ["MapIconCollectHeartPiece_00", "MapIconCollectHeartPieceCheck_00"];
    for (const src of [`mapIcon:${piece}`, "mapIcon:MapIconCollectSkullSign_00"])
      assert.equal(game.ui.image(src).state, "ready", src);
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    await drawn(game);
    assert.ok(!game.ui.text().includes("Cliff Chest"), "opened, it leaves what is feasible");
    game.ui.activate("All");
    await drawn(game);
    assert.ok(game.ui.text().includes("Cliff Chest"), "All shows it again, done");
    assert.equal(game.ui.image(`mapIcon:${taken}`).state, "ready", "done: the game's taken variant");
    assert.equal(game.ui.image("mapIcon:MapIconTreasure_00?grey").state, "ready",
      "a chest not yet in reach (the Song of Storms' grotto): in grey");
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
    // (the kit draws a list's scroll bar 12 px wide at its right end: the rows go under it, their text ends before it)
    for (const focusKey of ["zones", "lines"]) {
      const list = game.ui.find({ focusKey }), box = game.ui.layout(list);
      const ends = game.ui.findAll({ kind: "Text" }, { within: list }).map((n) => {
        const r = game.ui.layout(n);
        return r.x + r.width;
      });
      assert.ok(ends.length > 0 && Math.max(...ends) <= box.x + box.width - 12,
        `${focusKey}: text ends at ${Math.max(...ends)}, the scroll bar starts at ${box.x + box.width - 12}`);
      // (the rows' backgrounds too (a line's, an area's, a kind's heading), and the card's shade behind them, a Box
      //  beside the list in its card)
      const nodes = game.ui.nodes();
      const backs = [...game.ui.findAll({ kind: "Box" }, { within: list }),
        ...nodes.filter((n) => n.parent === list.parent && n.kind === "Box" && n.id !== list.id)];
      const rights = backs.map((n) => {
        const r = game.ui.layout(n);
        return r.x + r.width;
      });
      assert.ok(backs.length > 1 && Math.max(...rights) <= box.x + box.width - 12,
        `${focusKey}: a row's or the card's background ends at ${Math.max(...rights)}, the scroll bar starts at ${box.x + box.width - 12}`);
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
  "its controller chord rebound in the menu opens the window at once, the old chord no more": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    await game.frames(1);
    const chord = async (buttons: Record<string, boolean>): Promise<void> => {
      game.input.setPad({ buttons });
      await game.frames(2);
      game.input.setPad({ buttons: {} });
      await game.frames(2);
      await drawn(game);
    };
    // (the Mods tab's Keybinds page: ls+rs, its default, rebound to l+r while the mod runs)
    game.setSetting("progress_open", { key: "F2", pad: "l+r" });
    await game.frames(2);
    await chord({ ls: true, rs: true });
    assert.ok(!game.ui.window(TITLE)?.open, "the old chord opens nothing");
    await chord({ l: true, r: true });
    assert.ok(game.ui.window(TITLE)?.open, "the new chord opens it");
  },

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

  // (it stayed up through a door's load for its seconds, then showed the last area's name in the next one)
  "the panel goes as a map starts loading, and shows no area before the next one's": async (game, assert) => {
    valley(game);
    game.setSetting("progress_marks", false);
    await catalogueRead(game);
    const huds = (): number => game.ui.tree().filter((r) => r.surface === "hud" && !r.closed).length;
    assert.ok(huds() > 0, "the panel on entering the area");
    game.setState({ mode: "loading", loading: true });
    await game.frames(1);
    assert.equal(huds(), 0, "gone as the load starts: " + game.ui.text().slice(0, 200));
    game.enterMap("KakarikoVillage_Child");
    await game.frames(5 * 60);
    assert.ok(huds() > 0, "the next area's, once Link plays there");
    // (a door's or a warp's film plays before its load: the panel goes then too, at its next tick)
    game.setState({ mode: "movie" });
    await game.frames(70);
    assert.equal(huds(), 0, "gone while a film plays");
    game.setState({ mode: "play" });
    game.enterMap("KakarikoVillage_Child");
    for (let f = 0; f < 4 * 60; f += 10) {
      await game.frames(10);
      assert.ok(!game.ui.text().includes("Gerudo Valley"), `${f} frames after the load: not the last area's`);
    }
  },

  "the side panel shows the lines pinned first, from any area, then a page of the area's feasible ones": async (_game, assert) => {
    const c = cat([{}, {}, {}, {}, {}, {}, {}, { area: "B" }, { area: "B" }]);
    const st: State[] = ["available", "available", "available", "available", "available", "available", "locked",
      "available", "done"];
    const ids = (pins: string[], page: number, max = 5) => {
      const got = cornerLines(c, st, "A", pins, max, 3, page);
      return { feasible: got.feasible, lines: got.lines.map((i) => c.lines[i].id.slice(8)), pages: got.pages };
    };
    assert.deepEqual(ids([], 0), { feasible: 6, lines: ["l0", "l1", "l2", "l3", "l4"], pages: 2 });
    assert.deepEqual(ids([], 1), { feasible: 6, lines: ["l5"], pages: 2 }, "the next page");
    assert.deepEqual(ids([], 2), ids([], 0), "the pages wrap round");
    assert.deepEqual(ids(["chest.a.l7", "chest.a.l3", "chest.a.l6"], 0),
      { feasible: 6, lines: ["l7", "l3", "l6", "l0", "l1"], pages: 3 },
      "pinned first in their order, another area's and one not yet included; the rest two a page");
    assert.deepEqual(ids(["chest.a.l8", "nowhere"], 0).lines.slice(0, 1), ["l0"], "a pinned line done, or unknown, left out");
    assert.deepEqual(ids(["chest.a.l7", "chest.a.l3", "chest.a.l6", "chest.a.l0"], 0).lines.slice(0, 3), ["l7", "l3", "l6"],
      "three pinned at most");
  },

  // (the panel shown on entering an area, the area the same: the pin shows it again, once the window closes)
  "a line placed nowhere is pinned from its card, and heads the side panel once the window closes": async (game, assert) => {
    valley(game);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_corner", 1);
    await catalogueRead(game);
    await pressKey(game);
    game.ui.activate("All");
    await drawn(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    for (let k = 1; k < 80 && cardMark(game) !== "Pin"; k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    // (A's hint says what its card's button says)
    assert.equal(saying(game, "Pin"), 2, "the card's button and A's hint: Pin");
    assert.equal(saying(game, "Mark"), 0, "not Mark");
    // (the line shown in full under the list: its name first)
    const all = game.ui.text(), inList = game.ui.text(lines());
    const card = all.slice(all.indexOf(inList) + inList.length).trim();
    await markIt(game);
    assert.equal(cardMark(game), "Remove the mark", "pinned: its button takes it away");
    assert.deepEqual(game.markers, [], "nothing drawn in the world: it has no place");
    await pressKey(game);
    await game.frames(120);
    const first = (game.ui.text().split(/\d+ feasible/)[1] ?? "").trim();
    assert.ok(first.length > 6 && card.startsWith(first.slice(0, 12)),
      `the pinned line first in the panel: "${first.slice(0, 80)}", the card: "${card.slice(0, 80)}"`);
  },

  // (Pin is for a line placed in none of the area's maps: an adult's chest seen as a child is marked in the adult's map,
  //  the other age's maps being the area's too)
  "a line placed only in the other age's maps is marked on the spot there, not pinned": async (game, assert) => {
    valley(game, undefined, undefined, true);
    game.setSetting("progress_marks", false);
    game.enterMap("GerudoValley_Child", { age: "child" });
    await catalogueRead(game);
    await pressKey(game);
    game.ui.activate("All");
    await drawn(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    const under = (): string => {
      const all = game.ui.text(), inList = game.ui.text(lines());
      return all.slice(all.indexOf(inList) + inList.length).trim();
    };
    for (let k = 1; k < 80 && !under().startsWith("Cliff Chest"); k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    await drawn(game);
    assert.ok(under().startsWith("Cliff Chest"), under().slice(0, 80));
    assert.equal(cardMark(game), "Mark on the spot", under().slice(0, 200));
    await markIt(game);
    assert.deepEqual((markers() as { map: string }[]).map((m) => m.map), [VALLEY], "its mark in the adult's map");
  },

  // (on entering an area, the pages turning fast, the panel went at 8 s, as its third page would show: a pin and nine
  //  lines are three pages)
  "the panel shown on entering an area shows each of its pages before it goes": async (game, assert) => {
    valley(game);
    game.setFlag(BOMBS, 1, { kind: "bool" });   // (Kakariko's nine lines: Impa's house's Piece of Heart takes bombs)
    game.setSetting("progress_marks", false);
    game.setSetting("progress_corner", 1);
    game.setSetting("progress_corner_scroll", 2);
    await catalogueRead(game);
    await pressKey(game);
    game.ui.activate("All");
    await drawn(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    for (let k = 1; k < 80 && cardMark(game) !== "Pin"; k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    await markIt(game);
    await pressKey(game);
    game.enterMap("KakarikoVillage_Adult");
    await untilText(game, "9 feasible");
    // (the pin, then four lines a page: three pages, each its 4 s)
    const seen = new Set<string>();
    for (let f = 0; f < 16 * 60 && hudText(game); f += 30) {
      seen.add(hudText(game));
      await game.frames(30);
    }
    assert.equal(seen.size, 3, `three pages shown: ${[...seen].map((p) => p.slice(30, 150)).join(" | ")}`);
  },

  // (its end was fixed as it showed: a line feasible meanwhile made a third page, due as it went at 8 s)
  "the panel shown on entering an area stays for a page more that came while it shows": async (game, assert) => {
    const CUCCOS = "MiniGame_CatchCucco_IsCompleted";
    valley(game);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_corner", 1);
    game.setSetting("progress_corner_scroll", 2);
    game.setFlag(CUCCOS, 1, { kind: "bool" });
    game.setFlag(BOMBS, 1, { kind: "bool" });   // (Kakariko's nine lines: Impa's house's Piece of Heart takes bombs)
    await catalogueRead(game);
    await pressKey(game);
    game.ui.activate("All");
    await drawn(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    for (let k = 1; k < 80 && cardMark(game) !== "Pin"; k++) {
      game.ui.change(lines(), k);
      await game.frames(3);
    }
    await markIt(game);
    await pressKey(game);
    // (the pin and Kakariko's eight lines: two pages; the cucco lady's game feasible again a second in: three)
    game.enterMap("KakarikoVillage_Adult");
    await untilText(game, "8 feasible");
    await game.frames(60);
    game.setFlag(CUCCOS, 0, { kind: "bool" });
    await game.frames(4 * 60);
    const second = hudText(game);
    await game.frames(4 * 60);
    const third = hudText(game);
    assert.ok(third.includes("9 feasible") && third !== second,
      `its third page shown, 9 s in: "${third.slice(0, 150)}", the second: "${second.slice(0, 150)}"`);
  },

  // (the pause menu's page named the save's place inside Hyrule Field once Link's update stopped, a quarter second in)
  "the pause menu's page inside Hyrule Field names the area of Link's last place, the save's place another": async (game, assert) => {
    game.contentData({ mapIcons: MAP_ICONS, placements: { [FIELD]: FIELD_CHESTS }, mapFrames: FIELD_FRAMES });
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    // (by the lake's grotto, the save last made at the ranch)
    game.enterMap(FIELD, { age: "adult" }).setPlayer({ position: { x: -215, y: 98, z: 640 } });
    savedAt(game, "LonLonRanch");
    await game.frames(2);
    game.setSetting("progress_page", 1);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await game.frames(1);
    // (the game paused: his update stops)
    game.setPlayer(null);
    await untilText(game, "within reach");
    await game.frames(2 * 60);
    assert.ok(game.ui.text().includes("Lake Hylia") && !game.ui.text().includes("Lon Lon Ranch"),
      "the lake, his last place's area: " + game.ui.text().slice(0, 300));
  },

  // (a successful read with none of the catalogue's placements: the panel and the pause page waited for ever)
  "inside Hyrule Field, placements read with none of the catalogue's name the field, on the panel and the pause page": async (game, assert) => {
    game.contentData({ mapIcons: MAP_ICONS, placements: { [FIELD]: [{ id: "00000000000dead1", actor: "Obj_Nothing",
      position: [0, 0, 0] }] }, mapFrames: FIELD_FRAMES });
    game.setSetting("progress_corner", 2);
    game.setSetting("progress_marks", false);
    game.enterMap(FIELD, { age: "adult" }).setPlayer({ position: { x: 0, y: 0, z: 0 } });
    savedAt(game, "LakeHylia");
    for (let f = 0; f < 8 * 60 && !hudText(game).includes("feasible"); f += 10)
      await game.frames(10);
    assert.ok(hudText(game).startsWith("Hyrule Field"), "the panel names the field: " + hudText(game).slice(0, 200));
    game.setSetting("progress_page", 1);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await game.frames(3 * 60);
    assert.ok(!game.ui.text().includes("Reading the save") && game.ui.text().includes("Hyrule Field"),
      "the page names it too: " + game.ui.text().slice(0, 300));
  },

  // (the placements read, none of the catalogue's, and Link's place not known: the save's place named the lake)
  "inside Hyrule Field, placements read with none of the catalogue's and no place of Link's: the pause page names the field, not the save's place": async (game, assert) => {
    game.contentData({ mapIcons: MAP_ICONS, placements: { [FIELD]: [{ id: "00000000000dead1", actor: "Obj_Nothing",
      position: [0, 0, 0] }] }, mapFrames: FIELD_FRAMES });
    game.setSetting("progress_corner", 2);
    game.setSetting("progress_marks", false);
    game.enterMap(FIELD, { age: "adult" }).setPlayer(null);
    savedAt(game, "LakeHylia");
    await game.frames(60);
    game.setSetting("progress_page", 1);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await game.frames(3 * 60);
    assert.ok(game.ui.text().includes("Hyrule Field") && !game.ui.text().includes("Lake Hylia"),
      "the pause page names the field: " + game.ui.text().slice(0, 300));
  },

  // (inside Hyrule Field, before the map's placements are read, the save's place named the area Link had left)
  "inside Hyrule Field, the panel waits for the map's placements: the area the save last named never shows": async (game, assert) => {
    valley(game);
    game.setSetting("progress_marks", false);
    await catalogueRead(game);
    game.contentData({ mapIcons: MAP_ICONS, placements: { [FIELD]: FIELD_CHESTS }, mapFrames: FIELD_FRAMES });
    // (out in the field, the save last made at the lake; the field's placements read late: refused at first, as a
    //  big map's read takes the game seconds)
    game.revoke("content.read");
    game.setState({ mode: "loading", loading: true });
    await game.frames(1);
    game.enterMap(FIELD, { age: "adult" }).setPlayer({ position: { x: 0, y: 0, z: 0 } });
    savedAt(game, "LakeHylia");
    for (let f = 0; f < 6 * 60; f += 10) {
      assert.ok(!hudText(game), `${f} frames in, the placements not read: no panel: ${hudText(game).slice(0, 100)}`);
      await game.frames(10);
    }
    game.grant("content.read");
    for (let f = 0; f < 6 * 60 && !hudText(game).includes("feasible"); f += 10)
      await game.frames(10);
    assert.ok(hudText(game).startsWith("Hyrule Field"), "the field, once read: " + hudText(game).slice(0, 200));
  },

  // (the page a row of the menu's, off at first: no tab, the Minus menu the game's own; each layout the same tab)
  "the Progress page is no tab until its row picks a layout, then the Minus menu's after the Map": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    await game.frames(1);
    const menu = game.menu;
    assert.throws(() => menu.openPause({ id: "progress" }), /no visible pause page/, "off: no tab");
    for (const layout of [1, 2, 3, 4]) {
      game.setSetting("progress_page", layout);
      await game.frames(1);
      menu.openPause({ id: "progress" });
      await game.frames(1);
      assert.equal(typeof menu.activePage === "object" && menu.activePage?.id, "progress", `layout ${layout}: the Minus menu's tab`);
      menu.closePause();
    }
    game.setSetting("progress_page", 0);
    await game.frames(1);
    assert.throws(() => menu.openPause({ id: "progress" }), /no visible pause page/, "off again: gone");
  },

  // (the controller's way in with no chord: Minus, then R from the Map to the page)
  "the Minus menu's Progress page, after the Map, lists Link's area and opens the window with X": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    const menu = game.menu;
    assert.deepEqual(menu.pausePages, ["collection", "equipment", "items", "system"], "not a tab of the pause menu");
    game.setSetting("progress_page", 1);
    await game.frames(1);
    menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    await drawn(game);
    assert.ok(/Gerudo Valley[\s\S]*2 within reach now[\s\S]*Waterfall[\s\S]*Link Wakes Up/.test(game.ui.text()),
      "the area, its lines within reach and the story's step: " + game.ui.text().slice(0, 2000));
    assert.deepEqual(menu.pauseFooter, [{ label: "Open the Progress window", button: "x", enabled: true }]);
    menu.pressFooterButton("x");
    await game.frames(1);
    await drawn(game);
    assert.ok(game.ui.window(TITLE)?.open, "X opens the window over the menu");
    // (a chest opened while the page shows: it leaves it at the next read)
    await pressKey(game);
    game.setFlag(CLIFF_CHEST, 1, { kind: "bool" });
    await game.frames(READ);
    assert.ok(!game.ui.text().includes("Cliff Chest"), "opened, it leaves the page: " + game.ui.text().slice(0, 300));
  },

  // (Full: the window's own contents in the tab; Y its list and map, L and R being the menu's)
  "the Full layout shows the window's contents in the Minus menu, Y turning between its list and map": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 4);
    await game.frames(90);
    assert.equal(game.ui.query({ focusKey: "zones" }), null, "nothing of it drawn while playing");
    const menu = game.menu;
    menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    await drawn(game);
    assert.ok(game.ui.query({ focusKey: "lines" }) && game.ui.query({ focusKey: "zones" }), "the areas and the lines");
    assert.ok(game.ui.text().includes("Rewards filter") && !game.ui.window(TITLE)?.open, "with the header, no window");
    const footer = (): unknown => menu.pauseFooter.map((b) => `${b.button}: ${b.label}`);
    assert.deepEqual(footer(), ["a: Mark", "y: List / Map"], "a line has the focus: A marks it");
    menu.pressFooterButton("a");
    await game.frames(2);
    await drawn(game);
    assert.deepEqual(footer(), ["a: Remove the mark", "y: List / Map"], "marked");
    menu.pressFooterButton("a");
    await game.frames(2);
    await drawn(game);
    game.ui.nav("left");
    await drawn(game);
    assert.deepEqual(footer(), ["y: List / Map"], "on the areas: A is the list's own");
    game.ui.nav("right");
    await drawn(game);
    menu.pressFooterButton("y");
    await game.frames(2);
    await drawn(game);
    assert.equal(game.ui.query({ focusKey: "lines" }), null, "Y: the map");
    menu.pressFooterButton("y");
    await game.frames(2);
    await drawn(game);
    assert.ok(game.ui.query({ focusKey: "lines" }), "Y again: the list");
    // (left from the header, and back at once or later: the lines have the focus, never the header's first button)
    for (const away of [5, 90]) {
      game.ui.nav("up");
      await drawn(game);
      game.ui.nav("up");
      await drawn(game);
      menu.closePause();
      await game.frames(away);
      menu.openPause({ id: "progress" });
      await game.frames(5);
      await drawn(game);
      assert.equal(game.ui.focused().control, game.ui.query({ focusKey: "lines" })?.id, `back after ${away} frames: the lines`);
    }
    menu.closePause();
    await game.frames(60);
    assert.equal(game.ui.query({ focusKey: "zones" }), null, "closed: gone, nothing read");
    // (the row switched Off over the page: its contents go too)
    menu.openPause({ id: "progress" });
    await untilText(game, "Story");
    await drawn(game);
    assert.ok(game.ui.query({ focusKey: "zones" }), "open again");
    game.setSetting("progress_page", 0);
    await game.frames(60);
    assert.equal(game.ui.query({ focusKey: "zones" }), null, "off: gone, nothing read");
  },

  // (List: the areas round Link's and his area's kinds; the sheet his area's, the story's next step kept below)
  "the List layout lists the areas and Link's area's kinds, its sheet his area's with the story's next step": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 1);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "within reach now");
    await drawn(game);
    const text = game.ui.text();
    assert.ok(/Gerudo Valley 2 Side quests[\s\S]*Gold Skulltulas[\s\S]*G ERUDO V ALLEY 2 within reach now\. 13 of the 13 here still to find\./
      .test(text), "the rows, then the sheet: " + text.slice(0, 600));
    assert.ok(/NEXT IN THE STORY Link Wakes Up/.test(text), "the story's step below the lines: " + text.slice(-300));
  },

  // (Counters: a slot per kind, found / total; the selected kind's nearest within reach beside)
  "the Counters layout counts each kind, the kind with the most within reach shown first with its nearest": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 2);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "found.");
    await drawn(game);
    const text = game.ui.text();
    // (none of its Gold Skulltulas placed in the valley's map: Link's area's first)
    assert.ok(/^Gold Skulltulas 0 of 100 found\.\s+\d+ within reach now, this area's first:/.test(text),
      "the selected kind: " + text.slice(0, 2000));
    assert.ok((text.match(/\b\d+\/\d+\b/g) ?? []).length >= 8, "a slot per kind, found / total: " + text.slice(0, 2000));
  },

  // (Map: the area's map with its lines' icons at their places, their legend beside)
  "the Map layout names the area and lists its lines beside its map": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    await drawn(game);
    const text = game.ui.text();
    assert.ok(/Gerudo Valley[\s\S]*(Cliff Chest[\s\S]*Waterfall|Waterfall[\s\S]*Cliff Chest)/.test(text), "title, then the legend: " + text.slice(0, 400));
  },

  // (the Map layout drew its lines' icons and no Link: his arrow, as on the window's map)
  "the Map layout draws Link's arrow at his place, turned the way the camera looks": async (game, assert) => {
    valley(game);
    game.setPlayer({ position: { x: 0, y: 0, z: 25 } });
    game.camera.set({ position: { x: 0, y: 3, z: 30 }, target: { x: 0, y: 1, z: 25 } });
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    await drawn(game);
    const [picture] = game.ui.findAll({ kind: "Image" }), p = game.ui.layout(picture);
    const link = game.ui.findAll({ kind: "Canvas" }).find((n) => game.ui.canvas(n).some((d) => d.op === "path" && (d.points as unknown[]).length === 4));
    assert.ok(link, "Link's arrow");
    const box = game.ui.layout(link!);
    assert.ok(Math.abs(box.x + 32 - (p.x + 0.5 * p.width)) < 1.5 && Math.abs(box.y + 16 - (p.y + 0.875 * p.height)) < 1.5,
      `Link at 0.5, 0.875 of the picture: ${JSON.stringify({ box, p })}`);
    const tip = (game.ui.canvas(link!).find((d) => d.op === "path")!.points as unknown[]).flat() as number[];
    assert.ok(Math.abs(tip[0] - 32) < 0.01 && Math.abs(tip[1] - 3) < 0.01, `pointing up: ${JSON.stringify(tip)}`);
  },

  // (the map fitted to its drawn part and its points: Link off them, his arrow was outside the room and cut)
  "the Map layout's map holds Link off its drawn part and its points": async (game, assert) => {
    valley(game, undefined, undefined, false, { left: 0.4, top: 0.15, right: 0.7, bottom: 0.55 });
    game.setPlayer({ position: { x: -18, y: 0, z: 28 } });
    game.camera.set({ position: { x: -18, y: 3, z: 33 }, target: { x: -18, y: 1, z: 28 } });
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    await drawn(game);
    const [picture] = game.ui.findAll({ kind: "Image" }), room = game.ui.layout(picture.parent!);
    const link = game.ui.findAll({ kind: "Canvas" }).find((n) => game.ui.canvas(n).some((d) => d.op === "path" && (d.points as unknown[]).length === 4));
    assert.ok(link, "Link's arrow");
    const box = game.ui.layout(link!), x = box.x + 32, y = box.y + 16;
    assert.ok(x >= room.x && x <= room.x + room.width && y >= room.y && y <= room.y + room.height,
      `Link in the map's room: ${JSON.stringify({ x, y, room })}`);
  },

  // (the map's reads came after the page was drawn without them: drawn again with the same props, the page kept its
  //  empty Map, the legend beside nothing; and before the save was read, a black page between the Map's parchment and
  //  this one)
  "the Map layout draws its map once its reads come, on its parchment from the first frame": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await game.frames(1);
    // (the parchment's Canvas, the only one of the page: its box paper-coloured before the Canvas has a size)
    const [parchment] = game.ui.findAll({ kind: "Canvas" });
    assert.ok(parchment, "the parchment from the first frame: " + game.ui.text().slice(0, 200));
    assert.deepEqual(game.ui.look(parchment.parent!).background, game.ui.color("#dcc79b"), "paper under it, not black");
    await untilText(game, "Cliff Chest");
    await drawn(game);
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 1, "the area's map beside its legend");
  },

  // (the picture drawn a third larger than its room to cut its paper margins, nothing cut: the map over the title)
  "the Map layout's map stays in its room, under the title and beside the legend": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    await drawn(game);
    // (the made-up frame has no `drawn` part: all of its picture is the map, all of it shown)
    const [picture] = game.ui.findAll({ kind: "Image" }), p = game.ui.layout(picture);
    const title = game.ui.layout(game.ui.findAll("Gerudo Valley").at(-1)!);
    const legend = game.ui.layout(game.ui.findAll("Cliff Chest").at(-1)!);
    assert.ok(p.y >= title.y + title.height, `under the title: ${JSON.stringify([p, title])}`);
    assert.ok(p.x + p.width <= legend.x, `left of the legend: ${JSON.stringify([p, legend])}`);
    assert.ok(Math.abs(p.width - p.height) < 1, `its proportions kept (the frame's square): ${JSON.stringify(p)}`);
  },

  // (the Lost Woods' picture alone is woods without a way: the page draws the Progress window's ways and names over it)
  "the Map layout draws the Lost Woods' ways and names over their picture, as the Progress window does": async (game, assert) => {
    const WOOD = "LostWood_Adult";
    game.contentData({ mapIcons: MAP_ICONS, placements: { [WOOD]: [] }, mapFrames: { [WOOD]: { location: "LostWood",
      picture: `${WOOD}_00`, left: -1200, right: 400, top: -1400, bottom: 200 } } });
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    game.enterMap(WOOD);
    await game.frames(2);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "An exit that leads back to");
    await drawn(game);
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 1, "their picture");
    // (the way through, in its green)
    const green = JSON.stringify(game.ui.color("#5ed36a"));
    const ways = game.ui.findAll({ kind: "Canvas" }).filter((n) => game.ui.canvas(n).some((d) => d.op === "path"
      && JSON.stringify((d as { stroke?: unknown }).stroke) === green));
    assert.equal(ways.length, 1, "their ways drawn over it");
    assert.ok(game.ui.text().includes("Sacred Grove"), "their names: " + game.ui.text().slice(0, 300));
  },

  // (a visit left with its map's read pending: the next visit let that read go, and the page, drawn again with the same
  //  props, asked no other: its Map stayed empty)
  "the Map layout draws its map on a visit after one left before its read came": async (game, assert) => {
    valley(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    game.setSetting("progress_page", 3);
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await untilText(game, "Cliff Chest");
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 0, "its read not come yet");
    game.menu.closePause();
    await game.frames(1);
    game.menu.openPause({ id: "progress" });
    await drawn(game);
    assert.equal(game.ui.findAll({ kind: "Image" }).length, 1, "the area's map on the next visit");
  },

  // (the Map layout's reads: one that came kept, a failed fallback's included, which shared.ts's caches leave out;
  //  asked once a visit, a failure too, not at each drawing)
  "the Map layout keeps each read that comes, and asks once a visit": async (_game, assert) => {
    let asked = 0, came = 0;
    const reads = new KeptReads<string>(() => came++);
    const ask = (v: string | null) => (): Promise<string> => {
      asked++;
      return v === null ? Promise.reject(new Error("a made-up failure")) : Promise.resolve(v);
    };
    const settle = async (): Promise<void> => {
      for (let i = 0; i < 5; i++)
        await Promise.resolve();
    };
    assert.equal(reads.of("A", ask("the maps")), undefined, "not yet");
    assert.equal(reads.of("B", ask(null)), undefined);
    await settle();
    assert.equal(reads.of("A", ask("again")), "the maps", "kept");
    assert.equal(reads.of("B", ask("again")), undefined, "failed: not asked again in this visit");
    assert.deepEqual([asked, came], [2, 2], "each asked once, each drawn again once");
    reads.clear();
    reads.of("B", ask("next visit"));
    await settle();
    assert.equal(reads.of("B", ask("again")), "next visit", "the next visit asks again");
    // (a read asked before a clear, come after it: let go, the next visit's own read kept)
    let late: (v: string) => void = () => {};
    reads.of("C", () => new Promise<string>((ok) => {
      late = ok;
    }));
    reads.clear();
    const drawn = came;
    late("the old visit's");
    await settle();
    assert.equal(came, drawn, "not drawn again for it");
    assert.equal(reads.of("C", ask("this visit's")), undefined, "not kept: this visit asks its own");
    await settle();
    assert.equal(reads.of("C", ask("again")), "this visit's");
  },

  // (Counters' three: the nearest Link's last place seen, of those placed in his map; then, and with no place known,
  //  his area's first)
  "Counters lists what is within reach by its distance from Link, else his area's first": async (_game, assert) => {
    const c = cat([{ area: "B", placements: ["0000000000000001"] }, { placements: ["0000000000000002"] },
      { placements: ["0000000000000003"] }, { area: "B" }, {}]);
    const at = new Map<string, [number, number, number]>([["0000000000000001", [0, 0, 0]], ["0000000000000002", [50, 0, 0]],
      ["0000000000000003", [10, 0, 0]]]);
    assert.deepEqual(nearestFirst(c, [0, 1, 2, 3, 4], at, [12, 0, 0], "A"), { lines: [2, 0, 1, 4, 3], near: true },
      "by distance, another area's nearer one too; the unplaced after, his area's first");
    assert.deepEqual(nearestFirst(c, [0, 1, 2, 3, 4], at, null, "A"), { lines: [1, 2, 4, 0, 3], near: false },
      "no place of his seen: his area's first");
    assert.deepEqual(nearestFirst(c, [3, 4], at, [12, 0, 0], "A"), { lines: [4, 3], near: false }, "none placed in his map");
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
    const CLIFF = "Cliff Chest";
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

  // (on a kind's heading, the line under it stayed lit and shown: a press seemed lost, the next one moved on)
  "the D-pad walks the List's lines, past the kinds' headings, and Up from the first line leaves the list": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    game.setSetting("progress_marks", false);
    await game.frames(1);
    await pressKey(game);
    game.ui.activate("All");
    await drawn(game);
    const lines = (): UiTreeNode => game.ui.find({ focusKey: "lines" });
    const sel = (): number => lines().props?.selected as number;
    assert.equal(sel(), 1, "the first line chosen, not the heading over it");
    const step = async (dir: "up" | "down"): Promise<number> => {
      const was = sel();
      game.ui.nav(dir);
      await drawn(game);
      return sel() - was;
    };
    // (Down: one row on; over a heading, two)
    const steps: number[] = [];
    for (let k = 0; k < 40 && steps[steps.length - 1] !== 2; k++)
      steps.push(await step("down"));
    assert.equal(steps[steps.length - 1], 2, `a heading passed in one press: ${steps}`);
    assert.ok(steps.every((d) => d === 1 || d === 2), `${steps}`);
    assert.equal(await step("up"), -2, "Up over the heading in one press");
    for (let k = 0; k < 40 && sel() > 1; k++)
      await step("up");
    assert.equal(sel(), 1);
    // (from the first line, one Up leaves for the tabs above, never to the areas beside; Down comes back to it)
    const on = (): string | undefined => {
      const id = game.ui.focused().control;
      return game.ui.nodes().find((n) => n.id === id)?.kind;
    };
    assert.equal(await step("up"), 0, "the first line stays the one chosen");
    assert.equal(on(), "Tabs", "the tabs above the lines");
    await step("down");
    assert.equal(game.ui.focused().control, lines().id, "Down: the lines again");
    assert.equal(sel(), 1);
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
    // (Down, as the List steps it: one row past the line chosen)
    for (let k = 1, was = 0; k < 300; k++) {
      try {
        game.ui.change(lines(), was + 1);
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
  "the window's least size, its system window resized popped out, keeps the header's controls, the left column and the List and Map tabs": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(1);
    await pressKey(game);
    const w = game.ui.window(TITLE)!, nodes = game.ui.nodes();
    // (the header's own width: its figures and buttons and the gaps and edges between, the room that grows left out)
    const head = nodes.find((n) => n.id === game.ui.find({ kind: "Pressable", label: "Rewards filter" }).parent)!;
    const parts = nodes.filter((n) => n.parent === head.id);
    const room = parts.reduce((k, n) => k + (n.children?.length ? game.ui.layout(n).width : 0), 0);
    const needed = room + 22 * (parts.length - 1) + 2 * 22;
    assert.ok(needed <= WINDOW_LEAST.width, `the header needs ${needed} px, the least window is ${WINDOW_LEAST.width}`);
    // (the left column whole, and room beside it for the right column's title and its List and Map tabs)
    const tabs = game.ui.layout(game.ui.find({ kind: "Tabs" }));
    assert.ok(WINDOW_LEAST.width - (tabs.x - w.x) >= 300, `the tabs' column ${WINDOW_LEAST.width - (tabs.x - w.x)} px wide`);
    // (above the list everything it has over it, three rows, then everything under it: the line in full, the bar)
    const lines = game.ui.layout(game.ui.find({ focusKey: "lines" }));
    const tall = (lines.y - w.y) + 3 * 44 + (w.y + w.height - (lines.y + lines.height));
    assert.ok(tall <= WINDOW_LEAST.height, `the window needs ${tall} px tall, the least window is ${WINDOW_LEAST.height}`);
  },

  "the map read ahead while the List shows is drawn at the Map tab's first frame, with no wait": async (game, assert) => {
    valley(game);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(1);
    await pressKey(game);
    // (the List kept open until the area's map and places are read)
    await game.frames(90);
    await drawn(game);
    assert.ok(game.ui.text().includes("Cliff Chest"), "the List shows");
    game.ui.nav("tabNext");
    const was = game.ui.commits;
    const waiting = (): boolean => game.ui.findAll({ kind: "Text" }).some((n) => n.text === "…");
    for (let i = 0; i < 30 && game.ui.commits === was; i++)
      await game.frames(1);
    assert.ok(game.ui.commits !== was, "the Map tab drawn");
    assert.ok(!waiting(), "its first frame: the map, no wait for it: " + game.ui.text());
    // (then its picture and points, as its box is laid out, with no wait in between)
    for (let i = 0; i < 30 && !game.ui.query({ kind: "Pressable", label: "Cliff Chest" }); i++) {
      await game.frames(1);
      assert.ok(!waiting(), `frame ${i}: no wait for the map`);
    }
    assert.equal(game.ui.image(`map:${VALLEY}_00`).state, "ready", "the area's picture");
    assert.ok(game.ui.query({ kind: "Pressable", label: "Cliff Chest" }), "its points on it");
  },
  "the Map tab open shows the other age's map once Link's age changes, no line changing with it": async (game, assert) => {
    valley(game, undefined, undefined, true);
    game.setState({ age: "adult" });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(1);
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    // (a picture drawn now: its Image in the window, read)
    const shows = (src: string): boolean => game.ui.findAll({ kind: "Image" }).some((n) => {
      const i = game.ui.image(n);
      return i.src === src && i.state === "ready";
    });
    assert.ok(shows(`map:${VALLEY}_00`), "the adult's map");
    game.setState({ age: "child" });
    for (let i = 0; i < 120 && !shows("map:GerudoValley_Child_00"); i++)
      await game.frames(1);
    assert.ok(shows("map:GerudoValley_Child_00"), "the child's map: " + JSON.stringify(game.ui.findAll({ kind: "Image" }).map((n) => game.ui.image(n).src)));
    assert.ok(!shows(`map:${VALLEY}_00`), "the adult's no longer");
  },

  // (Longshot 4.2, a player with the window popped out on a second screen: Link played on, his arrow stayed where it was
  //  until the window was clicked)
  "the Map tab open follows Link as he walks and turns, and his area as he leaves it, no line changing": async (game, assert) => {
    valley(game);
    game.setPlayer({ position: { x: 0, y: 0, z: 25 } });
    game.camera.set({ position: { x: 0, y: 3, z: 30 }, target: { x: 0, y: 1, z: 25 } });
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(1);
    await pressKey(game);
    await tab(game, "tabNext");
    await untilText(game, "Mark on the spot");
    await drawn(game);
    const arrow = (): UiTreeNode | undefined =>
      game.ui.findAll({ kind: "Canvas" }).find((n) => game.ui.canvas(n).some((d) => d.op === "path"));
    const at = (): [number, number] => {
      const b = game.ui.layout(arrow()!), [p] = game.ui.findAll({ kind: "Image" }), m = game.ui.layout(p);
      return [(b.x + 32 - m.x) / m.width, (b.y + 16 - m.y) / m.height];
    };
    const tip = (): number[] => (game.ui.canvas(arrow()!).find((d) => d.op === "path")!.points as unknown[]).flat() as number[];
    const near = (a: number[], b: number[], within: number): boolean => a.every((x, i) => Math.abs(x - b[i]) < within);
    assert.ok(near(at(), [0.5, 0.875], 0.01), `Link where he was: ${at()}`);
    // (he walks ten metres right and twenty up the picture, and looks to its right)
    game.setPlayer({ position: { x: 10, y: 0, z: 5 } });
    game.camera.set({ position: { x: 5, y: 3, z: 5 }, target: { x: 10, y: 1, z: 5 } });
    await game.frames(15);
    assert.ok(near(at(), [0.75, 0.375], 0.01), `where he walked: ${at()}`);
    assert.ok(near(tip().slice(0, 2), [45, 16], 0.05), `turned right: ${tip().slice(0, 2)}`);
    const still = game.ui.commits;
    await game.frames(60);
    assert.equal(game.ui.commits, still, "standing still, nothing drawn again");
    game.enterMap("LakeHylia_Adult");
    await game.frames(READ);
    assert.ok(!arrow(), "gone from the valley's map");
    const shown = game.ui.text(), lake = shown.indexOf("Lake Hylia"), left = shown.indexOf("Gerudo Valley");
    assert.ok(lake >= 0 && (left < 0 || lake < left), "his area first, the lake: " + shown.slice(0, 400));
  },

  // (HumanBean, 16/12: the pages turning on their own by default were in the way; off by default, a key turns them)
  "the side panel's pages stay put by default, and it goes at its 8 s": async (game, assert) => {
    await kakariko(game);
    const seen = new Set<string>();
    let shownFor = 0;
    for (let f = 0; f < 16 * 60; f += 30) {
      if (hudText(game)) {
        seen.add(hudText(game));
        shownFor = f;
      }
      await game.frames(30);
    }
    assert.equal(seen.size, 1, `its first page alone: ${[...seen].map((p) => p.slice(30, 150)).join(" | ")}`);
    assert.ok(shownFor >= 7 * 60 && shownFor < 9 * 60, `gone at its 8 s, seen until frame ${shownFor}`);
  },

  "the side panel's next page key turns its page, and it stays 8 s from the press": async (game, assert) => {
    game.setSetting("progress_corner_page", { key: "F3", pad: null });
    await kakariko(game);
    const first = hudText(game);
    await game.frames(2 * 60);
    await key(game, "F3");
    const second = hudText(game);
    assert.ok(second && second !== first, `its second page: "${second.slice(0, 150)}"`);
    await key(game, "F3");
    assert.equal(hudText(game), first, "then the first again");
    await game.frames(7 * 60);
    assert.ok(hudText(game), "still shown 9 s in, 7 s after the press");
    await game.frames(2 * 60);
    assert.equal(hudText(game), "", "gone 8 s after the press");
    await key(game, "F3");
    assert.equal(hudText(game), "", "the key shows nothing once it is gone");
  },

  "the side panel's show/hide key hides it until pressed again, and shows it with the setting off": async (game, assert) => {
    game.setSetting("progress_corner_toggle", { key: "F4", pad: null });
    await kakariko(game, 2);
    assert.ok(hudText(game), "always shown");
    await key(game, "F4");
    assert.equal(hudText(game), "", "hidden by the key");
    await game.frames(3 * 60);
    assert.equal(hudText(game), "", "and stays hidden");
    await key(game, "F4");
    assert.ok(hudText(game).includes("9 feasible"), "shown again by the key");
    game.setSetting("progress_corner", 0);
    await game.frames(60);
    assert.equal(hudText(game), "", "the setting off: gone");
    await key(game, "F4");
    assert.ok(hudText(game).includes("9 feasible"), "the key shows it for the area");
    await game.frames(9 * 60);
    assert.equal(hudText(game), "", "for its 8 s");
  },

  "the side panel's pages turn every 8 s when Slow, and its next page key starts their count again": async (game, assert) => {
    game.setSetting("progress_corner_scroll", 1);
    game.setSetting("progress_corner_page", { key: "F3", pad: null });
    await kakariko(game, 2);
    const first = hudText(game);
    await game.frames(6 * 60);
    assert.equal(hudText(game), first, "its first page 6 s in");
    await game.frames(4 * 60);
    const second = hudText(game);
    assert.ok(second && second !== first, "its second page 10 s in");
    await game.frames(5 * 60);
    await key(game, "F3");
    assert.equal(hudText(game), first, "the key: the first again, 15 s in");
    await game.frames(3 * 60);
    assert.equal(hudText(game), first, "and it stays its 8 s, not turned at 16 s");
  },

  "the side panel shown by its key, the setting off, goes with its area; hidden by it, a change of the setting shows it": async (game, assert) => {
    game.setSetting("progress_corner_toggle", { key: "F4", pad: null });
    valley(game);
    game.setFlag(BOMBS, 1, { kind: "bool" });   // (Kakariko's nine lines: Impa's house's Piece of Heart takes bombs)
    game.setSetting("progress_marks", false);
    game.setSetting("progress_corner", 1);
    await catalogueRead(game);
    game.setSetting("progress_corner", 0);
    await game.frames(10 * 60);
    game.enterMap("KakarikoVillage_Adult");
    await game.frames(3 * 60);
    assert.equal(hudText(game), "", "the setting off: none");
    await key(game, "F4");
    assert.ok(hudText(game).includes("9 feasible"), "shown by the key");
    await game.frames(2 * 60);
    game.enterMap("ShadowTemple");
    await game.frames(4 * 60);
    assert.equal(hudText(game), "", "not shown again in the next area");
    game.setSetting("progress_corner", 2);
    await game.frames(60);
    assert.ok(hudText(game), "Always: shown");
    await key(game, "F4");
    assert.equal(hudText(game), "", "hidden by the key");
    game.setSetting("progress_corner", 1);
    await game.frames(30);
    game.setSetting("progress_corner", 2);
    await game.frames(2 * 60);
    assert.ok(hudText(game), "the setting changed: shown again");
  },

  "the side panel's next page key keeps it 8 s from the press, its pages turning on their own too": async (game, assert) => {
    game.setSetting("progress_corner_scroll", 1);
    game.setSetting("progress_corner_page", { key: "F3", pad: null });
    await kakariko(game);
    await game.frames(2 * 60);
    await key(game, "F3");
    await game.frames(7 * 60);
    assert.ok(hudText(game), "still shown 7 s after the press");
    await game.frames(2 * 60);
    assert.equal(hudText(game), "", "gone 8 s after the press, not at its two pages' 16 s");
  },

  "the side panel's end follows a change of its pages' pace while it shows": async (game, assert) => {
    await kakariko(game);
    const first = hudText(game);
    await game.frames(2 * 60);
    game.setSetting("progress_corner_scroll", 1);
    await game.frames(9 * 60);
    assert.ok(hudText(game), "Slow: its two pages' 16 s, still shown 11 s in");
    assert.notEqual(hudText(game), first, "on its second page");
    await game.frames(6 * 60);
    assert.equal(hudText(game), "", "and gone after them");
  },

  "the side panel's show/hide key, pressed as Always brings it back after a load, shows it": async (game, assert) => {
    game.setSetting("progress_corner_toggle", { key: "F4", pad: null });
    await kakariko(game, 2);
    game.enterMap("ShadowTemple");
    await game.frames(40);
    const before = hudText(game);
    await key(game, "F4");
    await game.frames(3 * 60);
    assert.ok(hudText(game), `shown, not hidden by a press while it was out (${before ? "shown" : "out"} at the press)`);
  },
} satisfies Tests;

/** Kakariko as the adult, its nine lines feasible (two pages) in the side panel (`corner`: the setting) */
async function kakariko(game: FakeGame, corner = 1): Promise<void> {
  valley(game);
  game.setFlag(BOMBS, 1, { kind: "bool" });   // (Kakariko's nine lines: Impa's house's Piece of Heart takes bombs)
  game.setSetting("progress_marks", false);
  game.setSetting("progress_corner", corner);
  await catalogueRead(game);
  await game.frames(10 * 60);
  game.enterMap("KakarikoVillage_Adult");
  await untilText(game, "9 feasible");
}

/** A key pressed and let go, and the frames for the panel to show it */
async function key(game: FakeGame, name: string): Promise<void> {
  game.input.holdKey(name);
  await game.frames(1);
  game.input.releaseKey(name);
  await game.frames(3);
}
