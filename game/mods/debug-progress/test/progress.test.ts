// The Progress and Collectibles pages' tests, on the fake game (Longshot.exe mod test game/mods/debug-progress; cargo test -p
// modtool runs them too): the rows the pages draw from a catalog of the tests' own (src/view.ts, pure), and the pages in
// the menu's two slots. The catalog the game makes from the player's files is the debug-progress crate's to test
// (game/crates/debug-progress), the reads and writes api::services::progress_host's.

import type { ProgressHostCatalog, ProgressHostUse, ProgressHostValues } from "longshot/progress-host";
import { COUNT_MAX, COUNT_MIN, OPTION_BYTES, STATES, areaCount, areaRows, chestLabel, collectibleShows, collectiblesIndex, fit, flagKey, groupKey,
  groupTitle, hubSections, hubs, keyOf, needsUses, pageScope, partSections, placeOf, prizeHelp, readable, scoped, search,
  searchIndexer, searchText, foundRows, sectionCount, sectionRows, setBy, stateText, steppedCount, storyRows, totals, typedCount, watcher, wholePick } from "../src/view.ts";

type Game = any;
type Assert = any;

const tr = (s: string) => `~${s}`;

// (the tests' flags one object each, as the game keeps them: the catalog has them as columns, what sets each and where
//  else it is used is `uses`)
type TestFlag = { kind: "b" | "i" | "e" | "B"; name: string; home?: number; by?: string; also?: number[] };
const FLAGS: TestFlag[] = [
  { kind: "e", name: "Step_SageOfForest" },
  { kind: "b", name: "ForestTemple_OpenDoor", home: 0, by: "HoldDungeonRoomQueryIsInCurrentRoom", also: [2] },
  { kind: "b", name: "IsTreasureBoxOpen.77" },
  { kind: "b", name: "IsTreasureBoxOpen.78" },
  { kind: "b", name: "ForestTemple_IsInBattle", home: 3, by: "ActorLogicEventRequestActor" },
  { kind: "B", name: "" },
  { kind: "B", name: "" },
  { kind: "B", name: "" },
  { kind: "i", name: "Counter" },
  { kind: "b", name: "ForestTemple_Room3Torch", home: 1, by: "Gimmick_FocusOnGimmick_Torch" },
  { kind: "b", name: "Mido_Talked", home: 4 },
  { kind: "b", name: "KokiriForest_A", home: 5 },
  { kind: "b", name: "KokiriForest_B", home: 5 },
  { kind: "b", name: "KokiriForest_C", home: 6 },
  { kind: "b", name: "KokiriForest_D", home: 5 },
  { kind: "b", name: "LostWoods_Seen", home: 7 },
  { kind: "b", name: "Lonely_Unused" },
  { kind: "b", name: "IsVisitLocation.ForestTemple" },
];
/** progressHost.uses of `flags`, from the tests' flags. */
const usesOf = (flags: readonly number[]): ProgressHostUse[] =>
  flags.map((f) => ({ by: FLAGS[f]!.by ?? "", also: FLAGS[f]!.also ?? [] }));

const CAT: ProgressHostCatalog = {
  flags: { name: FLAGS.map((f) => f.name), kind: FLAGS.map((f) => f.kind).join(""), home: FLAGS.map((f) => f.home ?? -1) },
  places: ["ForestTemple_Level_Room_12", "ForestTemple_Level_Room_3", "Dm_ForestTemple_0010", "ForestTempleBoss_Level_Room_01",
    "Npc_Mido", "KokiriForest_Level_Area_02", "Dm_KokiriForest_0100", "LostWoods_Level_Area_01"],
  flows: [2, 4, 6],
  rest: [10, 11, 12, 13, 14, 15, 16],
  chapters: [{ flag: 0, title: "Forest Temple Mysteries", steps: [
    { name: "NotReady" }, { name: "Ready", done: "Go to the forest.", next: "Find the temple." }, { name: "Complete", done: "Saved the sage." },
  ] }],
  groups: [
    { key: "forest_temple", label: "Forest Temple", name: "Waldtempel", side: false, steps: [{ chapter: 0, to: 2, from: 0 }],
      flags: [1, 8, 9, 17], chests: [0, 1], opens: [], rewards: [], shown: [4] },
    { key: "epona", label: "Epona", side: true, steps: [], flags: [], chests: [], opens: [], rewards: [], shown: [] },
  ],
  chests: [
    { flag: 2, item: "Item_Range_Bow", area: "ForestTemple", matters: true, gives: true },
    { flag: 3, item: "TBox_Rupee_Red", area: "ForestTemple", matters: false },
  ],
  areas: [
    { folder: "ForestTemple", name: "Forest Temple", chests: [0, 1], placed: [{ flag: 5, kind: "skulltula", map: "ForestTemple" }] },
    { folder: "KokiriForest", name: "Kokiri Forest", chests: [], placed: [
      { flag: 6, kind: "heart", map: "KokiriForest_Child" }, { flag: 7, kind: "skulltula", map: "KokiriForest_Adult" },
    ] },
  ],
  items: { Item_Range_Bow: "Fairy Bow", Item_Scale_Silver: "Silver Scale" },
  prizes: [{ flag: 10, items: ["Item_Scale_Silver"] }, { flag: 11, items: ["Item_Quiver_Small", "Item_Quiver_Medium"], upgrade: true }],
};

