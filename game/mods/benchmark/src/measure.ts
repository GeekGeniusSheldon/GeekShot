// The numbers of a stretch of frames: each frame's time as the renderer measured it (`stats.history`'s raw frames, in
// ms), summed up the way a benchmark reports them.

/** A stretch's numbers. Rates in frames a second, times in ms. */
export interface Metrics {
  /** Frames measured. */
  readonly frames: number;
  /** Their time, in seconds. */
  readonly seconds: number;
  /** The average frame rate: frames over their time. */
  readonly fps: number;
  /** The 1% low: the rate of the slowest 1% of frames (their mean time's). */
  readonly low1: number;
  /** The 0.1% low, the same of the slowest 0.1%. */
  readonly low01: number;
  /** The 99th percentile of the frame times. */
  readonly p99Ms: number;
  /** The slowest frame. */
  readonly maxMs: number;
  /** Hitches: frames over `HITCH_MS` and over `HITCH_TIMES` the median, a stutter one sees. */
  readonly hitches: number;
}

/** A hitch is at least this long. */
export const HITCH_MS = 50;
/** And at least this many times the stretch's median frame. */
export const HITCH_TIMES = 3;

const round1 = (v: number): number => Math.round(v * 10) / 10;

/** The rate of the slowest `part` of `asc` (fastest first, read from its end): their mean time's, one frame at the least. */
function low(asc: ArrayLike<number>, part: number): number {
  const n = Math.max(1, Math.ceil(asc.length * part));
  let sum = 0;
  for (let i = 0; i < n; i++)
    sum += asc[asc.length - 1 - i]!;
  return sum > 0 ? 1000 * n / sum : 0;
}

/** The numbers of `ms` (each frame's time; those not over 0 left out). All 0 for no frames. Rounded to a tenth. */
export function metrics(ms: readonly number[]): Metrics {
  const times = ms.filter((t) => t > 0 && Number.isFinite(t));
  if (times.length === 0)
    return { frames: 0, seconds: 0, fps: 0, low1: 0, low01: 0, p99Ms: 0, maxMs: 0, hitches: 0 };
  const total = times.reduce((a, b) => a + b, 0);
  // (a typed array sorts numerically, far faster than a comparator in QuickJS)
  const asc = Float64Array.from(times).sort();
  const mid = asc.length >> 1;
  const median = asc.length % 2 ? asc[mid]! : (asc[mid - 1]! + asc[mid]!) / 2;
  const p99 = asc[Math.min(asc.length - 1, Math.ceil(asc.length * 0.99) - 1)]!;
  const hitch = Math.max(HITCH_MS, HITCH_TIMES * median);
  return {
    frames: times.length,
    seconds: round1(total / 1000),
    fps: round1(1000 * times.length / total),
    low1: round1(low(asc, 0.01)),
    low01: round1(low(asc, 0.001)),
    p99Ms: round1(p99),
    maxMs: round1(asc[asc.length - 1]!),
    hitches: times.filter((t) => t > hitch).length,
  };
}

/** One poll of a route's playback, on the present clock (`now()`, the clock `stats.history` stamps frames with):
 *  whether frames then counted (the route playing in one of the area's maps, Link in play), and where Link stood. */
export interface RouteMark {
  readonly at: number;
  readonly counting: boolean;
  /** The map Link was in. */
  readonly map: string;
  readonly pos: readonly [number, number, number] | null;
}

/** Link moving: faster than this, in m/s, over `MOVE_WINDOW_MS`. */
export const MOVING_MPS = 0.5;
/** The window Link's speed is taken over, in ms (his position changes at his updates, not at every poll). */
export const MOVE_WINDOW_MS = 250;

/** A route's frames from its polls: each frame presented at `at[i]` falls in the poll interval (a, b] that holds it,
 *  and counts only when both of the interval's polls counted (a map change, a load or the route's end between them
 *  leaves the interval out); it is moving when Link went faster than `MOVING_MPS` over the `MOVE_WINDOW_MS` before b.
 *  Frames after the last poll, or before the first, are left out. */
export function routeFrames(at: readonly number[], ms: readonly number[], marks: readonly RouteMark[]): { ms: number[]; moving: boolean[]; map: string[] } {
  const out = { ms: [] as number[], moving: [] as boolean[], map: [] as string[] };
  const speedTo = (k: number): number => {
    const b = marks[k]!;
    let j = k;
    while (j > 0 && b.at - marks[j - 1]!.at <= MOVE_WINDOW_MS)
      j--;
    if (j === k && k > 0)
      j = k - 1;
    const a = marks[j]!;
    if (!a.pos || !b.pos || b.at <= a.at)
      return 0;
    const d = Math.hypot(b.pos[0] - a.pos[0], b.pos[1] - a.pos[1], b.pos[2] - a.pos[2]);
    return d / ((b.at - a.at) / 1000);
  };
  let k = 1;
  for (let i = 0; i < at.length; i++) {
    const t = at[i]!;
    while (k < marks.length && marks[k]!.at < t)
      k++;
    if (k >= marks.length)
      break;
    if (t <= marks[k - 1]!.at)
      continue;
    if (!marks[k - 1]!.counting || !marks[k]!.counting || marks[k - 1]!.map !== marks[k]!.map)
      continue;
    out.ms.push(ms[i]!);
    out.moving.push(speedTo(k) > MOVING_MPS);
    out.map.push(marks[k]!.map);
  }
  return out;
}

/** A route's playback as it ended (`benchmark.playback()` kept until the next play). */
export interface RouteOutcome {
  /** A playback finished since the play. */
  readonly over: boolean;
  /** It ended at its last frame, never diverged. */
  readonly clean: boolean;
  readonly diverged: boolean;
  readonly frame: number;
  readonly end: number;
  readonly corrections: number;
  readonly why: string;
}

