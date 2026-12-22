// The props' models, shared by the placements and the builder's ghost. They count against the mod's 64 MiB (decoded, far
// more than the files), so only those in use stay loaded.

import files from "longshot/files";
import gfx from "longshot/gfx";
import actors from "longshot/actors";
import type { Model, Vec3 } from "longshot";
import { all } from "./store.ts";

const cache = new Map<string, Promise<Model>>();
const tris = new Map<string, number>();
let hung = new Set<string>();
let ghost = new Set<string>();

/** The model for a prop, loaded once and kept while it is in use. */
export function modelOf(name: string): Promise<Model> {
  const held = cache.get(name);
  if (held) return held;
  const p = gfx.model(`models/${name}.glb`);
  const seen = p.then((m) => {
    try {
      const i = m.info();
      tris.set(name, i.triangles); // what each world shape of it counts against the 200,000
      dims.set(name, { min: i.min, max: i.max }); // its own metres, for the aim frame
    } catch {
      /* released before it was read: the next load will tell */
    }
    return m;
  });
  seen.catch(() => {
    if (cache.get(name) === seen) cache.delete(name);
  });
  cache.set(name, seen);
  return seen;
}

const dims = new Map<string, { min: Vec3; max: Vec3 }>();

/** A model's bounds in its own metres, or null while it is not loaded. */
export function boundsOf(name: string): { min: Vec3; max: Vec3 } | null {
  return dims.get(name) ?? null;
}

/** What one world shape of this prop counts against the 200,000, or null while its model is not resident. */
export function trianglesOf(name: string): number | null {
  return tris.get(name) ?? null;
}

/** Whether a prop placed on a map has not loaded yet: usedTriangles counts none for it. One whose load failed is one, as
 *  it may load at the next try; one the mod has no model of (an old save's) never will. */
export const uncounted = (where: string): boolean =>
  all().some((p) => p.map === where && !tris.has(p.prop) && files.exists(`models/${p.prop}.glb`));

/** Triangles this mod's world shapes would draw in a map now: every placement of it, plus the ghost. */
export function usedTriangles(where: string): number {
  let sum = 0;
  for (const p of all()) {
    if (p.map !== where) continue;
    const t = tris.get(p.prop) ?? 0;
    if (p.attach) {
      // a hat on every actor of that type: each one is its own shape
      sum += t * actors.list({ type: p.attach }).length;
    } else {
      sum += t;
    }
  }
  for (const g of ghost) sum += tris.get(g) ?? 0;
  return sum;
}

function settle() {
  for (const name of [...cache.keys()]) {
    if (hung.has(name) || ghost.has(name)) continue;
    const p = cache.get(name);
    cache.delete(name);
    p?.then((m) => m.release()).catch(() => {
      /* a model that never finished loading holds nothing to release */
    });
  }
}

/** The placements just hung: props not on this map go back. */
export function setHung(names: Iterable<string>) {
  hung = new Set(names);
  settle();
}

/** The prop the ghost previews now; the last one goes back unless a placement uses it. */
export function setGhost(names: Iterable<string>) {
  ghost = new Set(names);
  settle();
}

/** A map unloaded: every shape is gone, so every model can go too. */
export function clearAll() {
  hung = new Set();
  ghost = new Set();
  settle();
}
