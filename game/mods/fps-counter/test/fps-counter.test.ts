// FPS counter's tests, on the fake game (Longshot.exe mod test game/mods/fps-counter): Off draws and asks nothing, each
// level asks the renderer for its detail and draws its lines, the corner and the footer follow the settings, the graph,
// its lines kept in longshot_options.ini under the renderer's old keys, and the script's cost.

import type { Assert, FakeGame, FakeStats, Tests, UiDraw } from "longshot/testing";
import log from "longshot/log";
import { now } from "longshot/time";
import { measure } from "longshot/ui";
import { baseText, lowText, msText, rateGrade, steadyRate, Steady, withText } from "../src/counter.ts";
import { graphTop } from "../src/graph.ts";

/** A bold text's width in the game's menu font, virtual px, as the counter measures it: a style's fontSize is 6 at the
 *  least, so a smaller one (Small at 8K) measured at 6 and scaled. */
const boldWidth = (t: string, size: number, tabular = false): number =>
  measure(t, { fontSize: Math.max(6, size), fontWeight: "bold", font: "game",
    fontVariantNumeric: tabular ? "tabular" : "normal" }).width * size / Math.max(6, size);
/** The right end of "FPS" on the screen, virtual px: where the counter's texts end at a right corner (its Canvas is
 *  wider, its outline's room either side). */
function fpsRight(game: FakeGame): number {
  for (const c of game.ui.findAll({ kind: "Canvas" })) {
    const o = (game.ui.canvas(c) as UiDraw[]).find((k) => k.op === "text" && k.text === "FPS");
    if (o)
      return game.ui.layout(c).x + Number(o.x) + boldWidth("FPS", Number(o.size));
  }
  return NaN;
}
const huds = (game: FakeGame) => game.ui.tree().filter((r) => r.surface === "hud" && !r.closed);
/** Every draw command of the counter's Canvases (its head, graph and body), in order. */
const ops = (game: FakeGame): UiDraw[] =>
  game.ui.findAll({ kind: "Canvas" }).flatMap((c) => game.ui.canvas(c) as UiDraw[]);
/** The texts the counter's Canvases draw, each once. A text with digits is drawn a piece at a time, each digit centred
 *  in a cell as wide as the widest digit (as the old counter's: tabular): the pieces of one, on one line at one size,
 *  each starting where the last ends (or a space after it), joined. */
function texts(game: FakeGame): string[] {
  const width = (t: string, size: number) => measure(t, { fontSize: size, fontWeight: "bold", font: "game" }).width;
  const cells = new Map<number, number>();
  const cell = (size: number) => {
    let w = cells.get(size);
    if (w === undefined)
      cells.set(size, w = Math.max(...[..."0123456789"].map((k) => width(k, size))));
    return w;
  };
  const span = (c: UiDraw): [number, number] => {
    const t = String(c.text), size = Number(c.size), x = Number(c.x);
    if (/^[0-9]$/.test(t) && c.align === "center")
      return [x - cell(size) / 2, x + cell(size) / 2];
    const w = width(t, size);
    return c.align === "end" ? [x - w, x] : c.align === "center" ? [x - w / 2, x + w / 2] : [x, x + w];
  };
  const seen = new Set<string>();
  let line = "", last: UiDraw | null = null, end = 0;
  for (const c of ops(game)) {
    if (c.op !== "text")
      continue;
    const [a, b] = span(c), size = Number(c.size);
    const gap = a - end, space = width(" ", size);
    if (last && c.y === last.y && c.size === last.size && (Math.abs(gap) < 0.5 || Math.abs(gap - space) < 0.5))
      line += (Math.abs(gap) < 0.5 ? "" : " ") + String(c.text);
    else {
      if (line)
        seen.add(line);
      line = String(c.text);
    }
    last = c;
    end = b;
  }
  if (line)
    seen.add(line);
  return [...seen];
}

/** The number's text size as drawn (virtual px), and the counter's place at the top right: `margin` from the top and
 *  from the right edge of a screen `screenW` virtual px wide. */
