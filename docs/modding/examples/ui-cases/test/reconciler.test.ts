// The reconciler's rules (docs/modding/ui.md), through the fake game's UI (game.ui), which applies each batch with the
// game's own host and lays it out as the game does. Each test picks a case of src/main.tsx with the setting "case" before
// the mod starts. game.ui.lastBatch is the last batch's changes, [op, id] each (["text", id, text] a Text's).

import type { FakeGame, Tests } from "longshot/testing";

const start = async (game: FakeGame, name: string) => {
  game.setSetting("case", name);
  await game.frames(1);
};
const ops = (game: FakeGame) => game.ui.lastBatch?.map((op) => op[0]) ?? [];
/** The kit's Toggle (a Pressable) by its label: on when it is selected */
const toggleOn = (game: FakeGame, label: string) =>
  game.ui.find({ kind: "Pressable", label }).props?.selected === true;
/** The roots shown on a surface, as their texts */
const rootsOn = (game: FakeGame, surface: string) =>
  game.ui.nodes(surface).filter((n) => n.parent === 0).map((n) => game.ui.text(n));

export default {
  "the first frame's batch makes the tree and mounts it": async (game, assert) => {
    await start(game, "idle");
    assert.deepEqual(ops(game), ["create", "create", "text", "insert", "mount"]);
    assert.equal(game.ui.window("idle")?.open, true);
    assert.equal(game.ui.text(), "still");
  },

  "an idle tree sends nothing": async (game, assert) => {
    await start(game, "idle");
    const commits = game.ui.commits;
    await game.frames(20);
    assert.equal(game.ui.commits, commits);
  },

  "keyed children keep their state when they move, and move without being made again": async (game, assert) => {
    await start(game, "keys");
    assert.equal(game.ui.text(), "a 0 +a b 0 +b c 0 +c Reverse Drop first");
    game.ui.activate("+b");
    await game.frames(1);
    assert.deepEqual(game.ui.lastBatch, [["text", game.ui.find("b 1").id, "b 1"]]);
    game.ui.activate("Reverse");
    await game.frames(1);
    assert.equal(game.ui.text(), "c 0 +c b 1 +b a 0 +a Reverse Drop first");
    assert.ok(ops(game).every((op) => op === "insert"), JSON.stringify(game.ui.lastBatch));
    game.ui.activate("Drop first");
    await game.frames(1);
    assert.deepEqual(ops(game), ["remove"]);
    assert.equal(game.ui.text(), "b 1 +b a 0 +a Reverse Drop first");
  },

  "effects run after the commit, and their cleanups when the component goes": async (game, assert) => {
    await start(game, "effects");
    assert.deepEqual(game.logs.map((l) => l.text), ["child mounted"]);
    game.ui.activate("Toggle child");
    await game.frames(1);
    assert.deepEqual(game.logs.map((l) => l.text), ["child mounted", "child gone"]);
    assert.equal(game.ui.text(), "Toggle child");
  },

  "a flush cut short (no finally ran) leaves no dead UI: the next one resets the host and renders anew": async (game, assert) => {
    await start(game, "hang");
    assert.equal(game.ui.text(), "waiting Hang");
    game.ui.activate("Hang");
    await assert.rejects(game.frames(1), /(?:interrupted: it ran past the 50 ms of CPU|its script ran .* in one frame, over 50 ms of CPU)/);   // (cut in the middle of a render: nothing committed)
    assert.equal(game.ui.text(), "waiting Hang");
    game.ui.activate("Hang");   // (the next request: the trees made again from their elements, the host reset)
    await game.frames(1);
    assert.equal(game.ui.lastBatch?.[0][0], "reset");
    assert.equal(game.ui.text(), "waiting Hang");
    game.ui.activate("Hang");
    await game.frames(1);
    assert.equal(game.ui.text(), "came back Hang");
  },

  "a component that throws is a fault naming it, and its mount goes": async (game, assert) => {
    await start(game, "throws");
    game.ui.activate("Arm");
    await assert.rejects(game.frames(1), /<Bomb> threw while it rendered: RangeError: boom/);
    assert.equal(game.ui.window("throws"), null);
  },

  "hooks out of order are a fault that says so": async (game, assert) => {
    await start(game, "order");
    game.ui.activate("Flip");
    await assert.rejects(game.frames(1), /<Order> threw while it rendered: Error: useRef\(\) was useState\(\) the last render/);
  },

  "useFrame runs every frame while the component is there": async (game, assert) => {
    await start(game, "frame");
    assert.equal(game.ui.text(), "ticks 0");
    await game.frames(3);
    assert.equal(game.ui.text(), "ticks 3");
  },

  "useGame renders again only when the selection changes": async (game, assert) => {
    game.enterMap("test-field").setPlayer({ rupees: 5 });
    await start(game, "game");
    assert.equal(game.ui.text(), "rupees 5 renders 1");
    await game.frames(5);
    assert.equal(game.ui.text(), "rupees 5 renders 1");
    game.setPlayer({ rupees: 7 });
    await game.frames(1);
    assert.equal(game.ui.text(), "rupees 7 renders 2");
  },

  "useGame compares a new object shallowly by default": async (game, assert) => {
    game.enterMap("test-field").setPlayer({ life: 12, rupees: 5 });
    await start(game, "purse");
    assert.equal(game.ui.text(), "life 12 tens 0 renders 1");
    await game.frames(5);   // (a new { life, rupees } each update, the same parts: no render)
    assert.equal(game.ui.text(), "life 12 tens 0 renders 1");
    game.setPlayer({ life: 8 });
    await game.frames(1);
    assert.equal(game.ui.text(), "life 8 tens 0 renders 2");
  },

  "useGame's isEqual decides when given": async (game, assert) => {
    game.enterMap("test-field").setPlayer({ rupees: 5 });
    await start(game, "tens");
    assert.equal(game.ui.text(), "rupees 5 renders 1");
    game.setPlayer({ rupees: 9 });
    await game.frames(2);   // (5 and 9: the same ten, so the same to it)
    assert.equal(game.ui.text(), "rupees 5 renders 1");
    game.setPlayer({ rupees: 12 });
    await game.frames(1);
    assert.equal(game.ui.text(), "rupees 12 renders 2");
  },

  "useSetting reads and sets a declared setting, and hears the player change it": async (game, assert) => {
    await start(game, "settings");
    assert.equal(toggleOn(game, "Loud"), false);
    game.ui.activate(game.ui.find({ kind: "Pressable", label: "Loud" }));
    await game.frames(1);
    assert.equal(game.setting("loud"), true);
    await game.frames(1);
    assert.equal(toggleOn(game, "Loud"), true);
    game.setSetting("loud", false);
    await game.frames(1);
    assert.equal(toggleOn(game, "Loud"), false);
  },

  "SettingRow draws a declared setting as its standard row, bound to its value": async (game, assert) => {
    await start(game, "settingrows");
    assert.equal(toggleOn(game, "Loud"), false);
    game.ui.activate(game.ui.find({ kind: "Pressable", label: "Loud" }));
    await game.frames(1);
    assert.equal(game.setting("loud"), true);
    await game.frames(1);
    assert.equal(toggleOn(game, "Loud"), true);
    game.setSetting("loud", false);
    await game.frames(1);
    assert.equal(toggleOn(game, "Loud"), false);
    assert.equal(game.ui.find({ kind: "TextInput", label: "Case" }).value, "settingrows");
    assert.ok(game.ui.find("Case"), "the text setting's row is labelled");
  },

  "SettingRow takes no change of the player's once its row locks, though the press came before the row showed it": async (
    game, assert) => {
    await start(game, "settingrows");
    const quiet = game.ui.find({ kind: "Pressable", label: "Quiet" });
    game.setSetting("loud", true);   // (locked now; the row learns it at its next frame, after the press below)
    game.ui.activate(quiet);
    await game.frames(2);
    assert.equal(game.setting("quiet"), false, "the press refused");
    assert.ok(game.ui.find({ kind: "Pressable", label: "Quiet" }).props.disabled, "greyed out since");
  },

  "a SettingRow's field locked while typed into shows the lock's value, and its Enter sets nothing": async (
    game, assert) => {
    await start(game, "settingrows");
    game.ui.host("local/ui-cases");   // (drawn in the Insert menu's card, so it takes a click)
    await game.frames(3);
    const note = () => game.ui.find({ kind: "TextInput", label: "Note" });
    game.ui.click(note());
    await game.frames(1);
    game.ui.type("typed");
    await game.frames(1);
    assert.equal(note().value, "typed", "what was typed, as it is typed");
    game.setSetting("loud", true);
    await game.frames(2);
    assert.ok(note().props.disabled, "greyed out");
    assert.equal(note().value, "loud", "the lock's value, what was typed let go");
    game.ui.key(0x0d);
    await game.frames(2);
    assert.equal(game.setting("note"), "", "nothing set");
  },

  "a SettingRow's slider shows its value as its manifest's displayScale says": async (game, assert) => {
    await start(game, "settingrows");
    await game.frames(3);   // (the page's rows come over a few frames)
    const speed = game.ui.find({ kind: "Slider", label: "Speed" });
    assert.equal(speed.props.displayScale, 0.1, "10 kept, 1.0 x shown");
    assert.equal(speed.props.unit, "x");
  },

  "a SettingRow's number shows its value as its manifest's displayScale says, and what is typed is read so": async (
    game, assert) => {
    await start(game, "settingrows");
    game.ui.host("local/ui-cases");   // (drawn in the Insert menu's card, so it takes a click)
    await game.frames(3);
    const rate = () => game.ui.find({ kind: "TextInput", label: "Rate" });
    assert.equal(rate().value, "4.0", "40 kept, 4.0 shown as the Insert menu shows it");
    game.setSetting("rate", 25);
    await game.frames(2);
    assert.equal(rate().value, "2.5");
    game.ui.click(rate());
    await game.frames(1);
    game.ui.key(0x41, { ctrl: true });   // (all of it, typed over)
    game.ui.type("1.5");
    game.ui.key(0x0d);
    await game.frames(2);
    assert.equal(game.setting("rate"), 15, "1.5 typed: 15 kept");
  },

  "a SettingRow's number at a large displayScale keeps every place of what is typed": async (game, assert) => {
    await start(game, "settingrows");
    game.ui.host("local/ui-cases");
    await game.frames(3);
    game.ui.click(game.ui.find({ kind: "TextInput", label: "Fine" }));
    await game.frames(1);
    game.ui.key(0x41, { ctrl: true });
    game.ui.type("1.25");
    game.ui.key(0x0d);
    await game.frames(2);
    assert.equal(game.setting("fine"), 0.00000125, "1.25 at 1000000: 0.00000125 kept, not 0.000001");
  },

  "a SettingRow's number keeps a long value typed at a small displayScale whole": async (game, assert) => {
    await start(game, "settingrows");
    game.ui.host("local/ui-cases");
    await game.frames(3);
    game.ui.click(game.ui.find({ kind: "TextInput", label: "Wait" }));
    await game.frames(1);
    game.ui.key(0x41, { ctrl: true });
    game.ui.type("1234567890.123");
    game.ui.key(0x0d);
    await game.frames(2);
    assert.equal(game.setting("wait"), 1234567890123, "1234567890.123 at 0.001: every one of its 13 places kept");
  },

  "SettingRow names its control and says what the Insert menu's row says: the option's line, why it is locked": async (
    game, assert) => {
    // (each control named by its setting's label: the help box's title, and the focus's name)
    await start(game, "settingrows");
    const corner = () => game.ui.find({ kind: "Choice", label: "Corner" });
    assert.equal(corner().props.help, "Where it shows.\n\nAt the left edge.", "its help, then the option's line");
    game.setSetting("corner", 1);
    await game.frames(2);
    assert.equal(corner().props.help, "Where it shows.\n\nAt the right edge.");
    assert.equal(game.ui.find({ kind: "Slider", label: "Size" }).props.unit, "%", "its unit, so its value shows");
    const quiet = () => game.ui.find({ kind: "Pressable", label: "Quiet" });
    assert.equal(quiet().props.help, "Turns it down.");
    assert.ok(!quiet().props.disabled, "unlocked");
    // (locked while Loud is on: greyed out, why said under its help, its lock's value shown, its own kept)
    game.setSetting("quiet", true);
    game.setSetting("loud", true);
    await game.frames(2);
    assert.equal(quiet().props.help, "Turns it down.\n\nOff while Loud is on.");
    assert.ok(quiet().props.disabled, "greyed out");
    assert.equal(toggleOn(game, "Quiet"), false, "the lock's value");
    assert.equal(game.setting("quiet"), true, "its own kept as it is");
    game.setSetting("loud", false);
    await game.frames(2);
    assert.ok(!quiet().props.disabled, "unlocked again");
    assert.equal(toggleOn(game, "Quiet"), true, "its own again");
  },

  "a SettingRow's help longer than a control's may be is cut to fit, its lock's reason kept": async (game, assert) => {
    // (its help, a blank line and a reason of 1011 bytes: 1027, past the 1024 a control's help may be; as the Insert
    // menu's, the setting's own help gives way, too little room left for it)
    await start(game, "longlock");
    await game.frames(2);
    assert.deepEqual(game.faults, [], "no fault");
    const help: string = game.ui.find({ kind: "Pressable", label: "Quiet" }).props.help;
    const bytes = [...help].reduce((n, ch) => {
      const c = ch.codePointAt(0)!;
      return n + (c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4);
    }, 0);
    assert.ok(bytes <= 1024, `${bytes} bytes of UTF-8`);
    assert.equal(help, "Off while it is long. ".repeat(46).trimEnd(), "the reason whole");
    // (a locked choice whose option's line alone nearly fills the help: the line cut, the reason kept whole)
    const corner: string = game.ui.find({ kind: "Choice", label: "Corner" }).props.help;
    const cornerBytes = [...corner].reduce((n, ch) => {
      const c = ch.codePointAt(0)!;
      return n + (c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4);
    }, 0);
    assert.ok(cornerBytes <= 1024, `${cornerBytes} bytes of UTF-8`);
    assert.ok(corner.startsWith("Long hint."), "the option's line, cut");
    assert.ok(corner.endsWith("…\n\nLocked now."), JSON.stringify(corner.slice(-40)));
  },

  "a slot is filled by a mount on it, after its own children": async (game, assert) => {
    await start(game, "slots");
    await game.frames(1);   // (the fill is mounted by an effect, after the first batch: it shows a frame later)
    assert.equal(game.ui.text(), "host own filled");
    assert.deepEqual(rootsOn(game, "slot"), ["filled"]);
    assert.ok(game.ui.find({ kind: "Slot", name: "extra" }));
  },

  "text typed and submitted, and a list's item chosen": async (game, assert) => {
    await start(game, "chat");
    game.ui.submit(game.ui.find({ kind: "TextInput", label: "Message" }), "hello");
    await game.frames(2);
    assert.equal(game.ui.text(), "hello");
    assert.equal(game.ui.find({ kind: "TextInput" }).value, "");
    game.ui.press("hello");
    await game.frames(1);
    assert.deepEqual(game.logs.map((l) => l.text), ["picked 0 hello"]);
  },

  "a batch the host refuses is a fault, and nothing of it is kept": async (game, assert) => {
    await start(game, "refused");
    game.ui.activate("Break");
    await assert.rejects(game.frames(1), /\(style\): .*opacity is a number from 0 to 1/);
    assert.equal(game.ui.look(game.ui.find("x")).opacity, 1);
  },

  "a Canvas draws when it renders, and sends its list only when it changed": async (game, assert) => {
    await start(game, "canvas");
    assert.deepEqual(game.ui.canvas().map((c) => c.op), ["rect", "clip", "circle", "unclip", "text"]);
    assert.deepEqual(game.ui.canvas()[0], { op: "rect", x: 0, y: 0, w: 100, h: 60, fill: null,
      stroke: game.ui.color("$border"), lineWidth: 2, radius: 0 });
    const text = game.ui.canvas()[4];
    assert.deepEqual([text.x, text.y, text.text, text.size, text.align, text.bold], [50, 4, "n 1", 21, "center", false]);
    game.ui.activate("More");
    await game.frames(1);
    assert.equal(game.ui.canvas().filter((c) => c.op === "circle").length, 2);
    assert.ok(ops(game).includes("draw"));
    game.ui.activate("Other");   // (the Canvas renders again with a new onDraw: the same list, so none is sent)
    await game.frames(1);
    assert.ok(!ops(game).includes("draw"), JSON.stringify(game.ui.lastBatch));
    const commits = game.ui.commits;
    await game.frames(10);
    assert.equal(game.ui.commits, commits, "an idle canvas costs nothing");
  },

  "an onDraw that throws is a fault of the component that holds the Canvas": async (game, assert) => {
    await start(game, "canvas");
    game.ui.activate("Boom");
    await assert.rejects(game.frames(1), /<Drawing> threw while it rendered: RangeError: drawn wrong/);
    assert.equal(game.ui.window("canvas"), null);
  },

  "past a canvas's 10,000 commands, the draw call throws": async (game, assert) => {
    game.setSetting("case", "many");
    await assert.rejects(game.frames(1), /a Canvas draws at most 10000 commands/);
  },

  "an image that is not there fails and keeps its place; a name that is no icon is refused": async (game, assert) => {
    await start(game, "pictures");
    await game.frames(1);   // (an image is read at the frame's end)
    const im = game.ui.image();
    assert.equal(im.src, "images/missing.png");
    assert.equal(im.state, "failed");
    assert.ok((im.why ?? "") !== "", "the log says why");
    assert.equal(game.ui.layout(game.ui.find({ kind: "Image" })).width, 64, "its place kept");
    game.ui.activate("Bad icon");
    await assert.rejects(game.frames(1), /"smiley" is no built-in icon/);
  },

  "HUD roots mounted from an effect, one with hideWithGame false": async (game, assert) => {
    // (which of them the game draws while it hides its own HUD is the host's: game-ui's core tests)
    await start(game, "huds");
    await game.frames(1);   // (the effect's mounts: sent at the end of the next frame's update)
    assert.deepEqual(rootsOn(game, "hud"), ["hearts", "timer"]);
  },

  "project(): a point in front of the camera visible, one behind it behind; null with no camera": async (game, assert) => {
    game.enterMap("ExampleField");
    await start(game, "project");
    await game.frames(1);
    assert.equal(game.ui.text(game.ui.find({ kind: "Window", title: "project" })), "true false / false true");
  },

  "memo: a line is drawn again only when its props changed by their fields": async (game, assert) => {
    await start(game, "memo");
    const lines = () => game.logs.map((l) => l.text).filter((t) => t.startsWith("line "));
    assert.deepEqual(lines(), ["line a", "line b"]);
    game.ui.activate("Again");
    await game.frames(1);
    assert.deepEqual(lines(), ["line a", "line b"], "rows made anew with the same fields: neither drawn again");
    game.ui.activate("Bump b");
    await game.frames(1);
    assert.deepEqual(lines(), ["line a", "line b", "line b"], "b changed: b alone drawn again");
    assert.equal(game.ui.text(), "a 0 b 1 Again Bump b");
  },
} satisfies Tests;
