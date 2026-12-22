// Falling snow: a pool of billboards in the world, kept in a box around the camera. Each flake is a small PNG card at
// a real position that falls and drifts, so it has true parallax, grows near, and is cut by what stands in front of
// it (the world layer hides its pixels where the scene is nearer). When a flake leaves the box it is reset at a random
// point in the volume, with retries to avoid rooms. Moving the box with the camera does not drag the flakes along.
// Room masking uses the room boxes in data/rooms.json. The shipped boxes end under the ceiling, so while the camera
// stands in a room that room masks its whole column up to the box's top - a vault's peak and an upper floor are
// indoors too. Outdoors, the authored tops stand, so no hole opens over a roof.
// The living-card target follows the day plan's amount (src/snow/weather.ts), up to storm.max_cards (2,010 as shipped).
// Up to 2,106 cards can be allocated when retiring cards are still fading out. The pool grows and shrinks a few dozen
// cards a frame - making 2,010 billboards in one pass costs 33 ms on a Deck. Cards fade in as they are made and fade
// out before they are let go. Flakes nearest the camera fade out before they can fill the view.
//
// The loop is kept light on purpose (the Deck's ARM pays for every call): rooms carry their own cos/sin from the
// frame they were asked for, the colour string comes from a table made once, and a card's style is set only when its
// brightness byte really changed - the byte is where the whole cost of a style change lives, and a drifting flake
// mostly keeps its byte. With this, 804 cards cost ~2 ms a frame on a Deck; a loop that re-styled every card every
// frame cost 9 to 11.

import gfx from "longshot/gfx";
import log from "longshot/log";
import type { Vec3, WorldShape } from "longshot";
import { roomsOf } from "../rooms.ts";
import { maxCards } from "./weather.ts";

type RRoom = { x: number; z: number; h0: number; h1: number; c: number; s: number; floor: number; top: number; effTop: number;
  camTop: number;     // the height up to which a camera over its floor is still inside
  len: number; way: number };   // its passage: how far past its second axis' end, half as wide (0: none)

const MAX_CARDS = maxCards();               // the pool's ceiling: the rare whiteout
const GROW = 48;                            // cards made a frame at most (a made card costs ~0.02 ms)
const SHED = 64;                            // cards let go a frame at most
const OVER = 96;                            // fading cards still held while fresh ones are asked for
const REVIVE = 0.9;                         // take back a fade only while it is barely started
const BOX_X = 18, BOX_Y = 14, BOX_Z = 18;   // metres of box around the camera that holds flakes
const BAND_UP = 3.0;                        // metres: the box's middle, above the camera (the view sits up there)
const EDGE = 3.5;                           // metres inside the box's far side where a flake fades out
const NEAR = 1.6, NEAR_FULL = 3.0;          // metres: a flake this close is gone, fully there by NEAR_FULL
const WIND_X = 0.9, WIND_Z = 0.4;           // metres a second the drift takes the flakes
const IMAGES = ["images/flake-0.png", "images/flake-1.png", "images/flake-2.png"];
const TINT = "#e6eefb";                     // a cool near-white; the alpha rides in the colour's last byte
const SEEN = 40, SEEN_FADE = 14;            // metres: beyond these a flake is not drawn (it is sub-pixel anyway)
const FADE_IN = 1.2, FADE_OUT = 1.5;        // seconds a made or retiring card eases over
const CAM_HEADROOM = 6;                     // metres over a box's top the camera may stand and still be indoors (an upper floor)

const COLS: string[] = Array.from({ length: 256 }, (_, i) => TINT + i.toString(16).padStart(2, "0"));

type Flake = {
  x: number; y: number; z: number;
  fall: number;          // metres a second, each flake its own
  sway: number;          // metres a second of side-to-side sway
  phase: number; rate: number;
  size: number;          // metres tall
  base: number;          // 0 to 1, this flake's own full brightness
  roomA: number;         // 0 outdoors to 1 indoors, eased (no popping at a door)
  enterA: number;        // 0 to 1 as a made card comes in
  retireA: number;       // 1 to 0 as a let-go card goes out; 0 means release
  byteLast: number;      // the brightness byte last sent, -1 before the first
  acc: number;           // seconds held since this flake was last worked (distance decides how long that may be)
  t: number;             // its place in the skip pattern
  img: number;
  shape: WorldShape | null;
};

