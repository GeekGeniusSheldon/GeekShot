// A benchmark run, start to end (`longshot/benchmark` says this start is one): the controller taken from the player,
// a new game started from the title, then each area of the script (script.ts) in every pass: the teleport, the clock
// set to noon, a settling moment, then its measured stretch, Link still or running forward by its steps, every frame
// the renderer presented in it read back (`stats.history`, raw). The results go to `benchmark.finish`, which prints
// them (the builder, `play --benchmark`) or starts the game again for the results window (the menu's button).
//
// The player stops a run with + or - (the controller's, as they hold it, before the benchmark's filter); a stage that
// takes too long stops it too, with why.

import benchmark from "longshot/benchmark";
import game from "longshot/game";
import { pad } from "longshot/input";
import log from "longshot/log";
import player from "longshot/player";
import stats from "longshot/stats";
import storage from "longshot/storage";
import { after, every, now } from "longshot/time";
import world from "longshot/world";
import { STALL_MS, areaResult, areaRows, missingFrames, routeFailure, routeFrames, settledSince, stalled, totalResult, coversSteps, sceneTries } from "./measure.ts";
import type { RouteMark, RouteOutcome } from "./measure.ts";
import type { AreaFrames } from "./measure.ts";
import { showBadge } from "./results.tsx";
import type { Area } from "./script.ts";
import { AREAS, BENCHMARK_VERSION, MAP_NAMES, ROUTE_MAX_S, ROUTE_SETTLE_S, MEASURED_S, SETTLE_S, STEPS, stepAt } from "./script.ts";

/** The run as `benchmark.run()` gives it. */
export interface Run {
  readonly from: "cli" | "menu";
  readonly passes: number;
  readonly preset: string | null;
  /** What changed a preset's own settings (a player's setting, a launch option), as `id:key=value`. */
  readonly conflicts?: readonly string[];
}

/** What the benchmark's filter gives the game this frame. */
const want = { a: false, forward: false };

class Stopped extends Error {}

const sleep = (seconds: number): Promise<void> => new Promise((done) => { after(seconds, done); });

/** Whether Link is in play: a map, no load, no cutscene, no pause. */
function inPlay(): boolean {
  return game.state().mode === "play" && player.state() !== null;
}

/** Waits until `ok` has held for `steady` seconds, `limit` at most; a Stopped saying `what` past it. */
async function settled(ok: () => boolean, steady: number, limit: number, what: string): Promise<void> {
  const end = now() + limit * 1000;
  let since: number | null = null;
  for (;;) {
    const t = now();
    since = ok() ? since ?? t : null;
    if (since !== null && t - since >= steady * 1000)
      return;
    if (t > end)
      throw new Stopped(`${what} after ${limit} s`);
    await sleep(0.1);
  }
}

/** The new game: A pressed now and then (the title, its file, the opening's text) until Link has been in play for two
 *  seconds. */
async function newGame(): Promise<void> {
  const pulse = every(0.4, () => { want.a = !want.a; });
  try {
    await settled(inPlay, 2, 600, "No new game started");
  } finally {
    pulse.off();
    want.a = false;
  }
}

/** Teleports to `destination`, until Link has been in play in its map for two seconds. The game takes one teleport
 *  every 8 s, and none while an event plays: asked again a few times. */
async function travel(destination: string): Promise<void> {
  let why = "";
  for (let tries = 0; tries < 5; tries++) {
    const r = await world.travel(destination);
    if (r.done && r.map) {
      const map = r.map;
      await settled(() => inPlay() && game.state().map === map, 2, 180, `${destination} did not load`);
      return;
    }
    why = r.why ?? "no reason given";
    await settled(inPlay, 1, 60, "Link was not back in play");
    await sleep(9);
  }
  throw new Stopped(`The teleport to ${destination} was refused: ${why}`);
}

/** How near the first try's start Link must be again before a retried scene is timed, in metres. */
const BACK_AT_START_M = 1;

/** Times a timed scene is measured again after its presents stalled before the run stops. */
const STALL_TRIES = 3;