const VALUES: ProgressHostValues = { flags: [1, 1, 1, 0, 0, 1, null, 0, 4, 0, 1, 0, 0, 0, 0, 0, 0, 1], groups: [1, -1],
  waiting: 0, refused: null, missed: 0 };
/** What the game answers with no save played: every flag unknown, every group's state -1 (progress_host's values). */
const NO_SAVE: ProgressHostValues = { flags: VALUES.flags.map(() => null), groups: VALUES.groups.map(() => -1),
  waiting: 0, refused: null, missed: 0 };

export default {
  "a row's key names a whole part or a flag": async (_game: Game, assert: Assert) => {
    assert.deepEqual(keyOf(groupKey(3)), { group: 3 });
    assert.deepEqual(keyOf(flagKey(12)), { flag: 12 });
    assert.equal(keyOf("x:1"), null);
    assert.equal(keyOf("f:-1"), null);
    assert.equal(keyOf("g:1.5"), null);
  },

  "a whole part's pick: Done and Not done as picked, Part done the other way from where it is": async (_g: Game, assert: Assert) => {
    assert.equal(wholePick(1, 2), true);
    assert.equal(wholePick(1, 0), false);
    assert.equal(wholePick(0, 1), true, "from Not done, one step on is Done");
    assert.equal(wholePick(2, 1), false, "from Done, one step back is Not done");
    assert.equal(wholePick(-1, 1), true);
    for (const state of [0, 1, 2])
      assert.equal(wholePick(state, state), null, "the state it has, confirmed: nothing changes");
    assert.equal(stateText(1, tr), `~${STATES[1]}`);
    assert.equal(stateText(-1, tr), "", "not known: no value on the title");
  },

  "a group is titled by the game's name of it, else its label translated": async (_g: Game, assert: Assert) => {
    assert.equal(groupTitle(CAT.groups[0]!, tr), "Waldtempel");
    assert.equal(groupTitle(CAT.groups[1]!, tr), "~Epona");
  },

  "a part's story: the whole part, then its chapters' steps": async (_g: Game, assert: Assert) => {
    const rows = storyRows(CAT, VALUES, 0, tr);
    assert.deepEqual(rows.map((r) => r.key), ["g:0", "f:0"]);
    const whole = rows[0] as any;
    assert.equal(whole.kind, "level");
    assert.equal(whole.value, 1, "part done");
    assert.deepEqual(whole.levels, STATES.map((s) => `~${s}`));
    const step = rows[1] as any;
    assert.equal(step.label, "Forest Temple Mysteries");
    assert.deepEqual(step.levels, ["0. NotReady", "1. Go to the forest.", "2. Saved the sage."]);
    assert.equal(step.value, 1);
    assert.equal(step.help, "Go to the forest. Find the temple.", "the step it is at in full, then what to do next");
  },

  "a part's page: the areas seen, its chests, its flags by the room the game sets them in, in order, the boss's last": async (_g: Game, assert: Assert) => {
    const all = partSections(CAT, 0, tr);
    assert.deepEqual(all.map((s) => s.title), ["Visited", "Chests", "~Room 3", "~Room 12", "Elsewhere", "~Room 1 (Forest Temple Boss)"]);
    const [seen] = sectionRows(CAT, VALUES, all[0]!, tr);
    assert.equal(seen!.label, "Forest Temple", "an area seen: its name");
    assert.equal((seen as any).value, true);
    const secs = all.slice(1);
    assert.deepEqual(secs.map((s) => s.flags), [[], [9], [1], [8], [4]]);
    assert.deepEqual(secs[0]!.chests, [0, 1]);
    const chests = sectionRows(CAT, VALUES, secs[0]!, tr);
    assert.match(chests[0]!.help ?? "", /Ticked gives what it holds/, "a chest that gives something says so");
    assert.ok(!/Ticked gives/.test(chests[1]!.help ?? ""), "one that gives nothing known does not say so");
    assert.equal(chests[0]!.label, "~Chest: Fairy Bow", "the item's name in the player's language");
    assert.equal(chests[1]!.label, "~Chest: Rupee Red", "no name: the drop's own, tidied");
    assert.equal((chests[0] as any).value, true);
    const [door] = sectionRows(CAT, VALUES, secs[2]!, tr, usesOf(secs[2]!.flags));
    assert.equal(door!.label, "Open Door", "named in words, without the part's area");
    assert.equal(door!.help, "~Set when Link enters the room. ~Also used in: Forest Temple ~Cutscene 0010. ForestTemple_OpenDoor",
      "what sets it, where else the game uses it, its name in the game");
    const [bare] = sectionRows(CAT, VALUES, secs[2]!, tr);
    assert.equal(bare!.help, "ForestTemple_OpenDoor", "its uses not read (the call failed): its name alone");
    assert.ok(needsUses(secs[2]!), "a place's rows say what sets each");
    assert.ok(!needsUses(all[0]!), "the areas seen say it themselves: no call");
    assert.ok(!needsUses(secs[0]!), "chests alone: no call");
    const [counter] = sectionRows(CAT, VALUES, secs[3]!, tr, usesOf(secs[3]!.flags));
    assert.equal((counter as any).kind, "count");
    assert.equal((counter as any).value, 4);
    assert.equal(counter!.help, "Counter", "nothing known of it: its name alone");
    assert.deepEqual(sectionCount(CAT, VALUES, secs[0]!), [1, 2]);
    assert.deepEqual(sectionCount(CAT, VALUES, secs[3]!), [1, 1], "a count above 0 is on");
  },

  "a place in words, from its file's name": async (_g: Game, assert: Assert) => {
    const p = (k: string) => { const x = placeOf(k); return [x.kind, x.area, x.title]; };
    assert.deepEqual(p("ForestTemple_Level_Room_07"), ["room", "ForestTemple", "Room 7"]);
    assert.deepEqual(p("ForestTempleBoss_Level_Room_01"), ["boss", "ForestTempleBoss", "Room 1"]);
    assert.deepEqual(p("HyruleField_Level_Area_03"), ["area", "HyruleField", "Area 3"]);
    assert.deepEqual(p("Dm_ForestTemple_0010"), ["cutscene", "ForestTemple", "Cutscene 0010"]);
    assert.deepEqual(p("Npc_Mido_Child"), ["talk", "", "Mido · Child"]);
    assert.deepEqual(p("NPC_Kokiri_DekuScrub_Talk"), ["talk", "", "Kokiri · Deku Scrub · Talk"]);
    assert.deepEqual(p("InsideTheDekuTree_Level_Room_L_Common_865f"), ["room", "InsideTheDekuTree", "Room L"]);
    assert.deepEqual(p("HidingHole_Hole_23"), ["grotto", "HidingHole", "Grotto 23"]);
    assert.deepEqual(p("Navi_EnemyHint_Boss"), ["logic", "Navi", "Enemy Hint · Boss"], "not the boss's: a Navi hint");
    const ev = placeOf("SageOfSpirit_RescueCarpenter", undefined, true);
    assert.deepEqual([ev.kind, ev.title], ["event", "Sage Of Spirit · Rescue Carpenter"], "an event flow");
    assert.ok(placeOf("InsideTheDekuTree_Level_Room_B").order < placeOf("InsideTheDekuTree_Level_Room_K").order, "rooms by letter");
    assert.equal(setBy("ActorLogicTreasureBox", tr), "~Set when its chest is opened.");
    assert.equal(setBy("HoldActorObserverBySensorHitInfo(Obj_MovableBox_A_05)", tr), "~Set when Obj · Movable Box · A · 05 reaches a spot.");
    assert.equal(setBy(undefined, tr), "");
  },

  "the other flags: a page for each area with four or more, the rest under other places, then talks and the unused": async (_g: Game, assert: Assert) => {
    const all = hubs(CAT);
    assert.deepEqual(all.map((h) => [h.key, h.title, h.flags.length]),
      [["KokiriForest", "Kokiri Forest", 4], ["@other", "Other places", 1], ["@talks", "Talks", 1], ["@none", "Not used by the game's files", 1]]);
    const kokiri = hubSections(CAT, all[0]!, tr);
    assert.deepEqual(kokiri.map((s) => [s.title, s.flags]), [["~Area 2", [11, 12, 14]], ["~Cutscene 0100", [13]]]);
    assert.equal(sectionRows(CAT, VALUES, kokiri[0]!, tr, usesOf(kokiri[0]!.flags))[0]!.label, "A", "without the area's name");
    // (the talks' page: a section for each talk, not one for all of them (some 600 rows in the game's))
    const talks = hubSections(CAT, all.find((h) => h.key === "@talks")!, tr);
    assert.deepEqual(talks.map((s) => [s.title, s.flags, s.rows]), [["Mido", [10], undefined]]);
    // (a part's page keeps its few talks in one)
    const cat = { ...CAT, groups: [{ ...CAT.groups[0]!, flags: [...CAT.groups[0]!.flags, 10] }, CAT.groups[1]!] };
    assert.deepEqual(partSections(cat, 0, tr).filter((s) => s.rows === "mixed").map((s) => [s.title, s.flags]), [["Talks", [10]]]);
  },

  "a game name in words": async (_g: Game, assert: Assert) => {
    assert.equal(readable("IsVisitLocation.ForestTemple"), "Is Visit Location · Forest Temple");
    assert.equal(readable("DungeonInfo.DekuTree.IsGetBossKey"), "Dungeon Info · Deku Tree · Is Get Boss Key");
    assert.equal(readable("BossRush_HPRecord"), "Boss Rush · HP Record");
    assert.equal(readable("__"), "__");
  },

  "with no save, every row is shown off and cannot be changed": async (_g: Game, assert: Assert) => {
    const rows = [...storyRows(CAT, null, 0, tr), ...partSections(CAT, 0, tr).flatMap((s) => sectionRows(CAT, null, s, tr, usesOf(s.flags)))];
    assert.ok(rows.every((r) => r.disabled === true), "no values: nothing to change");
    assert.equal((rows[0] as any).value, 0);
    // (the game's own answer with no save: values, every one unknown; the whole part too cannot be changed)
    const answered = [...storyRows(CAT, NO_SAVE, 0, tr), ...partSections(CAT, 0, tr).flatMap((s) => sectionRows(CAT, NO_SAVE, s, tr, usesOf(s.flags)))];
    assert.ok(answered.every((r) => r.disabled === true), "the game's no-save answer: nothing to change");
  },

  "the collectibles: counted by kind, each area's rows numbered, its maps named where it has several": async (_g: Game, assert: Assert) => {
    const sum = totals(CAT, VALUES);
    assert.deepEqual(sum, { skulltula: [1, 2], heart: [0, 1], chest: [1, 2] });
    const forest = areaRows(CAT, VALUES, CAT.areas[0]!, tr);
    assert.deepEqual(forest.items.map((r) => r.label), ["~Gold Skulltula 1", "~Chest: Fairy Bow", "~Chest: Rupee Red"]);
    assert.equal(forest.done, 2);
    const kokiri = areaRows(CAT, VALUES, CAT.areas[1]!, tr);
    assert.deepEqual(kokiri.items.map((r) => r.label),
      ["~Piece of heart 1 (KokiriForest_Child)", "~Gold Skulltula 1 (KokiriForest_Adult)"]);
    assert.equal(kokiri.items[0]!.disabled, true, "a placement the save has no entry of: not to be set");
    assert.equal(chestLabel(CAT, 0, (s) => s), "Chest: Fairy Bow");
    // (a shut area's title counts without its rows: the same as its rows say)
    assert.deepEqual(areaCount(CAT, VALUES, CAT.areas[0]!), [forest.done, forest.items.length]);
    assert.deepEqual(areaCount(CAT, VALUES, CAT.areas[1]!), [kokiri.done, kokiri.items.length]);
    assert.deepEqual(areaCount(CAT, null, CAT.areas[0]!), [0, 3], "no save: none done");
    // (the counts are filters: a kind picked, the areas show it alone)
    const skulls = new Set(["skulltula"] as const);
    assert.deepEqual(areaRows(CAT, VALUES, CAT.areas[0]!, tr, skulls).items.map((r) => r.label), ["~Gold Skulltula 1"]);
    assert.deepEqual(areaCount(CAT, VALUES, CAT.areas[0]!, skulls), [1, 1]);
    assert.deepEqual(areaCount(CAT, VALUES, CAT.areas[1]!, new Set(["chest"] as const)), [0, 0], "no chests: none to show");
    assert.deepEqual(areaRows(CAT, VALUES, CAT.areas[1]!, tr, new Set(["heart", "skulltula"] as const)).items.length, 2);
  },

  "a piece of heart in a chest counts with the hearts and the chests; a reward's is named by its switch": async (_g: Game, assert: Assert) => {
    const cat: ProgressHostCatalog = { ...CAT,
      chests: [...CAT.chests, { flag: 12, item: "Obj_Heart_Piece", area: "LostWood", matters: false, gives: true }],
      areas: [...CAT.areas, { folder: "LostWood", name: "Lost Woods", chests: [2], placed: [
        { flag: 16, kind: "heart", map: "LostWood_Child" }] }] };
    const values: ProgressHostValues = { ...VALUES, flags: VALUES.flags.map((v, i) => (i === 12 ? 1 : v)) };
    assert.deepEqual(totals(cat, values), { skulltula: [1, 2], heart: [1, 3], chest: [2, 3] });
    const lost = cat.areas[2]!;
    assert.deepEqual(areaRows(cat, values, lost, tr).items.map((r) => r.label),
      ["~Piece of heart 1: Lonely · Unused", "~Chest: Obj Heart Piece"], "all kinds: the chest once");
    const hearts = new Set(["heart"] as const);
    assert.equal(areaRows(cat, values, lost, tr, hearts).items.length, 2, "the chest with the pieces of heart");
    assert.deepEqual(areaCount(cat, values, lost, hearts), [1, 2]);
    assert.deepEqual(areaCount(cat, values, lost, new Set(["chest"] as const)), [1, 1]);
    assert.deepEqual(areaCount(cat, values, cat.areas[0]!, hearts), [0, 0], "a chest of no heart: not with them");
  },

  "the search: a part, a chest or a flag by its words, its game name or its place, made a slice at a time": async (_g: Game, assert: Assert) => {
    const made = searchIndexer(CAT, [], tr);
    let slices = 1;
    while (!made.step(3))
      slices++;
    assert.ok(slices > 1, "the index is made a few things at a time");
    const torch = search(made.out, "torch").found;
    assert.deepEqual(torch.map((x) => [x.flag, x.where]), [[9, "Waldtempel"]], "a part's flag: under its part");
    assert.deepEqual(search(made.out, "fairy bow").found.map((x) => [x.chest, x.label]), [[0, "~Chest: Fairy Bow"]]);
    assert.deepEqual(search(made.out, "range_bow").found.map((x) => x.chest), [0], "by the game's name too");
    assert.deepEqual(search(made.out, "epona").found.map((x) => x.group), [1]);
    assert.deepEqual(search(made.out, "mido").found.map((x) => x.where), ["~Everything else"], "no part's: its page's");
    assert.deepEqual(search(made.out, "  ").found, [], "an empty query finds nothing");
    assert.ok(made.out.every((x) => x.flag === undefined || ![2, 3, 5, 6, 7].includes(x.flag)),
      "a chest's flag is its chest, an unnamed placement is not found");
    const forest = search(made.out, "forest", 2);
    assert.equal(forest.found.length, 2);
    assert.ok(forest.more > 0, "more than shown: counted");
    const rows = foundRows(CAT, VALUES, [...torch, ...search(made.out, "epona").found], tr);
    assert.deepEqual(rows.groups, [1], "a part: a link, apart");
    assert.deepEqual(rows.sections.map((s) => [s.title, s.items.map((i) => i.key)]), [["Waldtempel", [flagKey(9)]]]);
  },

  "the search finds a flag by words only its section's title or its prize's items have": async (_g: Game, assert: Assert) => {
    const made = searchIndexer(CAT, hubs(CAT), tr);
    while (!made.step(50));
    const room = partSections(CAT, 0, tr).find((s) => s.flags.includes(1))!.title;
    assert.ok(/12/.test(room) && !/12/.test(FLAGS[1]!.name), `the door's section, ${room}: words its name has not`);
    assert.deepEqual(search(made.out, room).found.map((x) => x.flag), [1], "a part's flag by its room");
    assert.deepEqual(search(made.out, "silver scale").found.map((x) => x.flag), [10], "a prize by its item's name");
    assert.deepEqual(search(made.out, "quiver medium").found.map((x) => x.flag), [11], "an upgrade by a size's name");
    const kokiri = hubs(CAT).find((h) => h.flags.includes(13))!;
    const scene = hubSections(CAT, kokiri, tr).find((s) => s.flags.includes(13))!.title;
    const only = searchText(scene).split(" ").filter((w) => !searchText(FLAGS[13]!.name).includes(w));
    assert.ok(only.length > 0, `the cutscene's section, ${scene}: a word its flag's name has not`);
    assert.ok(search(made.out, only.join(" ")).found.some((x) => x.flag === 13), "another page's flag by its section");
  },

  "a page's search: its own rows under their sections; Collectibles': the placements by name or area, of the kinds picked": async (_g: Game, assert: Assert) => {
    const made = searchIndexer(CAT, [], tr);
    while (!made.step(50));
    const scope = pageScope(CAT, partSections(CAT, 0, tr), tr, [0]);
    assert.equal(scope.get(0), "~Story", "the part's chapters: its Story");
    const within = scoped(CAT, made.out, scope);
    assert.ok(within.every((x) => x.group === undefined), "rows only: no part links on a part's page");
    const torch = search(within, "torch").found;
    assert.deepEqual(torch.map((x) => [x.flag, x.where]), [[9, scope.get(9)]], "under its section on the page");
    assert.notEqual(scope.get(9), undefined);
    assert.deepEqual(search(within, "mido").found, [], "another page's flag: not on this one");
    assert.deepEqual(search(within, "fairy bow").found.map((x) => x.chest), [0], "its chests too");

    const coll = collectiblesIndex(CAT, tr);
    assert.deepEqual(search(coll, "skulltula").found.map((x) => [x.flag, x.where]),
      [[5, "Forest Temple"], [7, "Kokiri Forest"]], "an unnamed placement too, under its area");
    assert.deepEqual(search(coll, "kokiri heart").found.map((x) => x.flag), [6], "by its area's words too");
    assert.deepEqual(search(coll, "range_bow").found.map((x) => x.chest), [0], "a chest by its game name");
    const hearts = new Set(["heart"] as const);
    assert.deepEqual(coll.filter((x) => collectibleShows(CAT, hearts, x)).map((x) => x.flag), [6], "the kinds picked");
    const rows = foundRows(CAT, VALUES, search(coll, "skulltula").found, tr);
    assert.deepEqual(rows.sections.map((s) => s.title), ["Forest Temple", "Kokiri Forest"]);
    assert.equal(rows.sections[0]!.items[0]!.help,
      "~Ticked gives it, unticked takes it back (while the Debug tools are on). ~Where: Forest Temple.",
      "a placement's row says what ticking it gives");
  },

  "a prize's row says what ticking it gives: the item by its name, an upgrade's sizes": async (_g: Game, assert: Assert) => {
    assert.equal(prizeHelp(CAT, 10, tr), "~Ticked gives its prize, unticked takes it back (while the Debug tools are on): Silver Scale.");
    assert.equal(prizeHelp(CAT, 11, tr),
      "~Ticked gives the next size up, unticked takes the biggest back (while the Debug tools are on): Quiver · Small / Quiver · Medium.");
    assert.equal(prizeHelp(CAT, 12, tr), "", "no prize");
  },

  "with Give and take items too off, no row says it gives anything, and its other words stay": async (_g: Game, assert: Assert) => {
    const gives = /[Gg]ives|Nothing known|takes it back/;
    const secs = partSections(CAT, 0, tr);
    const chests = secs.find((s) => s.chests.length)!;
    const help = (rows: readonly any[]) => rows.map((r) => r.help ?? "").join("\n");
    const coll = search(collectiblesIndex(CAT, tr), "skulltula").found;
    const prize = { key: "x", title: "X", flags: [10, 11], chests: [] } as any;
    const all = (gifts: boolean) => [
      help(sectionRows(CAT, VALUES, chests, tr, [], gifts)),
      help(sectionRows(CAT, VALUES, prize, tr, [], gifts)),
      help(areaRows(CAT, VALUES, CAT.areas[0]!, tr, undefined, gifts).items),
      help(foundRows(CAT, VALUES, coll, tr, gifts).sections.flatMap((s) => s.items)),
    ];
    for (const text of all(true))
      assert.match(text, gives, "on: the rows say what they give");
    for (const text of all(false))
      assert.ok(!gives.test(text), `off: ${text}`);
    assert.match(all(false)[0]!, /A chest the story needs/, "what else a row says stays");
    assert.match(all(false)[3]!, /Where: Forest Temple/);
    const whole = (gifts: boolean) => storyRows(CAT, VALUES, 0, tr, gifts)[0]!.help!;
    assert.match(whole(true), /its rewards/);
    assert.match(whole(false), /Nothing is given or taken/);
    assert.ok(!/reward/.test(whole(false)), "a whole part's rewards: not with it off");
  },

  "a count is typed whole, any the save can hold, and never cut": async (_g: Game, assert: Assert) => {
    assert.deepEqual(["0", " 42 ", "-7", "+3", "1000", "2147483647", "-2147483648"].map(typedCount),
      [0, 42, -7, 3, 1000, COUNT_MAX, COUNT_MIN]);
    assert.ok(Object.is(typedCount("-0"), 0), "no minus nought");
    for (const bad of ["", " ", "1.5", "1e3", "0x10", "abc", "2147483648", "-2147483649", "99999999999"])
      assert.equal(typedCount(bad), null, `${bad}: nothing is changed`);
    assert.equal(steppedCount(COUNT_MAX, 1), COUNT_MAX);
    assert.equal(steppedCount(COUNT_MIN, -1), COUNT_MIN);
    assert.equal(steppedCount(0, -1), -1);
    // (a save's count past 999 is shown as it is)
    const values = { ...VALUES, flags: VALUES.flags.map((v, i) => (i === 8 ? 5000 : v)) };
    const sec = partSections(CAT, 0, tr).find((s) => s.flags.includes(8))!;
    const row = sectionRows(CAT, values, sec, tr).find((r) => r.key === flagKey(8)) as any;
    assert.deepEqual([row.value, row.min, row.max], [5000, COUNT_MIN, COUNT_MAX]);
  },

  "a flag of named values no chapter words is shown, not offered to set": async (_g: Game, assert: Assert) => {
    const cat: ProgressHostCatalog = { ...CAT, flags: { ...CAT.flags, kind: CAT.flags.kind.slice(0, 16) + "e" + CAT.flags.kind.slice(17) } };
    const sec = { key: "x", title: "X", flags: [16], chests: [] } as any;
    const [row] = sectionRows(cat, { ...VALUES, flags: VALUES.flags.map((v, i) => (i === 16 ? 77 : v)) }, sec, tr) as any[];
    assert.deepEqual([row.kind, row.text, row.disabled], ["text", "77", true]);
    const [none] = sectionRows(cat, NO_SAVE, sec, tr) as any[];
    assert.equal(none.text, "-", "not known");
  },

  "chests of one area that give the same are numbered, the same on every page, and say where they stand": async (_g: Game, assert: Assert) => {
    const cat: ProgressHostCatalog = { ...CAT,
      chests: [
        { flag: 2, item: "Item_Range_Bow", area: "ForestTemple", matters: true, gives: true, map: "ForestTemple_Child", at: "1, 2, 3" },
        { flag: 3, item: "Item_Range_Bow", area: "ForestTemple", matters: true, gives: true, map: "ForestTemple_Child", at: "4, 5, 6" },
        { flag: 12, item: "Item_Range_Bow", area: "LostWood", matters: true, gives: true },
      ],
      areas: [...CAT.areas, { folder: "LostWood", name: "Lost Woods", chests: [2], placed: [] }] };
    const labels = [0, 1, 2].map((c) => chestLabel(cat, c, (s) => s));
    assert.deepEqual(labels, ["Chest: Fairy Bow 1", "Chest: Fairy Bow 2", "Chest: Fairy Bow"], "another area's only one: no number");
    const area = areaRows(cat, VALUES, cat.areas[0]!, (s) => s).items.filter((r) => r.label.startsWith("Chest"));
    assert.deepEqual(area.map((r) => r.label), labels.slice(0, 2));
    assert.match(area[0]!.help!, /Where: Forest Temple · Child \(1, 2, 3\)\./);
    assert.match(area[1]!.help!, /\(4, 5, 6\)/);
    const found = search(collectiblesIndex(cat, (s) => s), "fairy bow").found;
    const rows = foundRows(cat, VALUES, found, (s) => s).sections.flatMap((s) => s.items);
    assert.deepEqual(rows.map((r) => r.label), labels, "the search's: the same numbers");
    assert.ok(new Set(rows.map((r) => r.help)).size >= 2, "and where each is");
  },

  "a text cut to the UI's bytes at a character, with an ellipsis; a short one left as it is": async (_g: Game, assert: Assert) => {
    const bytes = (x: string) => unescape(encodeURIComponent(x)).length;   // (UTF-8's bytes, no TextEncoder needed)
    assert.equal(fit("Go to the forest.", OPTION_BYTES), "Go to the forest.");
    const long = "Speak with the Great Deku Tree's sprout about the forest temple and the sage. ".repeat(3);
    const cut = fit(long, OPTION_BYTES);
    assert.ok(bytes(cut) <= OPTION_BYTES && cut.endsWith("…"), `${bytes(cut)} bytes`);
    const wide = "森の神殿でサリアに会い、賢者の目覚めを見届ける。".repeat(4);
    const cutWide = fit(wide, OPTION_BYTES);
    assert.ok(bytes(cutWide) <= OPTION_BYTES && wide.startsWith(cutWide.slice(0, -1)), `${bytes(cutWide)} bytes, whole characters`);
    // (a chapter whose step says a long sentence: its options fit, the help says it whole)
    const cat = { ...CAT, chapters: CAT.chapters.map((c, i) => i === 0
      ? { ...c, steps: c.steps.map((s) => ({ ...s, done: long })) } : c) };
    const rows = storyRows(cat, VALUES, 0, (x) => x);
    for (const r of rows)
      for (const l of (r as { levels?: string[] }).levels ?? [])
        assert.ok(bytes(l) <= OPTION_BYTES, `${r.label}: an option of ${bytes(l)} bytes`);
  },

  "the game looks for changes only while one of the two pages is on screen": (_game: Game, assert: Assert) => {
    const told: boolean[] = [];
    const seen = watcher(["debug_progress", "debug_collectibles"], (on) => told.push(on));
    seen(null);
    seen("mods");
    assert.deepEqual(told, [], "the menu shut, another mod's page: never");
    seen("debug_progress");
    seen("debug_progress");
    seen("debug_collectibles");
    assert.deepEqual(told, [true], "once, from one page to the other too");
    seen(null);
    seen(null);
    assert.deepEqual(told, [true, false]);
  },

  "the pages fill the menu's two slots, and say why they list nothing": { fake: true, run: async (game: Game, assert: Assert) => {
    game.menu.open(true);
    for (let i = 0; i < 8; i++)
      await game.frames(1);
    const slots = game.ui.tree().filter((r: any) => r.surface === "slot" && !r.closed);
    assert.equal(slots.length, 2, "Progress and Collectibles");
    // (the fake game's files have no list of flags: the pages say so, whatever the Debug tools)
    const text = game.ui.text();
    assert.match(text, /no list of flags|Debug tools|Reading the game's files/);
    // (nothing listed: nothing for the switch at the top of the rows to act on)
    assert.ok(!/Give and take items too/.test(text), "the reason alone");
    assert.equal(game.faults.length, 0);
  } },
};
