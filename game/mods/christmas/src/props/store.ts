// Where the props go, in one place: the placements the mod ships (data/props.json, every entry with its own id), the
// ones built in the game with the props builder (src/props/builder.ts, kept in the mod's global storage under "props_placed"), and
// shipped entries taken away in the game (their ids kept in "props_removed"). Edits are stored immediately and logged
// as one JSON line; a shipped retune logs only id, yaw, scale and pitch, not the whole placement. The stored edits
// can be folded back into the single shipped event config with tools/merge-event-config.py.

import log from "longshot/log";
import { global } from "longshot/storage";
import type { Vec3 } from "longshot";
import shipped from "../../data/props.json" with { type: "json" };

// (the light strings keep theirs in the same storage as "placed" and "removed": src/lights/strings.ts)
const PLACED = "props_placed";
const REMOVED = "props_removed";

export type Place = {
  id: string;
  map: string;
  prop: string;
  x?: number;     // where it stands, in metres; none for one that rides an actor
  y?: number;
  z?: number;
  yaw?: number;   // degrees, as ModelOptions' yaw: 0 faces +z, 90 faces +x
  pitch?: number; // degrees, as ModelOptions' pitch: tips the front up; 0 when absent
  scale?: number;
  attach?: string;  // an actor type: the prop rides each one of them (the Tektite's santa hat)
  up?: number;      // ... how far above the actor (metres), default 0.6
  tint?: string;    // #rrggbb: this prop's own colour over the map's ambient (src/props/ambient.ts), for a prop that
                    // stands somewhere the map's outdoor/indoor default does not speak for
};

let fixed: Place[] = (shipped as Place[]).map((p, i) => ({ ...p, id: p.id ?? `s${i}` }));
let placed: Place[] = ((global.get(PLACED) as Place[] | null) ?? []).slice();
// Old editor saves can contain entries without a model. Keep them out of the placement list.
const before = placed.length;
placed = placed.filter((p) => typeof p.prop === "string");
if (placed.length !== before) { global.set(PLACED, placed); log.info(`props: dropped ${before - placed.length} non-model placement(s)`); }
let removed: string[] = ((global.get(REMOVED) as string[] | null) ?? []).slice();

let seq = 0;
const uid = () => `u${Date.now().toString(36)}-${(seq++).toString(36)}`;

// Every placement to draw: the shipped ones not taken away, then the built ones
export const all = (): Place[] => [...fixed.filter((p) => !removed.includes(p.id)), ...placed];

let changed: () => void = () => {};
export const onChange = (fn: () => void) => { changed = fn; };

export function add(p: Omit<Place, "id">): Place {
  const full: Place = { ...p, id: uid() };
  placed.push(full);
  global.set(PLACED, placed);
  log.info(`props: placed ${JSON.stringify(full)}`);
  changed();
  return full;
}

/** Where a placement stands, or null for one that rides an actor. */
export const spotOf = ({ x, y, z }: Place): Vec3 | null =>
  x === undefined || y === undefined || z === undefined ? null : { x, y, z };

/** The placement nearest a point of a map, within so many metres. */
export function near(map: string, at: Vec3, within: number): Place | null {
  let best: Place | null = null;
  let bestD = within;
  for (const p of all()) {
    const spot = p.map === map ? spotOf(p) : null;
    if (!spot) continue;
    const d = Math.hypot(spot.x - at.x, spot.y - at.y, spot.z - at.z);
    if (d < bestD) { best = p; bestD = d; }
  }
  return best;
}

export function remove(p: Place) {
  const i = placed.indexOf(p);
  if (i >= 0) {
    placed.splice(i, 1);
    global.set(PLACED, placed);
    log.info(`props: removed ${JSON.stringify(p)}`);
  } else {
    removed.push(p.id);
    global.set(REMOVED, removed);
    log.info(`props: removed (shipped) ${JSON.stringify(p)}`);
  }
  changed();
}

// Turn, tilt or resize a placement. A built one changes in place; a shipped one is taken away and a built copy of it
// takes its place, so the shipped file stays what it is until the merge folds the change in. The live record comes
// back: rapid presses read its new values, and a shipped copy already made is found by id, never made twice.
export function retune(p: Place, yaw: number, scale: number, pitch: number): Place {
  const i = placed.findIndex((q) => q.id === p.id);
  const q = placed[i];
  const pose = { yaw, scale, pitch };
  if (q) {
    const next = placed.slice();
    next[i] = { ...q, ...pose };
    global.set(PLACED, next);
    Object.assign(q, pose);
    log.info(`props: retuned ${JSON.stringify(q)}`);
    changed();
    return q;
  }
  const copy: Place = { ...p, ...pose };
  placed.push(copy);
  let placedSaved = false;
  try {
    global.set(PLACED, placed);
    placedSaved = true;
    removed.push(p.id);
    global.set(REMOVED, removed);
  } catch (e) {
    if (placedSaved) {
      // The removal was refused after the replacement was stored: put the placement back as it was, so the map
      // does not hold the shipped prop and its copy under one id.
      removed.pop();
      placed.pop();
      try {
        global.set(PLACED, placed);
      } catch (e2) {
        log.warn(`props: could not undo a refused retune: ${e2}`);
      }
    } else placed.pop();
    throw e;
  }
  log.info(`props: retuned ${JSON.stringify({ id: p.id, ...pose })}`);
  changed();
  return copy;
}
