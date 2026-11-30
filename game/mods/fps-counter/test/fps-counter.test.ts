// FPS counter's tests, on the fake game (Longshot.exe mod test game/mods/fps-counter): Off draws and asks nothing, each
// level asks the renderer for its detail and draws its lines, the corner and the footer follow the settings, the graph,
// its lines kept in longshot_options.ini under the renderer's old keys, and the script's cost.

import type { FakeGame, FakeStats, Tests, UiDraw } from "longshot/testing";
import log from "longshot/log";
import { baseText, graphTop, lowText, msText, rateGrade, typicalMs } from "../src/counter.ts";

const huds = (game: FakeGame) => game.ui.tree().filter((r) => r.surface === "hud" && !r.closed);
/** The texts the counter's Canvas draws (each once: its shadows dropped). */
function texts(game: FakeGame): string[] {
  const seen = new Set<string>();
  for (const c of game.ui.canvas() as UiDraw[])
    if (c.op === "text")
      seen.add(String(c.text));
  return [...seen];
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
    assert.equal(typicalMs([1, 2, 3, 4, 5, 6, 7, 8, 9, 10]), 10);
    const st = { frameGeneration: true, gameFps: 71.8, frameGenerationBy: "DLSS FG" } as Parameters<typeof baseText>[0];
    assert.equal(baseText(st), "Base 72, DLSS FG");
  },

  "Off by default: nothing drawn, nothing asked": async (game, assert) => {
    game.frameStats(STATS);
    await game.frames(30);
    assert.equal(huds(game).length, 0);
    assert.equal(game.frameStatsAsked.detail, null, "the renderer measures nothing");
  },

  "FPS: the number alone, read a few times a second": async (game, assert) => {
    game.frameStats({ ...STATS, frameGeneration: false, detail: "fps" });
    game.setSetting("fps_counter", 1);
    await game.frames(2);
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

  "frame generation: the game's own rate and who makes the frames": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "fps" });
    game.setSetting("fps_counter", 1);
    await game.frames(2);
    assert.ok(texts(game).includes("Base 72, DLSS FG"));
  },

  "Frame time: and the frame time with its 1% low": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "frameTime" });
    game.setSetting("fps_counter", 2);
    await game.frames(2);
    assert.equal(game.frameStatsAsked.detail, "frameTime");
    const t = texts(game);
    assert.ok(t.includes("13.9 ms") && t.includes("1% low 20.0 ms"), JSON.stringify(t));
  },

  "Graph: a line through the columns and the cap's frame time": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "graph" });
    game.setSetting("fps_counter", 3);
    await game.frames(2);
    assert.equal(game.frameStatsAsked.detail, "graph");
    const ops = game.ui.canvas() as UiDraw[];
    assert.ok(ops.some((o) => o.op === "path"), "the line");
    assert.ok(texts(game).includes("6.9"), "the cap's frame time beside its line");
    assert.ok(!texts(game).includes("Game"), "no legend before the Breakdown");
  },

  "Breakdown: the legend, the render thread, the GPU": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "breakdown" });
    game.setSetting("fps_counter", 4);
    await game.frames(2);
    const t = texts(game);
    for (const want of ["Game", "Waiting on", "Render thread", "Recording", "GPU time", "8.5 ms  61%", "Shaders built", "3"])
      assert.ok(t.includes(want), want + ": " + JSON.stringify(t));
    assert.ok(!t.includes("VRAM"), "the counters are Dev's");
  },

  "Dev: the counters the details page leaves on, and the footer": async (game, assert) => {
    game.frameStats(STATS);
    game.setSetting("fps_counter", 5);
    game.setSetting("draws_line", false);
    await game.frames(2);
    assert.deepEqual(game.frameStatsAsked, { detail: "dev", render: true });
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
    await game.frames(2);
    let t = texts(game);
    for (const want of ["NR time", "1.8 ms", "NR VRAM", "0.42 GB"])
      assert.ok(t.includes(want), want + ": " + JSON.stringify(t));
    assert.ok(t.indexOf("GPU time") < t.indexOf("NR time") && t.indexOf("VRAM") < t.indexOf("NR VRAM"), JSON.stringify(t));
    game.setSetting("vram_line", false);
    await game.frames(2);
    t = texts(game);
    assert.ok(t.includes("NR time") && !t.includes("NR VRAM"), "the VRAM line off: its DLSS 5 line too");
    game.frameStats({ ...STATS, nr: ["1.8 ms", "0.42 GB"], detail: "breakdown" });
    game.setSetting("fps_counter", 4);
    await game.frames(2);
    assert.ok(!texts(game).includes("NR time"), "below Dev: none");
    game.frameStats(STATS);
    game.setSetting("fps_counter", 5);
    game.setSetting("vram_line", true);
    await game.frames(2);
    t = texts(game);
    assert.ok(t.includes("VRAM") && !t.includes("NR time") && !t.includes("NR VRAM"), "DLSS 5 not running: none");
  },

  "the version and hardware at every level, the CPU and GPU lines off": async (game, assert) => {
    game.frameStats({ ...STATS, detail: "fps" });
    game.setSetting("fps_counter", 1);
    game.setSetting("version_and_hardware_at_every_level", true);
    game.setSetting("cpu_and_gpu_lines", false);
    await game.frames(2);
    const t = texts(game);
    assert.ok(t.includes("Longshot v2.0.5") && !t.includes("AMD Ryzen 5 5600X"), JSON.stringify(t));
  },

  "the corner and back to Off": async (game, assert) => {
    game.frameStats(STATS);
    game.setSetting("fps_counter", 2);
    game.setSetting("fps_counter_position", 3);
    await game.frames(2);
    const [hud] = huds(game);
    const box = game.ui.layout({ ...hud.node, mod: hud.mod });
    assert.ok(box.x < 100 && box.y > 540, "bottom left: " + JSON.stringify(box));
    game.setSetting("fps_counter", 0);
    await game.frames(2);
    assert.equal(huds(game).length, 0);
    game.frameStatsAsked;   // (forget the last ask)
    await game.frames(30);
    assert.equal(game.frameStatsAsked.detail, null, "Off asks nothing");
  },

  "no renderer: nothing drawn": async (game, assert) => {
    game.frameStats(null);
    game.setSetting("fps_counter", 1);
    await game.frames(10);
    assert.equal(huds(game).length, 0);
  },

  "well under the script budget at Dev": async (game, assert) => {
    game.frameStats(STATS);
    // (scriptTime is the runtime's own count of the mod's script time each frame, on the OS's thread CPU clock, not
    //  the wall's. The frames it starts drawing in must stay under a callback's 5 ms, the rest under 4. Turned on
    //  SAMPLES times after a warm-up, each sample the most of its first 5 frames and the least sample kept; a steady
    //  frame the median of the last run's 115 after them: a busy PC's slow frame is not the mod's, a real slowdown is
    //  in every sample. Each ceiling is multiplied by game.cpuScale (testing_game/cpu_ref.rs: how much slower this PC
    //  runs a fixed piece of work now than the dev PC did quiet, at least 1), printed in the log line)
    const SAMPLES = 6;
    let first = Infinity, steady = 0;
    for (let k = 0; k <= SAMPLES; k++) {
      game.setSetting("fps_counter", 0);
      await game.frames(2);
      game.setSetting("fps_counter", 5);
      const from = game.scriptTime.frames.length;
      await game.frames(k === SAMPLES ? 120 : 10);
      const frames = (game.scriptTime.frames as number[]).slice(from);
      if (k > 0)
        first = Math.min(first, Math.max(0, ...frames.slice(0, 5)));
      if (k === SAMPLES) {
        const rest = [...frames.slice(5)].sort((a, b) => a - b);
        steady = rest.length ? rest[rest.length >> 1] : 0;
      }
    }
    const cpuScale = game.cpuScale;   // (measured now, beside the samples: one value for every ceiling)
    log.info(`fps-counter cost: first ${first.toFixed(2)} ms at most, the least of ${SAMPLES} (ceiling 5); steady `
      + `${steady.toFixed(2)} ms (median) (ceiling 4); each ceiling x${cpuScale.toFixed(2)} (cpuScale)`);
    assert.ok(first < 5 * cpuScale, `its first frames at Dev: ${first} ms at most (x${cpuScale.toFixed(2)})`);
    assert.ok(steady < 4 * cpuScale, `a frame at Dev after them: ${steady} ms at most (x${cpuScale.toFixed(2)})`);
  },
} satisfies Tests;
