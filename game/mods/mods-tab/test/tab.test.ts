// The Mods tab's tests, on the fake game (Longshot.exe mod test game/mods/mods-tab; cargo test -p modtool runs them too):
// a tab the test gives (game.modsTab.put), the tree the mod mounts in the menu's slot, and the edits it asks of the loader.

type Game = any;
type Assert = any;

const MODS = [
  { id: "system/settings", name: "Settings", system: true, required: true },
  { id: "local/heart-log", name: "Heart Log", detail: "A script.", page: { author: "mooki", state: "Running." } },
  { id: "local/lib", name: "Lib", dependents: ["Heart Log"] },
  { id: "local/cheats", name: "Cheats folder", cheatsFolder: "cheats", page: null },
];

async function start(game: Game, tab: object) {
  game.modsTab.put(tab);
  game.menu.open(true);
  await game.frames(8);   // (the list's first drawing is spread over frames, a part a frame)
}

/** The tab's tree (UI's): its root in the menu's slot. */
function root(game: Game) {
  const f = game.ui.tree().find((r: any) => r.surface === "slot");
  if (!f)
    throw new Error("the tab is not mounted in system/menu's slot \"mods\"");
  return { ...f.node, mod: f.mod };
}
const all = (game: Game, q: object | string) => game.ui.findAll(q, { within: root(game) });
const key = (game: Game, k: string) => {
  const found = all(game, { focusKey: k });
  if (found.length !== 1)
    throw new Error(`${found.length} inputs have the focus key ${k}`);
  return found[0];
};
const keys = (game: Game) => game.ui.nodes("slot").map((n: any) => n.props?.focusKey)
  .filter((k: unknown): k is string => typeof k === "string");
/** Pressed, and a frame for the tab to hear it and draw again. */
async function press(game: Game, k: string) {
  game.ui.activate(key(game, k));
  await game.frames(2);
}