function assertSize(game: FakeGame, assert: Assert, size: number, margin: number,
  screenW: number, what: string): void {
  const digit = ops(game).find((c) => c.op === "text" && /^[0-9]$/.test(String(c.text)) && c.align === "center");
  assert.ok(digit !== undefined, what + ": the number drawn");
  assert.ok(Math.abs(Number(digit!.size) - size) < 0.05, `${what}: the number at ${digit!.size}, not ${size.toFixed(2)}`);
  // (in the game's menu font, the old counter's)
  assert.ok(ops(game).filter((c) => c.op === "text").every((c) => c.font === "game"), what + ": every text in the game's font");
  // (where it is on the screen: "FPS" ending the margin from the screen's right edge; the number's line its size
  //  x 0.15 over the margin, where a Canvas text's 1.3 line puts the glyphs where the old counter's 1.0 line had them)
  const head = game.ui.findAll({ kind: "Canvas" }).find((c) => (game.ui.canvas(c) as UiDraw[]).some((o) => o === digit
    || (o.op === "text" && o.text === digit!.text && o.y === digit!.y)))!;
  const box = game.ui.layout(head.id);
  const line = box.y + Number(digit!.y);
  assert.ok(Math.abs(line - (margin - 0.15 * size)) < 0.5, `${what}: the number's line at ${line}, not ${margin} - 0.15 em`);
  const right = fpsRight(game);
  assert.ok(Math.abs(screenW - right - margin) < 0.5, `${what}: ${screenW - right} from the right edge, not ${margin}`);
  // (its line wholly in its Canvas: nothing of it cut at the top)
  assert.ok(Number(digit!.y) >= 0, `${what}: the number's line at ${digit!.y}, over its Canvas's top`);
}

const STATS: FakeStats = {
  detail: "dev", fps: 143.6, gameFps: 71.8, frameGeneration: true, frameGenerationBy: "DLSS FG", targetMs: 1000 / 144,
  frameMs: 13.9, lowFps: 50, parts: [6, 2, 0.5, 4, 0.25, 0.75, 0.4], renderThread: [3, 1, 9.9], gpuMs: 8.5,
  shadersBuilt: 3, drawsLeftOut: 0, scroll: 0.5,
  columns: Array.from({ length: 64 }, (_, i) => ({ ms: i % 2 ? 7 : 0, id: i + 1, parts: [4, 1, 0, 2, 0, 0, 0],
    renderThread: [2, 1, 4], marked: i === 63 })),
  dev: ["5.2 of 7.8 GB", "1843, 2.1 GB", "2481", "120", "40", "0", "12.3 MB/s", "2190", "0.10 ms", "0.40 ms", "1.5 MB"],
  vramOver: false, version: "Longshot v2.0.5", cpu: "AMD Ryzen 5 5600X", gpu: "NVIDIA GeForce RTX 3090",
  driver: "NVIDIA 580.0", render: ["Render 2560x1440", "DLSS Quality, DLAA"],
};