/** A timed area, whole: Link taken to it (the teleport puts him and the camera at its start), noon, the settle, then its
 *  measured stretch with Link moved by the steps, every frame presented kept with whether he moved. A try whose
 *  presents stalled over `STALL_MS` (the window behind another with Pause in background on) or that misses a step
 *  counts for nothing: the whole scene again from the teleport, `STALL_TRIES` tries at most, then the run stops. */
async function timedScene(area: Area, frames: AreaFrames): Promise<void> {
  // (where the first try started; a retry is already in that map, so its teleport counts only once Link is back there:
  //  one the game dropped would otherwise measure from wherever the stalled try left him)
  let start: { x: number; y: number; z: number } | null = null;
  const near = () => {
    const at = player.state()?.position;
    return !!at && !!start && Math.hypot(at.x - start.x, at.y - start.y, at.z - start.z) < BACK_AT_START_M;
  };
  const place = async () => {
    await travel(area.destination);
    if (start)
      await settled(() => inPlay() && near(), 0.5, 30, `${area.name}: Link was not taken back to its start`);
    benchmark.noon();
    await sleep(1 + SETTLE_S);
    await settled(inPlay, 0.5, 60, `${area.name}: Link was not in play`);
    start ??= player.state()?.position ?? null;
  };
  const got = await sceneTries(STALL_TRIES, place, measureOnce, () => {
    log.warn(`benchmark: ${area.name}: the game stopped drawing for over ${STALL_MS / 1000} s: the scene again from its start`);
  });
  if (!got)
    throw new Stopped(`${area.name}: the game stopped drawing for over ${STALL_MS / 1000} s, ${STALL_TRIES} times (was its window in front?)`);
  frames.ms.push(...got.ms);
  frames.moving.push(...got.moving);
}

/** One try of a timed scene's stretch: its frames, or null when its presents stalled. */
async function measureOnce(): Promise<{ ms: number[]; moving: boolean[] } | null> {
  const frames = { ms: [] as number[], moving: [] as boolean[] };
  const ats: number[] = [];
  const start = now();
  const end = start + MEASURED_S * 1000;
  let since = start;
  const take = () => {
    const h = stats.history(since, true);
    if (!h)
      return;

    const at = new Float64Array(h.at), ms = new Float32Array(h.ms);
    for (let i = 0; i < h.count; i++) {
      const t = at[i]!;
      if (t <= since || t > end)
        continue;
      ats.push(t);
      frames.ms.push(ms[i]!);
      frames.moving.push(STEPS[stepAt((t - start) / 1000)]?.kind === "forward");
    }
    since = Math.max(since, h.next);
  };
  try {
    for (let t = now(); t < end; t = now()) {
      const step = STEPS[stepAt((t - start) / 1000)];
      want.forward = step?.kind === "forward";
      take();
      if (stalled(start, ats, t))
        return null;
      await sleep(0.25);
    }
  } finally {
    want.forward = false;
  }
  take();
  const whole = !stalled(start, ats, end) && coversSteps(ats.map((t) => (t - start) / 1000), STEPS.length, stepAt);
  return whole ? frames : null;
}

/** The results' header: what the frames were drawn with. */
function about(run: Run): Record<string, unknown> {
  const f = stats.frame("frameTime", true);
  const sys = stats.system();
  return {
    format: 1,
    benchmark: BENCHMARK_VERSION,
    version: sys?.version ?? null,
    gpu: sys?.gpu ?? null,
    driver: sys?.driver ?? null,
    cpu: sys?.cpu ?? null,
    os: sys?.os ?? null,
    render: f?.renderSize || null,
    upscale: f?.renderUpscale || null,
    frameGeneration: f?.frameGenerationBy ?? null,
    preset: run.preset,
    // (what changed a preset's own settings: a result that says so, never a plain preset label)
    changed: run.conflicts ?? [],
    passes: run.passes,
  };
}

/** Kept results, newest first, at most this many. */
export const KEPT = 10;

/** Keeps `result` for the results window: the newest of the kept; `unseen` (a run the menu asked for) shows it at the
 *  next start. */