export default {
  "a bad list is said once: the loader's note says it, else the tab": async (game: Game, assert: Assert) => {
    const bad = "The profile's profile.json is not a list of mods, so every mod is on (the log says why).";
    await start(game, { listBad: true, mods: [
      { id: "local/a", name: "A", note: bad, listNoted: true },
      { id: "local/b", name: "B", note: "Running." },
    ] });
    const said = (k: string) => key(game, k).props.help.split("profile.json is not a list").length - 1;
    assert.equal(said("local/a"), 1, "the loader's note says it: not said again");
    assert.equal(said("local/b"), 1, "its note does not: the tab says it");
  },

  "a mod without a page is named by its folder, never by a cut id": async (game: Game, assert: Assert) => {
    await start(game, { mods: [
      { id: "a/files", folder: "My Files", page: null },
      { id: "local/grass", page: null },
    ] });
    assert.equal(game.ui.text(key(game, "a/files")), "My Files >");
    assert.equal(game.ui.text(key(game, "local/grass")), "grass >", "the fake's folder: the id's last part");
  },

  "the list: each mod's line, its switch, and the lines across mods": async (game: Game, assert: Assert) => {
    await start(game, { mods: MODS });
    assert.deepEqual(keys(game), ["system/settings", "system/settings:on", "local/heart-log", "local/heart-log:on",
      "local/lib", "local/lib:on", "local/cheats", "local/cheats:on"]);
    assert.equal(key(game, "system/settings:on").props.disabled, true, "a required mod's switch");
    assert.equal(game.ui.text(key(game, "local/heart-log")), "Heart Log >");
    assert.match(key(game, "local/heart-log").props.help, /^A script\. By mooki\.\n\n/);
    assert.equal(all(game, { focusKey: "@safe" }).length, 0, "no safe start: no line");
  },

  "a switch goes to the loader, and Off of a mod others need asks once": async (game: Game, assert: Assert) => {
    await start(game, { mods: MODS });
    await press(game, "local/heart-log:on");
    assert.deepEqual(game.modsTab.edits(), ["switch local/heart-log off"]);
    await press(game, "local/lib:on");
    assert.deepEqual(game.modsTab.edits(), [], "asked first: its help names who needs it");
    assert.match(key(game, "local/lib:on").props.help, /Turning it off stops Heart Log too/);
    await press(game, "local/lib:on");
    assert.deepEqual(game.modsTab.edits(), ["switch local/lib off"]);
  },

  "Restart now and the reload of the map are the list's own lines": async (game: Game, assert: Assert) => {
    await start(game, { mods: MODS, changed: 1, rebuild: ["local/heart-log"], builder: true, reload: { paths: 2 } });
    assert.equal(game.ui.text(key(game, "@restart")), "Build, then start");
    assert.equal(game.ui.text(key(game, "@reload")), "Reload");
    game.ui.activate(key(game, "@reload"));
    game.ui.activate(key(game, "@restart"));
    await game.frames(2);
    assert.deepEqual(game.modsTab.edits(), ["reloadMap", "restartToApply"]);
  },

  "the tab speaks the menu's language: its words, and the parts filled in": async (game: Game, assert: Assert) => {
    game.menu.setLang("fr");
    await start(game, { mods: MODS, changed: 1, rebuild: ["local/heart-log"], builder: true, reload: { paths: 2 } });
    assert.equal(game.ui.text(key(game, "@restart")), "Construire, puis lancer");
    assert.equal(game.ui.text(key(game, "@reload")), "Recharger");
    assert.match(key(game, "@reload").props.help, /^2 fichiers modifiés ont été chargés/, "a part filled in");
    assert.match(key(game, "local/heart-log").props.help, /^A script\. Par mooki\.\n\n/, "the loader's own text as it is");
    game.menu.setLang("en");
  },

  "a safe start is read-only and says so": async (game: Game, assert: Assert) => {
    await start(game, { mods: MODS, safeStart: 2, changed: 1 });
    assert.ok(all(game, "Started without mods (safe start)").length === 1);
    assert.equal(key(game, "local/heart-log:on").props.disabled, true);
    await press(game, "@restart");   // (the restart is posted all the same: to have the mods again)
    assert.deepEqual(game.modsTab.edits(), ["restartToApply"]);
  },

  "a mod's page, its cheats, Move in the list, and Back to the line that opened it": async (game: Game, assert: Assert) => {
    await start(game, { mods: MODS, cheats: [
      { name: "Infinite", folder: "cheats", kind: 0 },
      { name: "Moon Jump", folder: "cheats", kind: 1, on: false },
    ] });
    await press(game, "local/cheats");
    assert.equal(key(game, "@back").props.autoFocus, true);
    await press(game, "@cheat:1");
    assert.deepEqual(game.modsTab.edits(), ["cheat 1 on"]);
    await press(game, "@move");
    await press(game, "local/cheats:up");
    assert.deepEqual(game.modsTab.edits(), ["move local/cheats up"]);
    await press(game, "@back");   // (Put down)
    assert.equal(key(game, "local/cheats").props.autoFocus, true, "the line it was put down on");
    await press(game, "local/heart-log");
    await press(game, "@back");
    assert.equal(key(game, "local/heart-log").props.autoFocus, true, "Back focuses the line that opened the page");
  },
  "a mod's permissions page draws each permission's names under it": async (game: Game, assert: Assert) => {
    await start(game, { mods: [...MODS.slice(0, 1), { id: "local/reader", name: "Reader", page: { permissions: [
      { name: "settings.read", told: "Read other mods' settings", granted: true, names: ["local/fov:scale"] },
    ] } }] });
    await press(game, "local/reader");
    await press(game, "@permissions");
    // (its words are the schema's, whatever the tab was given: the loader's own)
    assert.ok(all(game, /settings/i).length >= 1, "the permission");
    assert.equal(all(game, "local/fov:scale").length, 1, "what it names, under it");
  },

  "the list's first drawing is spread over frames, the mod's names once each": async (game: Game, assert: Assert) => {
    const many = Array.from({ length: 40 }, (_, i) => ({ id: `local/m${i}`, name: `Mod ${i}` }));
    game.modsTab.put({ mods: many });
    game.menu.open(true);
    await game.frames(1);
    const early = keys(game).length;
    await game.frames(10);
    assert.ok(early < 80, `a part at first (${early} inputs)`);
    assert.equal(keys(game).length, 80, "then every line: its button and its switch");
    assert.equal(all(game, /^Mod 7/).length, 1, "a mod's name once on its line");
  },

  "an idle tab draws nothing; a mod's row changed draws its line alone": async (game: Game, assert: Assert) => {
    await start(game, { mods: MODS });
    await game.frames(2);
    const commits = game.ui.commits;
    await game.frames(10);
    assert.equal(game.ui.commits, commits, "idle: no UI batch");
    game.modsTab.put({ mods: MODS });   // (the same tab again)
    await game.frames(3);
    assert.equal(game.ui.commits, commits, "the same tab read again: nothing drawn");
    game.modsTab.put({ mods: MODS.map((m) => m.id === "local/heart-log" ? { ...m, detail: "Another script." } : m) });
    await game.frames(3);
    assert.equal(game.ui.commits, commits + 1, "one UI batch");
    assert.match(key(game, "local/heart-log:on").props.help, /^Another script\./, "its line drawn with its new help");
    // (every op of the batch is on Heart Log's line or under it: the other lines are memo's, their rows shared)
    const line = all(game, { focusKey: "local/heart-log:on" })[0];
    const row = game.ui.nodes("slot").find((n: any) => n.id === line.parent);
    const under = new Set<number>();
    const walk = (n: any) => { under.add(n.id); for (const c of n.children ?? []) walk(c); };
    walk(row);
    const ops = game.ui.lastBatch ?? [];
    assert.ok(ops.length > 0, "the batch changes something");
    for (const op of ops)
      assert.ok(typeof op[1] !== "number" || under.has(op[1]), `${JSON.stringify(op)}: on Heart Log's line alone`);
  },

  "Open debug page: a running mod's with ui.settings, refused while it mounted none": async (game: Game, assert: Assert) => {
    const settings = [{ name: "ui.settings" }];
    await start(game, { mods: [...MODS.slice(0, 1),
      { id: "local/pager", name: "Pager", page: { permissions: settings } },
      { id: "local/plain", name: "Plain", page: {} },
      { id: "local/asleep", name: "Asleep", live: false, page: { permissions: settings } }] });
    await press(game, "local/pager");
    assert.equal(game.ui.text(key(game, "@debug-page")), "Open debug page");
    assert.match(key(game, "@debug-page").props.help, /^Enter closes the menu and opens Pager's debug page in play/);
    await press(game, "@debug-page");
    assert.deepEqual(game.modsTab.edits(), [], "no edit of the loader's: the renderer opens the page");
    assert.ok(game.logs.some((l: { text: string }) => /^edit debug: .*No debug page of that mod can be opened now/.test(l.text)),
      "refused: Pager mounted no debug page (the game's host asks UI)");
    await press(game, "@back");
    await press(game, "local/plain");
    assert.equal(all(game, { focusKey: "@debug-page" }).length, 0, "no ui.settings: no line");
    await press(game, "@back");
    await press(game, "local/asleep");
    assert.equal(all(game, { focusKey: "@debug-page" }).length, 0, "not running: no line");
  },
};