let flakes: Flake[] = [];
let failed = false;   // a card could not be made: stop making, and let the ones already out keep falling
let failedAt = 0;     // ...and ask the engine again a few seconds later, in case the room has freed up since
let sec = 0;          // the clock snowfallUpdate is running on, for that wait
let seed = 0x9e3779b9;
const rnd = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x7fffffff; };

// the map's rooms with their cos/sin ready once, not per flake; and each frame the pool is worked against only the
// rooms that overlap the snow box around the camera (the Market ships twenty, a street corner holds four of them)
let roomsMap: string | null = null;
let roomsAll: RRoom[] = [];
let rooms: RRoom[] = [];
function roomsFor(map: string, cam: Vec3): RRoom[] {
  if (map !== roomsMap) {
    roomsMap = map;
    roomsAll = roomsOf(map).map((r) => ({ x: r.at[0], z: r.at[1], h0: r.half[0], h1: r.half[1],
      c: Math.cos(r.turn), s: Math.sin(r.turn), floor: r.floor, top: r.top, effTop: r.top,
      camTop: r.ceiling ?? r.top + CAM_HEADROOM, len: r.passage?.length ?? 0, way: r.passage?.half ?? 0 }));
  }
  const reach = BOX_X / 2 + 1, top = cam.y + BAND_UP + BOX_Y / 2 + 1, bot = cam.y + BAND_UP - BOX_Y / 2 - 1;
  // (a turned room's reach along x and z comes from both its halves: the Temple of Time's hall is turned a quarter)
  rooms = roomsAll.filter((r) => Math.abs(r.x - cam.x) < reach + Math.abs(r.c) * r.h0 + Math.abs(r.s) * (r.h1 + Math.abs(r.len)) &&
    Math.abs(r.z - cam.z) < reach + Math.abs(r.s) * r.h0 + Math.abs(r.c) * (r.h1 + Math.abs(r.len)) && r.camTop > bot && r.floor < top);
  for (const r of rooms) r.effTop = r.top;
  return rooms;
}

const inRoomXZ = (r: RRoom, p: Vec3): boolean => {
  const dx = p.x - r.x, dz = p.z - r.z;
  const u = Math.abs(dx * r.c + dz * r.s), v = -dx * r.s + dz * r.c;
  if (u < r.h0 + 0.3 && Math.abs(v) < r.h1 + 0.3) return true;
  return r.len !== 0 && u < r.way + 0.3 && v * Math.sign(r.len) > 0 && Math.abs(v) < r.h1 + Math.abs(r.len) + 0.3;
};
const inRoom = (rs: RRoom[], p: Vec3): boolean => {
  for (const r of rs) {
    if (inRoomXZ(r, p) && p.y > r.floor - 0.3 && p.y < r.effTop) return true;
  }
  return false;
};

