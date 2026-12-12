// UI demo's tests, on the fake game with UI's own layout and text (game.ui, docs/modding/ui.md "Testing it"):
// the UI shows from the end of the first frame, and an action reaches the mod at its next frame.

import type { Tests } from "longshot/testing";

type Node = { kind: string; text?: string; children?: readonly Node[] };
type Root = { surface: string; closed: boolean; node: Node };

/** Every node of the mounted roots' trees, depth first */
function all(roots: readonly Root[]): Node[] {
  return walk(roots.map((r) => r.node));
}

function walk(nodes: readonly Node[], out: Node[] = []): Node[] {
  for (const n of nodes) {
    out.push(n);
    walk(n.children ?? [], out);
  }
  return out;
}

export default {
  "the HUD is laid out with the game's own text": async (game, assert) => {
    await game.frames(1);
    const box = game.ui.layout("Kokiri Forest");
    assert.ok(box.width > 100 && box.height > 10, JSON.stringify(box));
    const arabic = game.ui.layout("غابة كوكيري");
    assert.ok(arabic.width > 0, "the Arabic label is shaped");
  },

  "the list renders only the rows that show": async (game, assert) => {
    await game.frames(3);
    const rows = all(game.ui.tree()).filter((n) => n.kind === "Text" && /^Row \d+$/.test(n.text ?? ""));
    assert.ok(rows.length > 0 && rows.length < 100, rows.length + " rows rendered of 10,000");
  },

  "the D-pad walks the list": async (game, assert) => {
    await game.frames(2);
    game.ui.press("Row 1");
    await game.frames(1);
    game.ui.nav("down");
    await game.frames(2);
    const second = all(game.ui.tree()).find((n) => n.kind === "Text" && n.text === "Row 2");
    assert.ok(second, "row 2 is shown");
  },

  // (game.ui is the fake game's: the real game's runner skips this one)
  "the mouse wheel scrolls the list": { fake: true, run: async (game, assert) => {
    await game.frames(2);
    const list = game.ui.find({ kind: "List" });
    const offset = () => game.ui.scroll(list).offset;
    game.ui.wheel("Row 1", 3);   // three notches down, over a row of it
    await game.frames(30);       // (the next frame takes it, then each notch glides)
    assert.ok(Math.abs(offset() - 300) < 1, `three notches: ${offset()} px`);
    assert.ok(all(game.ui.tree()).some((n) => n.text === "Row 9"), "the rows further down are rendered");
    game.ui.wheel(null, -3);     // back up, where the pointer is
    await game.frames(30);
    assert.ok(offset() < 1, `back at the top: ${offset()} px`);
  } },

  "the screen draws": async (game, assert) => {
    await game.frames(2);
    const png = game.ui.snapshot();
    assert.ok(png.length > 8 && png[0] === 0x89 && png[1] === 0x50, "a PNG");
  },
} satisfies Tests;
