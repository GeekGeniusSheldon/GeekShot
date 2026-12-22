// Strings of coloured Christmas lights: each bulb is a tinted image billboard hanging along a cord that sags
// between two points. The world layer draws them over the scene, cut by what stands in front of them; the game
// does not light them, so they glow at night and by day alike, and light nothing around them. A map's strings
// are made when it is entered and let go when it is left.
//
// The strings are the mod's data/lights.json (shipped) and those placed in the game with the helper (src/lights/helper.ts),
// kept in the mod's global storage until they are copied into the data file.

import gfx from "longshot/gfx";
import log from "longshot/log";
import { global } from "longshot/storage";
import type { Vec3, WorldShape } from "longshot";
import shipped from "../../data/lights.json" with { type: "json" };

type V3 = [number, number, number];
export type Light = {
  map: string;          // the map's name, as game.state().map gives it (Market_Child)
  from: V3;             // where the cord is hung, in metres
  to: V3;
  bulbs: number;        // along it, evenly, both ends included
  sag: number;          // how far its middle hangs below the straight line, in metres (0: taut)
};

// Every bulb is icons/bulb.png: the picture has the glow and each billboard its tint.
const IMAGE_BULB = 0.16; // the picture's height, glow and all, metres
const IMAGE_DROP = 0.03; // metres below the cord the glow is centred
const COLOURS = ["#ff2a2a", "#2aff4a", "#ffc02a", "#2a7aff", "#ff7a1a"];   // red, green, gold, blue, orange
const CORD = "#18221a"; // the cord's colour
const SEEN_WITHIN = 120;
const PLACED = "placed";
const REMOVED = "removed";

// The shipped strings (data/lights.json) but those removed in the game (kept by their ends in REMOVED, and logged, to
// be taken out of the file), and the helper's own
const endsOf = (s: Light) => `${s.map}|${s.from.join(",")}|${s.to.join(",")}`;
let removed: string[] = ((global.get(REMOVED) as string[] | null) ?? []).slice();
let fixed = (shipped as { strings: Light[] }).strings.filter((s) => !removed.includes(endsOf(s)));
let placed: Light[] = ((global.get(PLACED) as Light[] | null) ?? []).slice();

let shown: string | null = null;

export const v3 = (p: Vec3): V3 => [+p.x.toFixed(3), +p.y.toFixed(3), +p.z.toFixed(3)];
export const vec = (a: V3): Vec3 => ({ x: a[0], y: a[1], z: a[2] });

export function pointOf(s: { from: V3; to: V3; sag: number }, t: number): Vec3 {
  const drop = s.sag * 4 * t * (1 - t);                    // a parabola: 0 at the ends, the sag in the middle
  return {
    x: s.from[0] + (s.to[0] - s.from[0]) * t,
    y: s.from[1] + (s.to[1] - s.from[1]) * t - drop,
    z: s.from[2] + (s.to[2] - s.from[2]) * t,
  };
}

// Each string uses up to CORD_PIECES straight pieces for the cord, not one between every two bulbs. Bulb colours
// continue from the earlier strings (`first`).
const CORD_PIECES = 8;
// the world budget counts both the cord pieces and the bulb cards
const bulbsOf = (s: Light) => Math.max(2, s.bulbs);
const piecesOf = (n: number) => Math.min(CORD_PIECES, n - 1);
const costOf = (s: Light) => {
  const n = bulbsOf(s);
  return Math.ceil(n) + Math.ceil(piecesOf(n));
};
function* hang(s: Light, first: number): Generator<WorldShape, void> {
  const n = bulbsOf(s);
  const pieces = piecesOf(n);
  for (let k = 0; k < pieces; k++) {
    yield gfx.world.line(pointOf(s, k / pieces), pointOf(s, (k + 1) / pieces), {
      color: CORD, width: 1, maxDistance: SEEN_WITHIN,
    });
  }
  for (let i = 0; i < n; i++) {
    const at = pointOf(s, i / (n - 1));
    yield gfx.world.billboard({ x: at.x, y: at.y - IMAGE_BULB / 2 - IMAGE_DROP, z: at.z }, {
      image: "icons/bulb.png", color: COLOURS[(first + i) % COLOURS.length], size: IMAGE_BULB, maxDistance: SEEN_WITHIN,
    });
  }
}