export function keep(result: Record<string, unknown>, at: number, unseen: boolean): void {
  const before = storage.global.get("history");
  const list = Array.isArray(before) ? before : [];
  storage.global.set("history", [{ ...result, at }, ...list].slice(0, KEPT));
  if (unseen)
    storage.global.set("unseen", true);
}

/** Why a run the menu asked for stopped, kept for the player's game it starts again: shown once there. */
export function keepStopped(why: string): void {
  storage.global.set("stopped", why.slice(0, 200));
}

/** The stopped reason a menu run left, taken: null when none (or it was shown already). */
export function takeStopped(): string | null {
  const why = storage.global.get("stopped");
  if (typeof why !== "string" || why === "")
    return null;
  storage.global.set("stopped", "");
  return why;
}

/** Ends `run` with `why`: said in the log, kept for the player's game when the menu asked for it, then stopped. */
export function stopRun(run: Run, why: string): void {
  log.warn(`benchmark: ${why}`);
  if (run.from === "menu")
    keepStopped(why);
  benchmark.stop(why.slice(0, 200));
}

/** `benchmark.playback()`'s answer: where the playback is, and as of its end the outcome, kept until the next play. */
interface Playback extends RouteOutcome {
  readonly playing: boolean;
  readonly started: boolean;
  readonly held: boolean;
}

/** The playback now, the one place its answer is read. */
function readPlayback(): Playback {
  const p = benchmark.playback() as unknown as Partial<Playback>;
  return {
    playing: p.playing === true,
    started: p.started === true,
    held: p.held === true,
    over: p.over === true,
    clean: p.clean === true,
    diverged: p.diverged === true,
    frame: p.frame ?? 0,
    end: p.end ?? 0,
    corrections: p.corrections ?? 0,
    why: p.why ?? "",
  };
}

/** Link's position now, or null. */
function where(): readonly [number, number, number] | null {
  const p = player.state()?.position;
  return p ? [p.x, p.y, p.z] : null;
}

/** An area played by its route, at noon: the route takes Link to where it was recorded from (its header's map) and on
 *  through the area, and every frame presented while it plays in one of the area's maps is kept, still or moving by
 *  Link's own movement. Polled about every frame, each poll a mark on the frames' clock (`routeFrames`); the frames are
 *  read through the poll that saw the end. A route that cannot start, ends early or diverges stops the run. */
async function playRoute(area: Area, frames: AreaFrames): Promise<void> {
  benchmark.noon();
  await sleep(1);
  await settled(inPlay, 0.5, 60, `${area.name}: Link was not in play`);
  // (the benchmark's filter stays on, neutral: the recording's pad is given over every filter while it plays, and the
  // player's input reaches nothing before its start or after its end)
  if (!benchmark.play(area.route!))
    throw new Stopped(`${area.name}: its route could not be played`);
  const start = now();
  let since = start;
  const at: number[] = [], ms: number[] = [];
  const marks: RouteMark[] = [];
  const read = () => {
    const h = stats.history(since, true);
    if (!h)
      return;
    const t = new Float64Array(h.at), m = new Float32Array(h.ms);
    for (let i = 0; i < h.count; i++) {
      at.push(t[i]!);
      ms.push(m[i]!);
    }
    since = Math.max(since, h.next);
  };
  let p = readPlayback();
  // (each load's arrival not measured: since the last poll Link was out of play or in another map)
  let calm: { at: number; map: string } | null = null;
  for (;;) {
    p = readPlayback();
    const map = game.state().map ?? "";
    const t = now(), playing = inPlay();
    calm = settledSince(calm, t, playing, map);
    const counting = p.playing && p.started && !p.held && playing && t - calm.at >= ROUTE_SETTLE_S * 1000 &&
      (!area.maps || area.maps.includes(map));
    marks.push({ at: t, counting, map, pos: where() });
    read();
    if (p.over)
      break;
    if (!p.playing && !p.started && now() - start > 30 * 1000)
      throw new Stopped(`${area.name}: its route did not start in 30 s${p.why ? `: ${p.why}` : ""}`);
    if (now() - start > ROUTE_MAX_S * 1000)
      throw new Stopped(`${area.name}: its route did not end in ${ROUTE_MAX_S} s`);
    await sleep(1 / 60);
  }
  // (the frames presented up to the last poll, read once they are in the history)
  await sleep(0.1);
  read();
  const failure = routeFailure(p);
  if (failure)
    throw new Stopped(`${area.name}: its route ${failure}`);
  const got = routeFrames(at, ms, marks);
  frames.ms.push(...got.ms);
  frames.moving.push(...got.moving);
  // (a row each map the route played in)
  got.map.forEach((m, i) => {
    let row = frames.byMap!.get(m);
    if (!row)
      frames.byMap!.set(m, row = { ms: [], moving: [] });
    row.ms.push(got.ms[i]!);
    row.moving.push(got.moving[i]!);
  });
  const moving = got.moving.filter(Boolean).length;
  log.info(`benchmark: ${area.name}: the route played to frame ${p.frame} of ${p.end}, ${p.corrections} corrections, ${got.ms.length} frames (${moving} moving)`);
}

