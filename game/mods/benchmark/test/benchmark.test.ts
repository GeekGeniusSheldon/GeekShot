// Benchmark's tests, on the fake game (Longshot.exe mod test game/mods/benchmark): the numbers a stretch of frames
// gives, the script's steps, the presets the row names, the results' line, and a player's game: no run, the rows'
// no window without results.

import type { Tests } from "longshot/testing";
import { HITCH_MS, STALL_MS, areaResult, areaRows, metrics, missingFrames, routeFailure, routeFrames, settledSince, stalled, totalResult, coversSteps, sceneTries, buildResults } from "../src/measure.ts";
import type { RouteMark } from "../src/measure.ts";
import { asText, badgeText, details, showStopped, shown } from "../src/results.tsx";
import { keepStopped, takeStopped } from "../src/run.ts";
import { AREAS, BENCHMARK_VERSION, MEASURED_S, PRESETS, STEPS, presetOf, stepAt } from "../src/script.ts";

const texts = (game: { logs: { text: string }[] }) => game.logs.map((l) => l.text);

export default {
  "a stretch's numbers": (_game, assert) => {
    const none = metrics([]);
    assert.equal(none.frames, 0);
    assert.equal(none.fps, 0, "no frames: all 0");
    // (100 frames of 10 ms: 100 fps, every low 100)
    const even = metrics(Array(100).fill(10));
    assert.equal(even.fps, 100);
    assert.equal(even.low1, 100);
    assert.equal(even.low01, 100);
    assert.equal(even.p99Ms, 10);
    assert.equal(even.seconds, 1);
    assert.equal(even.hitches, 0);
    // (990 frames of 10 ms and 10 of 100 ms: the 1% low is the slow ones', a hitch each)
    const ms = [...Array(990).fill(10), ...Array(10).fill(100)];
    const m = metrics(ms);
    assert.equal(m.frames, 1000);
    assert.equal(m.fps, Math.round(1000 * 1000 / (9900 + 1000) * 10) / 10);
    assert.equal(m.low1, 10, "the slowest 1%: 10 frames of 100 ms");
    assert.equal(m.low01, 10, "the slowest 0.1%: one frame, at the least");
    assert.equal(m.p99Ms, 10, "the 99th percentile: the last of the fast ones");
    assert.equal(m.maxMs, 100);
    assert.equal(m.hitches, 10);
    assert.equal(metrics([0, -1, NaN, 20]).frames, 1, "no time, or none at all, is no frame");
  },

  "a hitch is long and much longer than the usual frame": (_game, assert) => {
    // (at 20 fps a 60 ms frame is not three times the usual one)
    assert.equal(metrics([...Array(50).fill(50), 60]).hitches, 0);
    assert.equal(metrics([...Array(50).fill(5), HITCH_MS - 1]).hitches, 0, "under 50 ms: none");
    assert.equal(metrics([...Array(50).fill(5), HITCH_MS + 1]).hitches, 1);
  },

  "the median of an even count is the two middle frames' mean": (_game, assert) => {
    // (median 30, not 20: 85 ms is under 3 x 30 = 90, no hitch)
    assert.equal(metrics([10, 20, 40, 85]).hitches, 0);
    assert.equal(metrics([10, 20, 40, 95]).hitches, 1, "over 90 ms: a hitch");
  },

  "a route's frames by their own time": (_game, assert) => {
    const mark = (at: number, counting: boolean, x: number, map = "A"): RouteMark => ({ at, counting, map, pos: [x, 0, 0] });
    // (polls every 100 ms; a map change between 300 and 400 (not counting at 400), back at 500; the route over at 800,
    // frames presented after it, and frames of one batch read late spanning both)
    const marks = [mark(0, true, 0), mark(100, true, 0), mark(200, true, 0), mark(300, true, 1), mark(400, false, 2),
      mark(500, true, 3), mark(600, true, 4), mark(700, true, 5), mark(800, false, 5)];
    const at = [50, 150, 250, 350, 450, 550, 650, 750, 850, 900];
    const r = routeFrames(at, at.map((t) => t / 10), marks);
    assert.deepEqual(r.ms, [5, 15, 25, 55, 65], "the map change's and the finish's intervals and after the end: out");
    // (still until 200; then 1 m every 100 ms: moving over the 250 ms window, from the 200-300 interval on)
    assert.deepEqual(r.moving, [false, false, true, true, true]);
    assert.deepEqual(routeFrames([10], [5], [mark(0, true, 0)]).ms, [], "no poll after it: not yet known, left out");
    assert.deepEqual(r.map, ["A", "A", "A", "A", "A"], "each frame with its map");
    // (a loading zone: A until 200, B from 300; the interval across the change counts for neither)
    const zone = [mark(0, true, 0, "A"), mark(100, true, 0, "A"), mark(200, true, 0, "A"), mark(300, true, 0, "B"),
      mark(400, true, 0, "B")];
    const z = routeFrames([50, 150, 250, 350], [1, 2, 3, 4], zone);
    assert.deepEqual([z.ms, z.map], [[1, 2, 4], ["A", "A", "B"]], "the change's interval out, the rest by map");
  },

  "a route's loads settle before its frames count, and its rows are its maps": (_game, assert) => {
    let calm = settledSince(null, 0, true, "A");
    calm = settledSince(calm, 1000, true, "A");
    assert.equal(calm.at, 0, "in play in one map: still since its start");
    calm = settledSince(calm, 1500, false, "A");
    assert.equal(calm.at, 1500, "out of play (a load): again");
    calm = settledSince(calm, 1600, true, "B");
    assert.equal(calm.at, 1600, "another map: again");
    const byMap = new Map([["ZoraDomain_Child", { ms: [10], moving: [true] }], ["ZoraRiver_Child", { ms: [12], moving: [false] }]]);
    const names: Record<string, string> = { ZoraDomain_Child: "Zora's Domain" };
    assert.deepEqual(areaRows({ name: "Zora", ms: [10, 12], moving: [true, false], byMap }, (m) => names[m] ?? m).map((r) => r.name),
      ["Zora's Domain", "ZoraRiver_Child"], "a row each map, in the order played, named or by its id");
    assert.deepEqual(areaRows({ name: "Market", ms: [1], moving: [false] }, (m) => m).map((r) => r.name), ["Market"]);
  },

  "a route that ended early or diverged does not count": (_game, assert) => {
    const ok = { over: true, clean: true, diverged: false, frame: 3582, end: 3582, corrections: 4, why: "" };
    assert.equal(routeFailure(ok), null);
    assert.ok(routeFailure({ ...ok, over: false })?.includes("did not end"));
    assert.ok(routeFailure({ ...ok, clean: false, frame: 1200 })?.includes("ended early, at frame 1200"));
    assert.ok(routeFailure({ ...ok, clean: false, diverged: true, frame: 900 })?.includes("diverged at frame 900"));
    assert.ok(routeFailure({ ...ok, clean: false, why: "no teleport" })?.includes("given up"));
  },

  "no result with a scene unmeasured in a pass": (_game, assert) => {
    const names = ["Market", "Field", "Zora's Domain"];
    assert.equal(missingFrames([[10, 10, 10], [10, 10, 10]], names), null);
    assert.equal(missingFrames([[10, 10, 10], [10, 0, 10]], names), "Field: no frames measured in pass 2");
    assert.equal(missingFrames([[10, 10]], names), "Zora's Domain: no frames measured in pass 1", "a route left out");
  },

  "an area's still and moving steps apart": (_game, assert) => {
    const r = areaResult({ name: "Market", ms: [10, 10, 20, 20], moving: [false, false, true, true] });
    assert.equal(r.name, "Market");
    assert.equal(r.fps, Math.round(4000 / 60 * 10) / 10);
    assert.equal(r.idle.fps, 100);
    assert.equal(r.moving.fps, 50);
  },

  "a timed scene whose presents stalled counts for nothing": (_game, assert) => {
    const every16 = Array.from({ length: 60 }, (_, i) => 16 * (i + 1));
    assert.ok(!stalled(0, every16, 16 * 60 + 100), "presents all along");
    assert.ok(stalled(0, [...every16, 16 * 60 + STALL_MS + 1], 16 * 61 + STALL_MS + 10), "a gap between two frames");
    assert.ok(stalled(0, every16, 16 * 60 + STALL_MS + 1), "none since, to the poll (the window behind another, paused)");
    assert.ok(stalled(0, [], STALL_MS + 1), "none from the start");
    assert.ok(stalled(5000, [6100], 6200), "the first frame late after the start");
    assert.ok(!stalled(0, [], STALL_MS), "not yet");
  },

  "a retried scene is placed again and runs its steps from the start": async (_game, assert) => {
    const calls: string[] = [];
    let n = 0;
    const got = await sceneTries(3, async () => { calls.push("place"); }, async () => {
      calls.push("steps");
      return ++n < 2 ? null : "whole";
    }, (a) => { calls.push(`again ${a}`); });
    assert.equal(got, "whole");
    assert.deepEqual(calls, ["place", "steps", "again 2", "place", "steps"], "the teleport and settle before every try");
    const none = await sceneTries(2, async () => {}, async () => null, () => {});
    assert.equal(none, null, "no try counted: the run stops");
    // (the kept try covers the whole window: a frame in each of the five steps, both runs forward)
    const every = Array.from({ length: MEASURED_S * 10 }, (_, i) => i / 10);
    assert.ok(coversSteps(every, STEPS.length, stepAt));
    assert.ok(!coversSteps(every.filter((t) => t < 25), STEPS.length, stepAt), "the second run and the end missing");
  },

  "the whole run's still and moving parts": (_game, assert) => {
    const t = totalResult([
      { name: "Market", ms: [10, 10], moving: [false, false] },
      { name: "Field", ms: [20, 20], moving: [true, true] },
    ]);
    assert.equal(t.frames, 4);
    assert.equal(t.idle.fps, 100);
    assert.equal(t.moving.fps, 50);
    assert.ok(!("name" in t), "no name: the row is All");
  },

  "the results are built one row per callback, never all in one": async (_game, assert) => {
    // (the game faults a callback past 50 ms of CPU: a run's rows and total, sorted at once, went past it)
    const frames = (n: number, base: number) => ({ ms: Array.from({ length: n }, (_, i) => base + (i * 7919) % 13), moving: Array.from({ length: n }, (_, i) => i % 3 === 0) });
    // (a pause the test lets through one step at a time; each array notes at which step it is read)
    let released = 0;
    let waiting: (() => void) | null = null;
    const pause = () => new Promise<void>((done) => { waiting = done; });
    const reads = new Map<string, number[]>();
    const watched = (label: string, ms: number[]): number[] => new Proxy(ms, {
      get(target, key, receiver) {
        const at = reads.get(label) ?? [];
        if (!at.includes(released))
          at.push(released);
        reads.set(label, at);
        return Reflect.get(target, key, receiver);
      },
    });
    const flush = async () => { for (let i = 0; i < 10; i++) await Promise.resolve(); };
    const market = frames(6000, 5);
    const field = { a: frames(3000, 6), b: frames(3000, 7) };
    const zora = frames(12000, 4);
    const areas = [
      { name: "Market", ms: watched("Market", market.ms), moving: market.moving },
      { name: "Field", ms: watched("Field", [...field.a.ms, ...field.b.ms]), moving: [...field.a.moving, ...field.b.moving],
        byMap: new Map([["a", { ms: watched("a", field.a.ms), moving: field.a.moving }], ["b", { ms: watched("b", field.b.ms), moving: field.b.moving }]]) },
      { name: "Zora's Domain", ms: watched("Zora", zora.ms), moving: zora.moving },
    ];
    let done = false;
    const run = buildResults(areas, (m) => m.toUpperCase(), pause).then((r) => { done = true; return r; });
    for (let step = 1; step <= 5; step++) {
      await flush();
      assert.ok(!done, `not done before the pause ${step} is let through`);
      released = step;
      waiting!();
    }
    const got = await run;
    // (each row's samples read after its own pause; the total, after the last, reads the areas' own arrays, so a
    // route's per-map arrays only in their rows)
    assert.deepEqual(reads.get("Market"), [1, 5], "Market's row after the first pause");
    assert.deepEqual(reads.get("a"), [2], "the first map's row after the second");
    assert.deepEqual(reads.get("b"), [3], "the second map's row after the third");
    assert.deepEqual(reads.get("Zora"), [4, 5], "Zora's Domain after the fourth");
    assert.deepEqual(reads.get("Field"), [5], "the Field's own arrays only in the total");
    assert.deepEqual(got.areas.map((r) => r.name), ["Market", "A", "B", "Zora's Domain"]);
    assert.equal(got.total.frames, 24000);
  },

  "the script": (_game, assert) => {
    assert.deepEqual(AREAS.map((a) => a.destination), ["Market", "Hyrule Field (Market side)", "Zora's Domain"]);
    assert.deepEqual(AREAS.map((a) => a.route ?? null), [null, null, "zora-domain"], "Zora's Domain by its route");
    assert.deepEqual(STEPS.map((s) => `${s.kind} ${s.seconds}`), ["idle 10", "forward 5", "idle 10", "forward 5", "idle 10"]);
    assert.equal(MEASURED_S, 40);
    assert.equal(stepAt(-0.1), -1);
    assert.equal(stepAt(0), 0);
    assert.equal(stepAt(9.99), 0);
    assert.equal(stepAt(10), 1);
    assert.equal(stepAt(27), 3);
    assert.equal(stepAt(39.9), 4);
    assert.equal(stepAt(40), -1, "past the end");
    assert.equal(stepAt(NaN), -1);
  },

  "the row's presets are the builder's": (_game, assert) => {
    assert.deepEqual([...PRESETS], ["720p", "1080p", "1440p", "4k"]);
    assert.equal(presetOf(0), "", "Your settings");
    assert.equal(presetOf(2), "1080p");
    assert.equal(presetOf(4), "4k");
    assert.equal(presetOf(9), "");
  },

  "the results' line": (_game, assert) => {
    assert.equal(shown(61.25), "61.3");
    assert.equal(shown(null), "-");
    assert.equal(shown(3, true), "3");
    assert.equal(BENCHMARK_VERSION, "0.1", "the same as mod.toml's version (0.1.0)");
    assert.equal(
      JSON.stringify(details({ benchmark: "0.1", version: "v3.3.0", os: "Linux", gpu: "RTX 3090", driver: "580.0", cpu: "Ryzen 9",
        render: "Render 1920x1080", upscale: "", frameGeneration: null, preset: "1080p", passes: 1,
        total: { frames: 9000, seconds: 80 } })),
      JSON.stringify([
        ["Benchmark", "v0.1"], ["Longshot", "v3.3.0 (Linux)"], ["GPU", "RTX 3090 (driver 580.0)"], ["CPU", "Ryzen 9"],
        ["Settings", "preset 1080p"],
        ["Measured", "1 pass, 9000 frames over 80 s"],
      ]),
    );
    assert.equal(details({ preset: "1080p", changed: ["system/crt:crt_filter=1", "HOS_FPS_MAX=60"] })
      .find(([l]) => l === "Settings")![1], "preset 1080p, changed: system/crt:crt_filter=1, HOS_FPS_MAX=60",
      "a changed preset says what changed it");
    assert.equal(
      JSON.stringify(details({ preset: null, passes: 2 })),
      JSON.stringify([["Settings", "your own, uncapped, V-Sync off"], ["Measured", "2 passes, - frames over - s"]]),
    );
    assert.equal(badgeText(null), "Benchmark v0.1");
    assert.equal(badgeText("1080p"), "Benchmark v0.1: 1080p");
    assert.equal(details({ version: "Longshot v4.1.0 dev" })[0]![1], "v4.1.0 dev", "no \"Longshot Longshot\"");
    // (Copy's text: the CLI's table, the same columns)
    const text = asText({ benchmark: "0.1", passes: 1,
      areas: [{ name: "Market", fps: 61.24, low1: 48, low01: 40.1, p99Ms: 19.8, maxMs: 44, hitches: 0,
        idle: { fps: 62 }, moving: { fps: 60 } }],
      total: { frames: 9000, seconds: 80, fps: 70, low1: 45, low01: 39, p99Ms: 21, maxMs: 44, hitches: 2,
        idle: { fps: 72 }, moving: { fps: 66 } } });
    assert.equal(text, [
      "Longshot benchmark results",
      "  Benchmark  v0.1",
      "  Settings   your own, uncapped, V-Sync off",
      "  Measured   1 pass, 9000 frames over 80 s",
      "",
      "Area                        Avg FPS  1% low  0.1% low  p99 ms  Max ms  Hitches  Still FPS  Moving FPS",
      "Market                         61.2    48.0      40.1    19.8    44.0        0       62.0        60.0",
      "All                            70.0    45.0      39.0    21.0    44.0        2       72.0        66.0",
      "",
    ].join("\n"));
  },

  // (the rows' buttons: the fake game presses no button row; a game run checks Run benchmark and Last results)
  "a player's game: no run, no window without results": async (game, assert) => {
    await game.frames(2);
    assert.ok(!texts(game).some((t) => t.startsWith("benchmark: run")), "no run in a player's game");
    const open = game.ui.tree().filter((r) => !r.closed);
    assert.equal(open.length, 0, "no window without results: " + JSON.stringify(open).slice(0, 400));
  },

  "a menu run that stopped is said once in the player's game": async (game, assert) => {
    await game.frames(2);
    assert.equal(takeStopped(), null, "none kept");
    keepStopped("Market: the game stopped drawing");
    assert.equal(takeStopped(), "Market: the game stopped drawing", "kept across the restart");
    assert.equal(takeStopped(), null, "once");
    // (the window mounts; the fake game shows a test's own mounts nowhere, so its look is the game run's to check)
    const w = showStopped("Market: the game stopped drawing");
    assert.ok(w, "the stopped window mounted");
    w.close();
  },
} satisfies Tests;