// A map's strings in their order (the shipped first), and where a string's colours start
const stringsOf = (map: string) => [...fixed, ...placed].filter((s) => s.map === map);
function firstOf(s: Light): number {
  let first = 0;
  for (const t of stringsOf(s.map)) {
    if (t === s) break;
    first += t.bulbs;
  }
  return first;
}

// Only the strings nearest the camera are made, up to BUDGET primitives, chosen again every CHOOSE_EVERY frames
// as the camera moves. The limit is on strings shown, not strings placed. Beyond SEEN_WITHIN they are not drawn.
// (a mod may have 16,384 shapes: up to 2,106 are the falling snow's, and some hundreds the props' and the editors')
const BUDGET = 13800;
const CHOOSE_EVERY = 30;
// Making a shape costs the script time, and a frame of more than 50 ms stops the mod: so strings are made a few a
// frame, and a string placed, taken back or re-sagged alone
const PER_FRAME = 60;
const hung = new Map<Light, WorldShape[]>();
let building: { s: Light; shapes: WorldShape[]; steps: Generator<WorldShape, void> } | null = null;
let waiting: Light[] = [];
let chosenAt = -1e9;
let frame = 0;
let reported = -1;

function letGo(s: Light) {
  if (building?.s === s) building = null;
  for (const shape of hung.get(s) ?? []) { try { shape.release(); } catch { /* gone already */ } }
  hung.delete(s);
  waiting = waiting.filter((t) => t !== s);
}

function show(map: string | null) {
  for (const s of [...hung.keys()]) letGo(s);
  shown = map;
  waiting = [];
  chosenAt = -1e9;
}

// How far a string is from a point: its nearest of 5 points along it
function distanceTo(s: Light, p: Vec3): number {
  let best = Infinity;
  for (let k = 0; k <= 4; k++) {
    const q = pointOf(s, k / 4);
    best = Math.min(best, Math.hypot(q.x - p.x, q.y - p.y, q.z - p.z));
  }
  return best;
}

// The strings to show from here: the nearest first, while they fit the budget; the rest let go
function choose(map: string, eye: Vec3) {
  const near = stringsOf(map)
    .map((s) => ({ s, d: distanceTo(s, eye) }))
    .filter((x) => x.d < SEEN_WITHIN)
    .sort((a, b) => a.d - b.d);
  const want = new Set<Light>();
  let total = 0;
  for (const { s } of near) {
    const c = costOf(s);
    if (!(c <= BUDGET - total)) continue;
    total += c;
    want.add(s);
  }
  for (const s of [...hung.keys()]) if (!want.has(s)) letGo(s);
  waiting = near.map((x) => x.s).filter((s) => want.has(s) && !hung.has(s));
}

// Each frame: the map's lights near the camera shown, or none while loading or in a map without
export function updateLights(map: string | null, eye: Vec3 | null) {
  frame++;
  if (map !== shown) show(map);
  if (!map || !eye) return;
  if (frame - chosenAt >= CHOOSE_EVERY) {
    choose(map, eye);
    chosenAt = frame;
  }
  let made = 0, completed = false;
  while ((building || waiting.length) && made < PER_FRAME) {
    if (!building) {
      const s = waiting.shift()!;
      if (!(costOf(s) <= BUDGET)) continue;
      const shapes: WorldShape[] = [];
      hung.set(s, shapes);
      building = { s, shapes, steps: hang(s, firstOf(s)) };
    }
    const { s, shapes, steps } = building;
    try {
      const next = steps.next();
      if (next.done) {
        building = null;
        completed = true;
      } else {
        shapes.push(next.value);
        made++;
      }
    } catch (e) {
      letGo(s);
      log.error(`lights: ${e}`);
      waiting = [];
    }
  }
  if (completed && !building && !waiting.length) {
    let n = 0;
    for (const shapes of hung.values()) n += shapes.length;
    if (n !== reported) log.info(`lights: ${map}, ${hung.size} of ${stringsOf(map).length} strings shown, ${n} shapes`);
    reported = n;
  }
}