/** Runs the benchmark: the end is `benchmark.finish` or `benchmark.stop`, which end the run. */
export async function drive(run: Run): Promise<void> {
  log.info(`benchmark: run from the ${run.from}, ${run.passes} pass(es), ${run.preset ?? "the player's own settings"}`);
  // (the player's input taken away for the whole run, the keyboard's keys for the controller too: only the benchmark's
  // buttons and stick; the menu's keys are taken by the game in a run, the mouse camera is off. A route's recorded pad
  // is given to the game over it while it plays)
  const filter = pad.intercept((d) => {
    const b = d.buttons as unknown as Record<string, boolean>;
    for (const k of Object.keys(b))
      b[k] = false;
    d.left.x = 0;
    d.left.y = want.forward ? 1 : 0;
    d.right.x = 0;
    d.right.y = 0;
    d.buttons.a = want.a;
  }, { exclusive: true });
  // (the renderer keeps each frame's time only while a read asks for the frame time; the render lines too, so the
  // results say what drew the frames)
  // (the badge is a nicety: a run goes on without it)
  let badge = null as { unmount(): void } | null;
  try {
    badge = showBadge(run.preset);
  } catch (e) {
    log.warn(`benchmark: the badge could not show: ${String(e)}`);
  }
  const asking = every(0.5, () => { stats.frame("frameTime", true); });
  try {
    await newGame();
    const areas: AreaFrames[] = AREAS.map((a) => ({ name: a.name, ms: [], moving: [], byMap: a.route ? new Map() : undefined }));
    const counts: number[][] = [];
    for (let pass = 0; pass < run.passes; pass++) {
      counts.push([]);
      for (let i = 0; i < AREAS.length; i++) {
        const area = AREAS[i]!;
        const before = areas[i]!.ms.length;
        log.info(`benchmark: pass ${pass + 1}, ${area.name}`);
        if (area.route) {
          await playRoute(area, areas[i]!);
        } else {
          await timedScene(area, areas[i]!);
        }
        const got = areas[i]!.ms.length - before;
        counts[pass]!.push(got);
        log.info(`benchmark: pass ${pass + 1}, ${area.name}: ${got} frames`);
        // (every scene of every pass measured, or no result)
        if (got === 0)
          throw new Stopped(`${area.name}: no frames measured in pass ${pass + 1}`);
      }
    }
    const missing = missingFrames(counts, AREAS.map((a) => a.name));
    if (missing)
      throw new Stopped(missing);
    const results = areas.flatMap((a) => areaRows(a, (m) => MAP_NAMES[m] ?? m)).map(areaResult);
    const total = totalResult(areas);
    const result = { ...about(run), areas: results, total };
    keep(result, Date.now(), run.from === "menu");
    log.info(`benchmark: done, ${total.frames} frames measured`);
    benchmark.finish(result as never);
  } catch (e) {
    const why = e instanceof Stopped ? e.message : `The benchmark failed: ${String(e)}`;
    stopRun(run, why);
  } finally {
    asking.off();
    badge?.unmount();
    filter.off();
  }
}