/** Why a finished route cannot count (ended early, diverged, given up), or null for a clean end at its last frame. */
export function routeFailure(o: RouteOutcome): string | null {
  if (!o.over)
    return "it did not end";
  if (o.why)
    return `it was given up: ${o.why}`;
  if (o.diverged)
    return `it diverged at frame ${o.frame} of ${o.end}`;
  if (!o.clean || o.frame < o.end)
    return `it ended early, at frame ${o.frame} of ${o.end}`;
  return null;
}

/** Why a run's frames cannot make a result: the first scene of a pass with no frames (`counts[pass][scene]`), or null. */
export function missingFrames(counts: readonly (readonly number[])[], names: readonly string[]): string | null {
  for (let p = 0; p < counts.length; p++)
    for (let s = 0; s < names.length; s++)
      if (!((counts[p]?.[s] ?? 0) > 0))
        return `${names[s]}: no frames measured in pass ${p + 1}`;
  return null;
}

/** One area's frames, each with the step it was measured in. */
export interface AreaFrames {
  readonly name: string;
  readonly ms: number[];
  readonly moving: boolean[];
  /** A route's frames by the map they were in (a row each in the results), in the order first played. */
  readonly byMap?: Map<string, { ms: number[]; moving: boolean[] }>;
}

/** The results' rows of an area: a timed area's one, a route's one per map it played in, named `name(map)`. */
export function areaRows(a: AreaFrames, name: (map: string) => string): AreaFrames[] {
  if (!a.byMap || a.byMap.size === 0)
    return [a];
  return [...a.byMap].map(([map, f]) => ({ name: name(map), ms: f.ms, moving: f.moving }));
}

/** Since when Link has been in play in one map, poll by poll: a poll out of play or in another map starts it again
 *  (a route's frames count only `ROUTE_SETTLE_S` after it: a load's arrival not measured). */
export function settledSince(last: { at: number; map: string } | null, now: number, inPlay: boolean, map: string): { at: number; map: string } {
  return !inPlay || !last || last.map !== map ? { at: now, map } : last;
}

/** An area's results: its numbers, and those of its still and its moving steps. */
export interface AreaResult extends Metrics {
  readonly name: string;
  readonly idle: { readonly fps: number; readonly low1: number };
  readonly moving: { readonly fps: number; readonly low1: number };
}

/** The results of the areas' frames (an area measured in several passes: its frames together). */
export function areaResult(a: AreaFrames): AreaResult {
  const part = (moving: boolean) => {
    const m = metrics(a.ms.filter((_, i) => a.moving[i] === moving));
    return { fps: m.fps, low1: m.low1 };
  };
  return { name: a.name, ...metrics(a.ms), idle: part(false), moving: part(true) };
}

/** The whole run's results: a row for each of `areas`' rows and the total, each built after a `pause` (a frame), so no
 *  one callback runs past the game's 50 ms of CPU a script callback may take. */
export async function buildResults(
  areas: readonly AreaFrames[],
  name: (map: string) => string,
  pause: () => Promise<void>,
): Promise<{ areas: AreaResult[]; total: Omit<AreaResult, "name"> }> {
  const rows: AreaResult[] = [];
  for (const a of areas)
    for (const row of areaRows(a, name)) {
      await pause();
      rows.push(areaResult(row));
    }
  await pause();
  return { areas: rows, total: totalResult(areas) };
}

/** The longest gap between presented frames a timed scene takes, in ms: past it (the window behind another with Pause
 *  in background on, a hang) the scene is measured again from its start, never a part of its window counted. */
export const STALL_MS = 1000;

/** Whether presents stalled in a timed scene's stretch from `start` to `t`: a gap over `limit` ms between `start`, each
 *  frame presented (`at`, in order) and `t`. */
export function stalled(start: number, at: readonly number[], t: number, limit = STALL_MS): boolean {
  let last = start;
  for (const a of at) {
    if (a - last > limit)
      return true;
    last = Math.max(last, a);
  }
  return t - last > limit;
}

/** The whole run's results (`All`): every area's frames together, with their still and moving parts, as an area's. */
export function totalResult(areas: readonly AreaFrames[]): Omit<AreaResult, "name"> {
  const { name: _, ...total } = areaResult({
    name: "All",
    ms: areas.flatMap((a) => a.ms),
    moving: areas.flatMap((a) => a.moving),
  });
  return total;
}

/** Whether a timed scene's frames cover its whole window: a frame in every one of its `steps` steps (`stepOf` a frame's
 *  seconds into the window), so both runs forward and the still parts around them were measured. */
export function coversSteps(seconds: readonly number[], steps: number, stepOf: (s: number) => number): boolean {
  const seen = new Set(seconds.map(stepOf));
  for (let i = 0; i < steps; i++)
    if (!seen.has(i))
      return false;
  return true;
}

/** A timed scene in `tries` tries at most, each one whole: `place` (the teleport, Link and the camera put back, the
 *  settle) then `once` (the timed window and its steps from their start), which gives null for a try that cannot count;
 *  `again` told before each retry. The first try's result that counts, or null when none did. */
export async function sceneTries<T>(
  tries: number,
  place: () => Promise<void>,
  once: () => Promise<T | null>,
  again: (attempt: number) => void,
): Promise<T | null> {
  for (let attempt = 1; attempt <= tries; attempt++) {
    if (attempt > 1)
      again(attempt);
    await place();
    const got = await once();
    if (got !== null)
      return got;
  }
  return null;
}