export function snowfallUpdate(map: string | null, cam: Vec3 | null, dt: number, seconds: number, amount: number): void {
  if (!cam || !map) { release(); failed = false; return; }
  sec = seconds;
  // A card that could not be made stops the making, not the storm: the cards already out keep falling and fading, and
  // new ones are asked for again a few seconds later, in case the room the engine has refused has freed up since.
  if (failed && seconds - failedAt > 5) { failed = false; log.info("snow fall: asking for cards again"); }
  const want = amount <= 0.003 ? 0 : Math.min(MAX_CARDS, Math.max(1, Math.round(amount * MAX_CARDS)));

  const rs = roomsFor(map, cam);
  // (the room the camera is in masks its whole column: no snow in the air above Link indoors)
  let camIndoors = false;
  for (const r of rs) {
    if (inRoomXZ(r, cam) && cam.y > r.floor - 0.3 && cam.y < r.camTop) {
      r.effTop = Math.max(r.top, cam.y + BAND_UP + BOX_Y / 2 + 1);
      camIndoors = true;
    }
  }
  if (camIndoors) {
    const i = rs.findIndex((r) => r.effTop > r.top);
    if (i > 0) rs.unshift(rs.splice(i, 1)[0]);
  }

  // The pool chases its target a few dozen cards a frame. Only the living count towards it (counting the fading too would
  // thin and thicken a steady storm); those still fading out may add up to OVER, and one barely begun is taken back.
  let living = 0;
  for (const f of flakes) if (f.retireA < 0) living++;
  let back = want - living;
  if (back > 0) for (const f of flakes) { if (back <= 0) break; if (f.retireA > REVIVE) { f.retireA = -1; back--; living++; } }
  let made = 0;
  while (!failed && living < want && flakes.length < want + OVER && made < GROW) {
    const nf = makeFlake(cam, rs);
    made++;
    if (!nf) break;
    flakes.push(nf); living++;
  }
  let over = living - want;
  if (over > 0) {
    let shed = 0;
    for (const f of flakes) { if (over <= 0 || shed >= SHED) break; if (f.retireA < 0 && f.enterA >= 1) { f.retireA = 1; over--; shed++; } }
    if (over > 0) for (const f of flakes) { if (over <= 0 || shed >= SHED) break; if (f.retireA < 0) { f.retireA = 1; over--; shed++; } }
  }
  if (!flakes.length) return;
  const vis = 0.35 + 0.65 * amount;   // the storm's weight: thin storms read lighter, not just fewer

  const half = { x: BOX_X / 2, y: BOX_Y / 2, z: BOX_Z / 2 };

  for (let i = flakes.length - 1; i >= 0; i--) {
    const f = flakes[i];
    // fades: a made card comes in, a retiring one (retireA from -1 to 1) goes out and is released at nothing
    if (f.enterA < 1) f.enterA = Math.min(1, f.enterA + dt * FADE_IN);
    if (f.retireA > 0) {
      f.retireA = Math.max(0, f.retireA - dt * FADE_OUT);
      if (f.retireA === 0) { try { f.shape?.release(); } catch { /* gone already */ } flakes.splice(i, 1); continue; }
    }
    const outA = f.retireA < 0 ? 1 : f.retireA;   // 1 while it lives, easing down once it is let go

    // work at a rate set by distance: flakes near the camera (where the eye reads them) move every frame, ones
    // further out every second or fourth frame with the time they held - a whiteout pays for the near third only
    const dx = f.x - cam.x, dy = f.y - cam.y, dz = f.z - cam.z;
    const d2 = dx * dx + dy * dy + dz * dz;
    const every = d2 < 100 ? 1 : d2 < 324 ? 2 : 4;
    f.acc += dt; f.t++;
    if (f.t % every !== 0) continue;
    const step = f.acc; f.acc = 0;

    // advance in world space; the box itself only bounds, it never drags the flakes along. The far tiers ride plain
    // wind: the sway's sines, and the room tests (the Market alone has twenty room boxes), only run near the camera,
    // where the eye reads the drift and the walls matter - far flakes are hidden by occlusion anyway
    f.y -= f.fall * step;
    if (every === 1) {
      f.x += (WIND_X + Math.sin(f.phase + seconds * f.rate) * f.sway) * step;
      f.z += (WIND_Z + Math.cos(f.phase * 1.7 + seconds * f.rate * 0.8) * f.sway * 0.6) * step;
    } else {
      f.x += WIND_X * step;
      f.z += WIND_Z * step;
    }

    // outside the box, anywhere: set again within it (a steady column, not a spout)
    const ox = Math.abs(f.x - cam.x) - half.x, oy = f.y - (cam.y + BAND_UP), oz = Math.abs(f.z - cam.z) - half.z;
    if (ox > 0 || oz > 0 || oy < -half.y || oy > half.y) {
      for (let tries = 0; tries < 8; tries++) {
        f.x = cam.x + (rnd() * 2 - 1) * half.x;
        f.z = cam.z + (rnd() * 2 - 1) * half.z;
        f.y = cam.y + BAND_UP + (rnd() * 2 - 1) * half.y * 0.9;
        if (!inRoom(rs, f)) break;
      }
      f.fall = 0.7 + rnd() * 1.1;
      f.sway = 0.15 + rnd() * 0.35;
      f.phase = rnd() * 6.283; f.rate = 0.5 + rnd() * 1.2;
      f.acc = 0;
      f.roomA = inRoom(rs, f) ? 1 : 0;   // (a new place, not a walk through a door: nothing to ease)
    }

    // how visible: the storm's weight, the box's edge, the camera's near side, indoors or out, and the card's own fades
    const edge = Math.min(1, Math.max(0, (half.x - Math.abs(f.x - cam.x)) / EDGE)) *
                 Math.min(1, Math.max(0, (half.z - Math.abs(f.z - cam.z)) / EDGE)) *
                 Math.min(1, Math.max(0, (half.y - Math.abs(oy)) / EDGE));
    const near = d2 >= NEAR_FULL * NEAR_FULL ? 1 : Math.max(0, (Math.sqrt(d2) - NEAR) / (NEAR_FULL - NEAR));
    // With the camera outdoors, skip this room test at 12 m and beyond to keep the per-flake cost down.
    // With the camera indoors, test every flake: a long hall can still enclose distant flakes.
    const indoors = (camIndoors || d2 < 144) && inRoom(rs, f) ? 1 : 0;
    f.roomA += Math.max(-step * 3, Math.min(step * 3, indoors - f.roomA));
    const b = f.base * edge * near * (1 - f.roomA) * f.enterA * outA;
    const byte = Math.round(Math.max(0, Math.min(1, b * vis)) * 255);

    if (!f.shape) continue;
    try {
      f.shape.moveTo({ x: f.x, y: f.y, z: f.z });
      if (byte !== f.byteLast) { f.shape.setStyle({ color: COLS[byte] }); f.byteLast = byte; }
    } catch (e) {
      // This card is gone (the engine's own budget, or the map taken away under it). Let it go the way every other
      // card goes: a shapeless entry left living would hold its place in the target forever, and the storm would
      // stay one card thin without ever making its replacement.
      log.error(`snow fall: a card: ${e}`);
      f.shape = null;
      f.retireA = 1;
    }
  }
}

