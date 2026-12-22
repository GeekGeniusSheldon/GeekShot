// The props of the map Link is in: a model at each placement (src/props/store.ts), and those that ride an actor (a
// Tektite's santa hat) on every one there is.
import game from "longshot/game";
import actors from "longshot/actors";
import gfx from "longshot/gfx";
import log from "longshot/log";
import player from "longshot/player";
import type { GameState, Model, WorldShape } from "longshot";
import { all, onChange, spotOf, type Place } from "./store.ts";
import { clearAll, modelOf, setHung } from "./models.ts";
import { hex2, rgbOf, tintFor, walkRamp, type Rgb } from "./ambient.ts";

// A prop's colour and opacity follow its distance from Link, not from the camera, so that turning the view changes
// nothing: its own colours near him, its tint far off (walkRamp), and FAINT of its opacity from FAINT_AT metres on.
const FAINT = 0.35;
const FAINT_AT = 90;
type Standing = { shape: WorldShape; x: number; z: number; tint: Rgb; solid: number; gone: number; color: string };

let map: string | null = null;
let standing: Standing[] = [];
let riding: { p: Place; model: Model }[] = [];
const riders = new Map<string, WorldShape>();   // by the placement and the actor it is on
let ridersAt = 0;                               // seconds until the actors are looked through again
let stale = true;      // the map's props are to be hung (again)
let hanging = false;   // one pass at a time: it waits for its models
let pass = 0;          // another map or another list makes the pass on its way stale

function takeDown(): void {
  pass++;
  stale = true;
  for (const s of standing) s.shape.release();
  for (const s of riders.values()) s.release();
  standing = [];
  riding = [];
  riders.clear();
}

async function hang(where: string): Promise<void> {
  takeDown();
  const mine = pass, places = all().filter((p) => p.map === where);
  const trees = places.filter((p) => p.prop === "tree-decorated").flatMap((p) => spotOf(p) ?? []);
  setHung(places.map((p) => p.prop));   // (what this map does not use goes before its own loads)
  for (const p of places) {
    try {
      const model = await modelOf(p.prop);
      if (mine !== pass) return;
      const at = spotOf(p);
      if (p.attach) riding.push({ p, model });
      if (p.attach || !at) continue;
      const tint = tintFor(where, at, p.tint, trees);
      const shape = gfx.world.model(model, at, {
        yaw: p.yaw ?? 0, pitch: p.pitch ?? 0, scale: p.scale ?? 1, color: tint, maxDistance: 2000, fade: 1,
      });
      standing.push({ shape, x: at.x, z: at.z, tint: rgbOf(tint), ...walkRamp(where, at), color: tint });
    } catch (e) {
      if (mine !== pass) return;
      log.error(`props: ${p.prop}: ${e}`);
    }
  }
  ridersAt = 0;
  stale = false;
  log.info(`props: hung ${standing.length} in ${where}`);
}

// (the actors come and go: one a second later is soon enough)
function ride(where: string): void {
  const there = new Set<string>();
  for (const { p, model } of riding) {
    for (const a of actors.list({ type: p.attach! })) {
      const id = `${p.id} ${a.key}`;
      there.add(id);
      if (riders.has(id)) continue;
      const shape = gfx.world.model(model, { x: 0, y: p.up ?? 0.6, z: 0 }, {
        scale: p.scale ?? 1, maxDistance: 120, color: tintFor(where, null, p.tint),
      });
      shape.follow(a.actor);
      riders.set(id, shape);
    }
  }
  for (const [id, shape] of riders) {
    if (there.has(id)) continue;
    shape.release();
    riders.delete(id);
  }
}

function shade(link: { x: number; z: number }): void {
  for (const s of standing) {
    const past = Math.hypot(link.x - s.x, link.z - s.z) - s.solid;
    const far = Math.max(0, Math.min(1, past / (s.gone - s.solid)));
    const faint = Math.max(0, Math.min(1, past / (FAINT_AT - s.solid)));
    const color = `#${s.tint.map((c) => hex2(255 + (c - 255) * far)).join("")}${hex2(255 * (1 - (1 - FAINT) * faint))}`;
    if (color === s.color) continue;
    s.color = color;
    s.shape.setStyle({ color });
  }
}

// A placement built, changed or taken away in the game shows at once
onChange(() => {
  pass++;
  stale = true;
});
game.mapLoading.on(takeDown);

/** Each frame: `here` is the map, null over a load and while the event is off. */
export function updateProps(here: string | null, g: GameState, dt: number): void {
  if (here !== map) {
    map = here;
    takeDown();
    if (!here) clearAll();
  }
  if (!here) return;
  if (stale && !hanging && g.mode === "play") {
    hanging = true;
    hang(here).finally(() => { hanging = false; });
  }
  ridersAt -= dt;
  if (riding.length && ridersAt <= 0) {
    ridersAt = 1;
    try {
      ride(here);
    } catch (e) {
      log.warn(`props: what rides the actors is left out here: ${e}`);
      riding = [];
    }
  }
  const link = player.state()?.position;
  if (link) shade(link);
}