export function addString(s: Light) {
  placed.push(s);
  global.set(PLACED, placed);
  log.info(`lights: placed ${JSON.stringify(s)}`);
  if (s.map === shown) waiting.push(s);            // (at once: the next choice keeps it if it fits)
}

// The points a string is picked by: one every metre at least, 17 at least.
function* pointsOf(s: Light): Generator<Vec3> {
  const n = Math.min(128, Math.max(16, Math.ceil(lengthOf(s) + 4 * s.sag)));
  for (let k = 0; k <= n; k++) yield pointOf(s, k / n);
}
const lengthOf = (s: Light) => Math.hypot(s.to[0] - s.from[0], s.to[1] - s.from[1], s.to[2] - s.from[2]);
// The middle of its ends and how far from there it reaches, to leave out most strings without looking at their points
const middleOf = (s: Light): Vec3 => pointOf({ ...s, sag: 0 }, 0.5);
const reachOf = (s: Light) => lengthOf(s) / 2 + s.sag;

/** The string that passes nearest `p`, within `within` metres; else the first the sight line crosses, which may be one
 *  the target never comes near (under a floor, behind an arch): within `beside` of the line and `far` along it. */
export function stringAt(map: string, p: Vec3, within: number, view: { eye: Vec3; dir: Vec3 } | null, beside: number, far: number): Light | null {
  let near: Light | null = null, nearD = within, crossed: Light | null = null, crossedT = far;
  const along = (q: Vec3) => {
    const { eye, dir } = view!, x = q.x - eye.x, y = q.y - eye.y, z = q.z - eye.z;
    const t = x * dir.x + y * dir.y + z * dir.z;
    return { t, d: Math.hypot(x - t * dir.x, y - t * dir.y, z - t * dir.z) };
  };
  const from = (q: Vec3) => Math.hypot(q.x - p.x, q.y - p.y, q.z - p.z);
  for (const s of stringsOf(map)) {
    const mid = middleOf(s), reach = reachOf(s);
    const close = from(mid) < reach + within, inView = view !== null && along(mid).d < reach + beside;
    if (!close && !inView) continue;
    for (const q of pointsOf(s)) {
      const d = close ? from(q) : Infinity;
      if (d < nearD) [near, nearD] = [s, d];
      if (!inView) continue;
      const line = along(q);
      if (line.t >= 0.5 && line.t < crossedT && line.d <= beside) [crossed, crossedT] = [s, line.t];
    }
  }
  return near ?? crossed;
}

// A string taken away: a placed one from the kept strings, a shipped one remembered as removed
export function removeString(s: Light) {
  const i = placed.indexOf(s);
  if (i >= 0) {
    placed.splice(i, 1);
    global.set(PLACED, placed);
  } else if (fixed.includes(s)) {
    removed.push(endsOf(s));
    global.set(REMOVED, removed);
    fixed = fixed.filter((t) => t !== s);
  } else return;
  log.info(`lights: removed${i >= 0 ? "" : " (shipped)"} ${JSON.stringify(s)}`);
  letGo(s);
}

export const MAX_SAG = 2;

// The last string hung in this map, its sag changed: the new sag, or null when there is none
export function resagLast(map: string, by: number): number | null {
  for (let i = placed.length - 1; i >= 0; i--) {
    if (placed[i].map !== map) continue;
    const sag = +Math.min(MAX_SAG, Math.max(0, placed[i].sag + by)).toFixed(3);
    const old = placed[i];
    placed[i] = { ...old, sag };
    global.set(PLACED, placed);
    log.info(`lights: resagged ${JSON.stringify(placed[i])}`);
    letGo(old);
    if (map === shown) waiting.push(placed[i]);
    return sag;
  }
  return null;
}