function makeFlake(cam: Vec3, rs: RRoom[]): Flake | null {
  let x = cam.x, y = cam.y + BAND_UP, z = cam.z;
  for (let tries = 0; tries < 8; tries++) {
    x = cam.x + (rnd() * 2 - 1) * (BOX_X / 2);
    z = cam.z + (rnd() * 2 - 1) * (BOX_Z / 2);
    y = cam.y + BAND_UP + (rnd() * 2 - 1) * (BOX_Y / 2) * 0.9;
    if (!inRoom(rs, { x, y, z })) break;
  }
  const f: Flake = {
    x, y, z,
    fall: 0.7 + rnd() * 1.1, sway: 0.15 + rnd() * 0.35, phase: rnd() * 6.283, rate: 0.5 + rnd() * 1.2,
    size: 0.06 + rnd() * 0.09, base: 0.75 + rnd() * 0.25, roomA: inRoom(rs, { x, y, z }) ? 1 : 0, enterA: 0, retireA: -1,
    byteLast: -1, acc: 0, t: 0, img: flakes.length % IMAGES.length, shape: null,
  };
  try {
    f.shape = gfx.world.billboard({ x: f.x, y: f.y, z: f.z }, {
      image: IMAGES[f.img], size: f.size, color: TINT + "00", occlude: "hide",
      maxDistance: SEEN, fade: SEEN_FADE,
    });
  } catch (e) {
    // No room for one more card: the primitives are shared with the strings of lights, which keep their share (see
    // src/lights/strings.ts BUDGET). Say it once, keep the cards already out falling, and ask again in a few seconds rather than
    // freeze the storm until the player changes map.
    log.error(`snow fall: the cards: ${e}`);
    failed = true; failedAt = sec;
    return null;
  }
  return f;
}

function release(): void {
  for (const f of flakes) { try { f.shape?.release(); } catch { /* gone already */ } }
  flakes = [];
}