export default {
  "the words and numbers": async (_game, assert) => {
    assert.equal(msText(16.66), "16.7 ms");
    assert.equal(msText(120.4), "120 ms");
    assert.equal(lowText(25), "1% low 40.0 ms");
    assert.equal(lowText(0), "1% low -");
    assert.equal(rateGrade(140, 1000 / 144), 0);
    assert.equal(rateGrade(100, 1000 / 144), 1);
    assert.equal(rateGrade(30, 0), 2, "Uncapped: against 60");
    assert.equal(graphTop(1000 / 60, 10), 2000 / 60);
    assert.equal(graphTop(0, 30), 64);
    const st = { frameGeneration: true, gameFps: 71.8, frameGenerationBy: "DLSS FG" } as Parameters<typeof baseText>[0];
    assert.equal(baseText(st), "Base 72, DLSS FG");
    assert.equal(withText({ frameGeneration: true, frameGenerationWith: "MFG Unlocker" }), "(MFG Unlocker)");
    assert.equal(withText({ frameGeneration: true, frameGenerationWith: undefined }), "");
    assert.equal(withText({ frameGeneration: false, frameGenerationWith: "MFG Unlocker" }), "", "frame generation off");
  },

  "the number holds on the edge between two, and follows a real change at once": async (_game, assert) => {
    assert.equal(steadyRate(0, 143.6), 144, "the first reading: rounded");
    assert.equal(steadyRate(144, 143.4), 144, "143.4 after 144: held, not 143");
    assert.equal(steadyRate(144, 143.6), 144);
    assert.equal(steadyRate(144, 143.2), 143, "past the hold: moves");
    assert.equal(steadyRate(60, 59.9), 60);
    assert.equal(steadyRate(60, 45.2), 45, "a drop shows at once");
    assert.equal(steadyRate(60, 0), 0, "no rate");
    const k = new Steady();
    const shown = [143.5, 143.4, 143.6, 143.5, 143.45, 143.55].map((r) => k.rate(r));
    assert.deepEqual(shown, [144, 144, 144, 144, 144, 144], "a rate on the edge: one number, no flicker");
  },

  "Off by default: nothing drawn, nothing asked": async (game, assert) => {
    game.frameStats(STATS);
    await game.frames(30);
    assert.equal(huds(game).length, 0);
    assert.equal(game.frameStatsAsked.detail, null, "the renderer measures nothing");
  },

  "FPS: the number alone, read a few times a second, outlined": async (game, assert) => {
    game.frameStats({ ...STATS, frameGeneration: false, detail: "fps" });
    game.setSetting("fps_counter", 1);
    await game.frames(16);
    assert.equal(game.optionsLine("fps_counter"), "1", "kept as fps_counter= in longshot_options.ini");
    assert.equal(huds(game).length, 1);
    assert.deepEqual(game.frameStatsAsked, { detail: "fps", render: false });
    const t = texts(game);
    assert.ok(t.includes("144") && t.includes("FPS"), JSON.stringify(t));
    assert.ok(!t.some((x) => x.endsWith(" ms")), "no frame time at FPS");
    // (four readings a second, not one a frame)
    const before = game.scriptTime.frames.filter((ms) => ms > 0).length;
    await game.frames(60);
    const busy = game.scriptTime.frames.filter((ms) => ms > 0).length - before;
    assert.ok(busy <= 8, "ran in " + busy + " of 60 frames");
  },

  "the old counter's size at 1080p: Auto, and Small, Medium and Large in fixed pixels, its margin":
    async (game, assert) => {
      // (the renderer's counter before the mod API, d984fd704^ gpu/vk/vk_menu.cpp fps_scale and vk_ui.h unit: pixels a
      //  point, Auto h / 720 x 0.78, 0.9 or 1.2 by the Menu size, Small, Medium and Large 1, 1.5 and 2 at most h / 720 x
      //  1.3; the number 28 points, drawn at 28 (the game's menu font then, Atkinson now: the
      //  closest the two come); the
      //  margin 2.5% of the height, 5% at the Large menu size. The fake game's screen is 1920 x 1080: a virtual px a
      //  pixel)
      game.frameStats({ ...STATS, frameGeneration: false, detail: "fps" });
      game.setSetting("fps_counter", 1);
      const want = (px: number) => 28 * px;
      for (const [size, px, what] of [[0, 1.35, "Auto"], [1, 1, "Small"], [2, 1.5, "Medium"],
        [3, 1.95, "Large (at most 1.3 a 720th of the height)"]] as const) {
        game.setSetting("fps_counter_size", size);
        await game.frames(16);
        assertSize(game, assert, want(px), 27, 1920, what);
      }
    },

  "Auto follows the Menu size, as the old counter did; Small, Medium and Large do not": async (game, assert) => {
    // (the Interface mod's Menu size, read through mod.toml's "reads": the unit 0.78, 0.9 or 1.2 a 720th of the height,
    //  the margin 5% of it at Large)
    const menu = game.systemMod("interface");
    game.frameStats({ ...STATS, frameGeneration: false, detail: "fps" });
    game.setSetting("fps_counter", 1);
    const want = (px: number) => 28 * px;
    for (const [size, menuSize, px, margin, what] of [[0, 2, 1.8, 54, "Auto, Large menu"],
      [0, 0, 1.17, 27, "Auto, Small menu"], [2, 2, 1.5, 54, "Medium, Large menu"], [0, 1, 1.35, 27, "Auto, Medium menu"]
    ] as const) {
      menu.setSetting("menu_size", menuSize);
      game.setSetting("fps_counter_size", size);
      await game.frames(16);
      assertSize(game, assert, want(px), margin, 1920, what);
    }
  },

  "Small at 8K: its frame time line a quarter as wide in virtual px as at 1080p, the same in pixels": async (game,
    assert) => {
    // (texts under a style's least fontSize, 6: measured at 6 and scaled, not at the default size, which spread a
    //  text's digits and pushed its values over the names)
    game.frameStats({ ...STATS, frameGeneration: false, detail: "frameTime" });
    game.setSetting("fps_counter", 2);
    game.setSetting("fps_counter_size", 1);
    const span = () => {
      const ms = ops(game).find((c) => c.op === "text" && String(c.text).endsWith("ms"))!;
      const xs = ops(game).filter((c) => c.op === "text" && c.y === ms.y && c.size === ms.size).map((c) => Number(c.x));
      return Math.max(...xs) - Math.min(...xs);
    };
    await game.frames(16);
    const at1080 = span();
    game.ui.host("system/fps-counter", "settings", { width: 7680, height: 4320 });
    await game.frames(16);
    const at8k = span();
    game.ui.host(null);
    assert.ok(at1080 > 20 && Math.abs(at8k - at1080 / 4) < at1080 / 40, `1080p ${at1080}, 8K ${at8k} (a quarter: ${at1080 / 4})`);
  },

  "the old counter's size at 720p, 4K and 8K: Small, Medium and Large keep their pixels, Auto grows with the window":
    async (game, assert) => {
      game.frameStats({ ...STATS, frameGeneration: false, detail: "fps" });
      game.setSetting("fps_counter", 1);
      const want = (px: number, scale: number) => 28 * px / scale;
      for (const [w, h, scale] of [[1280, 720, 2 / 3], [3840, 2160, 2], [7680, 4320, 4]] as const) {
        // (the fake game's window that size: a page hosted in it, then none)
        game.ui.host("system/fps-counter", "settings", { width: w, height: h });
        for (const [size, px] of [[0, h / 720 * 0.9], [1, Math.min(1, h / 720 * 1.3)], [2, Math.min(1.5, h / 720 * 1.3)],
          [3, Math.min(2, h / 720 * 1.3)]] as const) {
          game.setSetting("fps_counter_size", size);
          await game.frames(16);
          assertSize(game, assert, want(px, scale), Math.round(h * 0.025 / scale), w / scale, `${h}p, size ${size}`);
          // (Small's "FPS", 13 points, is 13 pixels whatever the window: 3.25 virtual px at 8K, none held larger)
          if (size === 1) {
            const fps = ops(game).find((c) => c.op === "text" && c.text === "FPS")!;
            assert.ok(Math.abs(Number(fps.size) - 13 / scale) < 0.01, `${h}p, Small: "FPS" at ${fps.size}`);
          }
        }
      }
    },

  "while the Insert menu is open: at the top right under its banner, the number and frame time at most": async (game,
    assert) => {
    // (the old counter's, vk_menu.cpp draw_fps under_banner: corner 0, the level Frame time at most, its top the banner's
    //  height and 10 points; at 1080p and the Medium menu size the banner is max(52, 27 / 1.35 + 36) units of 1.35 px:
    //  76 px, and 10 points 13.5)
    game.frameStats({ ...STATS, detail: "breakdown" });
    game.setSetting("fps_counter", 4);
    game.setSetting("fps_counter_position", 3);
    await game.frames(16);
    assert.equal(game.frameStatsAsked.detail, "breakdown");
    game.menu.open(true);
    await game.frames(16);
    assert.equal(game.frameStatsAsked.detail, "frameTime", "the frame time at most");
    const t = texts(game);
    assert.ok(t.includes("13.9 ms") && !t.includes("Game"), JSON.stringify(t));
    const digit = ops(game).find((c) => c.op === "text" && /^[0-9]$/.test(String(c.text)) && c.align === "center")!;
    const head = game.ui.findAll({ kind: "Canvas" })
      .find((c) => (game.ui.canvas(c) as UiDraw[]).some((o) => o.op === "text" && o.y === digit.y))!;
    const box = game.ui.layout(head.id), size = 28 * 1.35;
    assert.ok(Math.abs(1920 - fpsRight(game) - 27) < 0.5, `at the right: ${1920 - fpsRight(game)} from it`);
    const line = box.y + Number(digit.y);
    assert.ok(Math.abs(line - (76 + 13.5 - 0.15 * size)) < 1, `under the banner: the number's line at ${line}`);
    // (the window resized while the menu is open: 1280x1024, 2/3 of a pixel a virtual px; the unit 1024 / 720 x 0.9 =
    //  1.28 px, the banner max(52, 25.6 / 1.28 + 36) units: 72 px, 108 virtual px, and 10 points 19.2; the margin 38)
    game.ui.host("system/fps-counter", "settings", { width: 1280, height: 1024 });
    await game.frames(16);
    {
      const d = ops(game).find((c) => c.op === "text" && /^[0-9]$/.test(String(c.text)) && c.align === "center")!;
      const h = game.ui.findAll({ kind: "Canvas" })
        .find((c) => (game.ui.canvas(c) as UiDraw[]).some((o) => o.op === "text" && o.y === d.y))!;
      const b = game.ui.layout(h.id), s = 1024 / 720 * 0.9 * 1.5, at = b.y + Number(d.y);
      assert.ok(Math.abs(at - (108 + 10 * s - 0.15 * 28 * s)) < 1, `resized: the number's line at ${at}`);
      assert.ok(Math.abs(1920 - fpsRight(game) - 38) < 1, `resized: ${1920 - fpsRight(game)} from the right`);
    }
    game.ui.host(null);
    game.menu.open(false);
    await game.frames(16);
    assert.equal(game.frameStatsAsked.detail, "breakdown", "shut: as it was");
    const back = game.ui.layout(huds(game)[0].node.id);
    assert.ok(back.x < 100 && back.y + back.height > 1000, `back at the bottom left: ${JSON.stringify(back)}`);
  },

  "every text whole in its Canvas, its outline too: each level, corner and size, the widest frame times, any window":
    { timeout: 8000, run: async (game: FakeGame, assert: Assert) => {
      // (a player's screenshot at Frame time, top right: "16.7 ms  1% low 17.6 ms" wider than the column planned for it,
      //  its first digit cut at the Canvas's left; "FPS" and "ms" ending on its right edge, their outlines cut there.
      //  A Canvas cuts what passes its edges: each text's box, as the game measures it, and its outline's step either
      //  side (shadowWidth; none given: a 28th of the size) within its Canvas. 720p to 8K, and 21:9)
      const cellOf = (size: number) => Math.max(...[..."0123456789"].map((k) => boldWidth(k, size)));
      const cut = (where: string): string[] => {
        const out: string[] = [];
        for (const c of game.ui.findAll({ kind: "Canvas" })) {
          const box = game.ui.layout(c);
          for (const o of game.ui.canvas(c) as UiDraw[]) {
            if (o.op !== "text")
              continue;
            const t = String(o.text), size = Number(o.size), x = Number(o.x);
            const step = o.shadow ? (typeof o.shadowWidth === "number" ? o.shadowWidth : Math.max(1, size / 28)) : 0;
            const w = /^[0-9]$/.test(t) && o.align === "center" && !o.tabular ? cellOf(size)
              : boldWidth(t, size, o.tabular === true);
            const a = o.align === "end" ? x - w : o.align === "center" ? x - w / 2 : x;
            if (a - step < -0.01 || a + w + step > box.width + 0.01)
              out.push(`${where}: "${t}" from ${(a - step).toFixed(1)} to ${(a + w + step).toFixed(1)} in a Canvas `
                + `${box.width.toFixed(1)} wide`);
          }
        }
        return out;
      };
      const bad: string[] = [];
      // (the player's frame, two-digit frame times with a three-digit rate, and a hitch: a loading stall's 1250 ms frame,
      //  a 2 s one in the last 10 s)
      const frames = [{ fps: 60, frameMs: 16.7, lowFps: 1000 / 17.6 }, { fps: 143.6, frameMs: 99.9, lowFps: 10.01 },
        { fps: 0.8, frameMs: 1250, lowFps: 0.5 }];
      const screens = [[1920, 1080], [1280, 720], [3840, 2160], [7680, 4320], [3440, 1440]] as const;
      for (const [w, h] of screens) {
        if (w !== 1920)
          game.ui.host("system/fps-counter", "settings", { width: w, height: h });
        for (const level of w === 1920 ? [1, 2, 3, 4, 5] : [1, 2, 3])
          for (const f of frames)
            for (let corner = 0; corner < 4; corner++)
              for (let size = 0; size < 4; size++) {
                game.frameStats({ ...STATS, ...f, frameGeneration: level !== 2, detail: "dev" });
                game.setSetting("fps_counter", level);
                game.setSetting("fps_counter_position", corner);
                game.setSetting("fps_counter_size", size);
                await game.frames(6);
                bad.push(...cut(`${w}x${h} level ${level} corner ${corner} size ${size} ${f.frameMs} ms`));
              }
      }
      game.ui.host(null);
      assert.ok(bad.length === 0, `${bad.length} texts cut, the first: ${bad.slice(0, 6).join("; ")}`);
    } },

  "frame generation: the game's own rate and who makes the frames": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "fps" });
    game.setSetting("fps_counter", 1);
    await game.frames(16);
    assert.ok(texts(game).includes("Base 72, DLSS FG"));
    assert.ok(!texts(game).includes("(MFG Unlocker)"), "DLSS FG on its own: no line under it");
  },

  "frame generation through MFG Unlocker: a line of its own under who makes the frames": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "fps", frameGenerationWith: "MFG Unlocker" });
    game.setSetting("fps_counter", 1);
    await game.frames(16);
    const lines = game.ui.findAll({ kind: "Canvas" }).flatMap((c) => game.ui.canvas(c) as UiDraw[]);
    const at = (text: string) => lines.find((l) => l.text === text);
    const by = at("Base 72, DLSS FG"), via = at("(MFG Unlocker)");
    assert.ok(by && via, "both lines drawn");
    assert.ok(Number(via!.y) > Number(by!.y), "under the frame generation line");
    assert.equal(via!.align, by!.align, "at the same edge");
    game.frameStats({ ...STATS, detail: "fps", frameGeneration: false, frameGenerationWith: "MFG Unlocker" });
    await game.frames(16);
    assert.ok(!texts(game).includes("(MFG Unlocker)"), "with frame generation off, no line");
  },

  "Frame time: and the frame time with its 1% low": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "frameTime" });
    game.setSetting("fps_counter", 2);
    await game.frames(16);
    assert.equal(game.frameStatsAsked.detail, "frameTime");
    const t = texts(game);
    assert.ok(t.includes("13.9 ms") && t.includes("1% low 20.0 ms"), JSON.stringify(t));
  },

  "Graph: a line through the columns and the cap's frame time": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "graph" });
    game.setSetting("fps_counter", 3);
    await game.frames(16);
    assert.equal(game.frameStatsAsked.detail, "graph");
    const drawn = ops(game);
    const paths = drawn.filter((o) => o.op === "path");
    assert.ok(paths.some((o) => o.stroke && !o.closed), "the line");
    assert.ok(paths.some((o) => o.fill && o.fillTo), "the area under it, fading to the floor");
    assert.ok(drawn.filter((o) => o.op === "text").every((o) => o.shadow), "every text outlined");
    assert.ok(!drawn.some((o) => o.op === "rect" && o.radius), "no plate, no well");
    assert.ok(texts(game).includes("6.9"), "the cap's frame time beside its line");
    assert.ok(!texts(game).includes("Game"), "no legend before the Breakdown");
  },

  "Breakdown: the legend, the render thread, the GPU": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "breakdown" });
    game.setSetting("fps_counter", 4);
    await game.frames(16);
    const t = texts(game);
    for (const want of ["Game", "Waiting on", "Render thread", "Recording", "GPU time", "8.5 ms  61%", "Shaders built", "3"])
      assert.ok(t.includes(want), want + ": " + JSON.stringify(t));
    assert.ok(!t.includes("VRAM"), "the counters are Dev's");
  },

  "Dev: the counters the details page leaves on, and the footer": async (game, assert) => {
    game.frameStats(STATS);
    game.setSetting("fps_counter", 5);
    game.setSetting("draws_line", false);
    // (the whole detail at the texts' readings, four a second; the graph's between them)
    const asked = new Set<string>();
    for (let f = 0; f < 20; f++) {
      await game.frames(1);
      asked.add(JSON.stringify(game.frameStatsAsked));
    }
    assert.ok(asked.has(JSON.stringify({ detail: "dev", render: true })), [...asked].join(" "));
    const t = texts(game);
    for (const want of ["VRAM", "5.2 of 7.8 GB", "Write-backs", "Longshot v2.0.5", "NVIDIA GeForce RTX 3090",
      "Render 2560x1440"])
      assert.ok(t.includes(want), want + ": " + JSON.stringify(t));
    assert.ok(!t.includes("2481"), "the Draws line turned off");
    assert.equal(game.optionsLine("draws_line"), "0");
  },

  "Dev with DLSS 5 running: NR time under GPU time, NR VRAM under the VRAM line; none without it": async (game, assert) => {
    game.frameStats({ ...STATS, nr: ["1.8 ms", "0.42 GB"] });
    game.setSetting("fps_counter", 5);
    await game.frames(16);
    let t = texts(game);
    for (const want of ["NR time", "1.8 ms", "NR VRAM", "0.42 GB"])
      assert.ok(t.includes(want), want + ": " + JSON.stringify(t));
    assert.ok(t.indexOf("GPU time") < t.indexOf("NR time") && t.indexOf("VRAM") < t.indexOf("NR VRAM"), JSON.stringify(t));
    game.setSetting("vram_line", false);
    await game.frames(16);
    t = texts(game);
    assert.ok(t.includes("NR time") && !t.includes("NR VRAM"), "the VRAM line off: its DLSS 5 line too");
    game.frameStats({ ...STATS, nr: ["1.8 ms", "0.42 GB"], detail: "breakdown" });
    game.setSetting("fps_counter", 4);
    await game.frames(16);
    assert.ok(!texts(game).includes("NR time"), "below Dev: none");
    game.frameStats(STATS);
    game.setSetting("fps_counter", 5);
    game.setSetting("vram_line", true);
    await game.frames(16);
    t = texts(game);
    assert.ok(t.includes("VRAM") && !t.includes("NR time") && !t.includes("NR VRAM"), "DLSS 5 not running: none");
  },

  "the version and hardware at every level, the CPU and GPU lines off": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "fps" });
    game.setSetting("fps_counter", 1);
    game.setSetting("version_and_hardware_at_every_level", true);
    game.setSetting("cpu_and_gpu_lines", false);
    await game.frames(16);
    const t = texts(game);
    assert.ok(t.includes("Longshot v2.0.5") && !t.includes("AMD Ryzen 5 5600X"), JSON.stringify(t));
  },

  "the corner and back to Off": async (game, assert) => {
    game.frameStats(STATS);
    game.setSetting("fps_counter", 2);
    game.setSetting("fps_counter_position", 3);
    await game.frames(16);
    const [hud] = huds(game);
    const box = game.ui.layout({ ...hud.node, mod: hud.mod });
    assert.ok(box.x < 100 && box.y > 540, "bottom left: " + JSON.stringify(box));
    game.setSetting("fps_counter", 0);
    await game.frames(16);
    assert.equal(huds(game).length, 0);
    game.frameStatsAsked;   // (forget the last ask)
    await game.frames(30);
    assert.equal(game.frameStatsAsked.detail, null, "Off asks nothing");
  },

  "it stays while the game hides its own HUD (cutscenes, movies)": async (game, assert) => {
    game.frameStats(STATS);
    game.setSetting("fps_counter", 1);
    await game.frames(16);
    const [hud] = huds(game);
    assert.equal((hud as { hideWithGame?: boolean }).hideWithGame, false);
  },

  "no renderer: nothing drawn": async (game, assert) => {
    game.frameStats(null);
    game.setSetting("fps_counter", 1);
    await game.frames(10);
    assert.equal(huds(game).length, 0);
  },

  "the strip slides at one speed across its whole width, its ends too, through every redraw": async (game, assert) => {
    // (each frame the renderer's columns on the slot grid of the present clock; the line's points' screen x sampled:
    //  every point a whole number of columns from one origin moving a column's width a slot, the ends covered)
    const SLOT = 62.5;
    const feed = () => {
      const t = now(), slot = Math.floor(t / SLOT);
      game.frameStats({ ...STATS, detail: "graph", slotAt: slot * SLOT, scroll: (t - slot * SLOT) / SLOT,
        columns: Array.from({ length: 64 }, (_, i) => ({ ms: 6 + ((slot - 63 + i) % 3), id: slot - 63 + i + 1,
          parts: [4, 1, 0, 2, 0, 0, 0], renderThread: [2, 1, 4], marked: false })) });
    };
    game.setSetting("fps_counter", 3);
    for (let f = 0; f < 40; f++) {
      feed();
      await game.frames(1);
    }
    let checked = 0, origin = NaN;
    for (let f = 0; f < 90; f++) {
      feed();
      await game.frames(1);
      const t = now();
      for (const canvas of game.ui.findAll({ kind: "Canvas" }) as any[]) {
        const box = canvas.parent;
        if (!box)
          continue;
        const line = (game.ui.canvas(canvas) as UiDraw[]).find((o: any) => o.op === "path" && Array.isArray(o.stroke) && o.stroke[1] > 0.8) as any;   // (the green line, linear light)
        if (!line)
          continue;
        const at = game.ui.layout(canvas), shift = game.ui.look(box).translate[0];
        const xs: number[] = (line.points as number[][]).map((q) => at.x + shift + q[0]);
        const cw = xs[1] - xs[0], gw = cw * 64, v = cw / SLOT;   // (its columns' width: the canvas's laid out whole)
        const bx = { x: at.x + cw };   // (the clipped box: the strip starts a column left of it)
        // (the origin: where a column's centre would be at the clock's zero, by the same slide; one for all frames)
        const o = ((xs[0] + v * t) % cw + cw) % cw;
        if (Number.isNaN(origin))
          origin = o;
        const d = Math.min(Math.abs(o - origin), cw - Math.abs(o - origin));
        assert.ok(d < 0.05, `frame ${f}: the strip ${d.toFixed(3)} px off its one slide`);
        for (let k = 1; k < xs.length; k++)
          assert.ok(Math.abs(xs[k] - xs[k - 1] - cw) < 0.01, `frame ${f}: a column's width between points`);
        assert.ok(xs[0] <= bx.x + cw / 2 + 0.05, `frame ${f}: the tail reaches the left edge (${(xs[0] - bx.x).toFixed(2)})`);
        assert.ok(xs[xs.length - 1] >= bx.x + gw - cw / 2 - 0.05, `frame ${f}: the head reaches the right edge (${(xs[xs.length - 1] - bx.x - gw).toFixed(2)} of ${cw}, ${xs.length} points, t ${(t % SLOT).toFixed(1)})`);
        checked++;
      }
    }
    assert.ok(checked >= 80, "the line sampled every frame: " + checked);
    assert.deepEqual(game.faults, []);
  },

  "the graph's columns by their frames' times, readings far apart, stalls: the slide a number in range, no fault":
  async (game, assert) => {
    // (a column's id is its frame's time in ns, an empty column's 0; readings a slot or more apart, and a long stall)
    let at = 0;
    const play = async (frames: number, every: number) => {
      for (let f = 0; f < frames; f++, at += every) {
        const first = Math.floor(at / 4);
        game.frameStats({ ...STATS, scroll: (at % 4) / 4, columns: Array.from({ length: 64 }, (_, i) => ({
          ms: (first + i) % 5 ? 8 : 0, id: (first + i) % 5 ? 1_700_000_000_000_000 + (first + i) * 62_500_000 + 77 : 0,
          parts: [3, 1, 0.5, 1, 0.25, 0.25, 0.5], renderThread: [2, 1, 3], marked: false })) });
        await game.frames(1);
      }
    };
    game.setSetting("fps_counter", 4);
    await play(40, 1);
    await play(40, 7);
    await game.frames(300);
    await play(40, 3);
    assert.deepEqual(game.faults, [], "no fault: every translate a number within the graph");
    for (const n of game.ui.findAll({ kind: "Box" }) as any[]) {
      const x = game.ui.look(n)?.translate?.[0];
      if (typeof x === "number")
        assert.ok(Number.isFinite(x) && Math.abs(x) <= 16384, "a slide a number in range: " + x);
    }
  },

  "every frame well under the script budget: Dev at Large, the most columns, frame generation": async (game, assert) => {
    // (the worst real case: every view's commands at the largest size, the 64 columns all frames with every part and
    //  the render thread's lane, the Dev lines and the footer. scriptTime is the runtime's own count of the mod's
    //  script time each frame, on the OS's thread CPU clock. Every frame, its first drawings and a change of level and
    //  size among them, must stay under 2 ms (a callback may run 5; the real game ran this mod's flush up to 2.5x the
    //  fake game's time, so 2 here is under 5 there), times game.cpuScale (how much slower this PC runs a fixed piece
    //  of work now than the dev PC did quiet, at least 1), read after each run. The least of SAMPLES runs' worst frames,
    //  each over its own run's scale, so a busy PC's slow frame is not the mod's)
    // (the window's size is not the script's: it draws in virtual px, and the game scales its triangles to 3840x2160)
    // (the graph as in play: a column moves on every 4 frames (62.5 ms at 60 fps), the scroll sliding between)
    let at = 0;
    const playing = async (frames: number) => {
      for (let f = 0; f < frames; f++, at++) {
        const first = Math.floor(at / 4);
        game.frameStats({ ...STATS, scroll: (at % 4) / 4, columns: Array.from({ length: 64 }, (_, i) => ({
          ms: 6 + ((first + i) % 7) * (first + i === 70 ? 9 : 1), id: first + i + 1,
          parts: [3, 1, 0.5, 1, 0.25, 0.25, 0.5], renderThread: [2, 1, 3], marked: (first + i) % 9 === 0 })) });
        await game.frames(1);
      }
    };
    await playing(1);
    game.setSetting("fps_counter_size", 3);
    const SAMPLES = 5;
    let worst = Infinity, steady = 0, ratio = Infinity;
    const scales: number[] = [];
    for (let k = 0; k < SAMPLES; k++) {
      game.setSetting("fps_counter", 0);
      await playing(4);
      const from = game.scriptTime.frames.length;
      for (const level of [5, 4, 3, 5]) {   // (each view's first drawings too)
        game.setSetting("fps_counter", level);
        await playing(30);
      }
      await playing(90);
      const frames = (game.scriptTime.frames as number[]).slice(from);
      const most = Math.max(0, ...frames);
      worst = Math.min(worst, most);
      // (each run's worst frame against the scale read just after it: a neighbour busy in one run (a CI runner's other
      //  jobs come and go) scales that run alone, not a quiet one's)
      const scale = game.cpuScale;
      scales.push(scale);
      ratio = Math.min(ratio, most / scale);
      const sorted = [...frames].sort((a, b) => a - b);
      steady = Math.max(steady, sorted[sorted.length >> 1]);
    }
    log.info(`fps-counter cost: the worst frame ${worst.toFixed(2)} ms (the least of ${SAMPLES}; ceiling 2), the median `
      + `frame ${steady.toFixed(2)} ms; the least of the runs' worst frame / cpuScale ${ratio.toFixed(2)} ms (cpuScale `
      + `${scales.map((s) => s.toFixed(2)).join(", ")})`);
    // (a debug build's script engine is several times slower than the release's: the ceiling is the release's cost,
    //  so it holds only in an optimised build; the numbers are logged either way)
    if (game.optimized)
      assert.ok(ratio < 2, `a frame at ${ratio.toFixed(3)} ms scaled (the worst ${worst} ms; cpuScale ${scales.map((s) => s.toFixed(2)).join(", ")})`);
  },
} satisfies Tests;
