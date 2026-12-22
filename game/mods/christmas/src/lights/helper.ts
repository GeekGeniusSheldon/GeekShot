// The lights' placing helper: F5, or L+R on a controller, once "Lights helper: allow editing" is on (LIGHTS.md is its
// guide). A press marks a point where the target is: the first starts a string, the next hangs it there and starts the
// one after, so that a roof's edge is followed corner by corner, until a new string is asked for. Undo takes back the
// last string of this run, or the one drawn red; the sag keys change the string being made, else the last one hung. The
// strings are kept (src/lights/strings.ts) and logged, to be copied into data/lights.json.
//
// The target is on the game's collision, not on what is drawn: a railing, a sign or a beam often has none. So it can be
// held nearer or farther along the view for a point (until the next press), and it is a small box, dimmed where the
// scene is in front of it, with a line down to the ground under it.

import world from "longshot/world";
import gfx from "longshot/gfx";
import settings from "longshot/settings";
import type { Vec3, WorldShape } from "longshot";
import { addString, type Light, MAX_SAG, pointOf, removeString, resagLast, stringAt, v3, vec } from "./strings.ts";
import { Aim } from "../editor/aim.ts";
import { bind, device, faces } from "../editor/input.ts";
import { fit } from "../editor/label.ts";
import { Session } from "../editor/session.ts";

const REACH = 80;       // metres the aim ray reaches
const OUT = 0.04;       // metres out from the surface a point is put...
const ON_TOP = 0.14;    // metres above a top (a railing's, a ledge's) a point is put: the bulbs hang ~11 cm under
                        // the cord, and 4 cm up left them inside the rail, hidden by it (only the cord showed)
const SEGMENTS = 16;    // the preview's cord
const NEAR_STRING = 0.6; // metres from a string the target may be and F9 remove that string
const SAG_STEP = 0.05;  // metres a sag key changes it by
const BOX = 0.08;       // metres from the target to its box's sides
const PUSH = 0.15;      // metres a second the keys held move it at first, plus PUSH_FAR of its distance...
const PUSH_FAR = 0.04;
const PUSH_FASTER = 3;  // ...and that much faster for each second held (a tap: a few centimetres)
const NOTCH = 0.05;     // metres a notch of the wheel moves it, plus NOTCH_FAR of its distance
const NOTCH_FAR = 0.03;
const GROUND_EVERY = 4; // frames between the rays down to the ground under it
const PICK_EVERY = 4;   // ...and between the looks through the map's strings for the one it is on

let frames = 0;
let ground: { x: number; z: number; y: number } | null = null;
let groundCasting = false;
let box: WorldShape | null = null;
let drop: WorldShape | null = null;
let ring: WorldShape | null = null;
let start: Vec3 | null = null;
let chain: Light[] = [];         // the strings hung by this building run, in order: undo takes these back only
let sag: number | null = null;     // the sag the keys set for the string being made (null: from the setting)
let note: string | null = null;    // a line for the label after a key changed the last string
let dot: WorldShape | null = null;
let label: WorldShape | null = null;
let cord: WorldShape[] = [];
let aimed: Light | null = null;  // the string the target is on (F9 removes it), while none is being made

function spacing(): number {
  const s = Number(settings.get("spacing"));
  return Number.isFinite(s) && s > 0.05 ? s : 0.3;
}

function sagOf(length: number): number {
  const v = settings.get("sag");
  const i = typeof v === "number" ? v : ["Taut", "A little", "Droopy"].indexOf(String(v));
  return Math.min(1.2, length * ([0.0, 0.03, 0.08][i] ?? 0.03));
}

function stringTo(end: Vec3) {
  const from = v3(start!), to = v3(end);
  const length = Math.hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
  return { from, to, length, bulbs: Math.max(2, Math.round(length / spacing()) + 1), sag: +(sag ?? sagOf(length)).toFixed(3) };
}

function clear() {
  for (const s of [dot, label, box, drop, ring, ...cord]) {
    try { s?.release(); } catch { /* gone already */ }
  }
  dot = label = box = drop = ring = null;
  cord = [];
  ground = null;
}

// The target pulled nearer or pushed farther, from where it is: a notch a press, and on while the key is held
const nearer = bind("place_nearer"), farther = bind("place_farther");
const step = (way: number) => {
  const now = session.aim.distance();
  session.aim.hold(now + way * (NOTCH + NOTCH_FAR * now));
};
let pushing = 0;          // frames a key has been held
let depthReady = false;   // (one held as the view is taken, a menu's direction, is let go first)
function push() {
  const back = nearer?.held(), forward = farther?.held();
  if (!depthReady) {
    depthReady = !back && !forward;
    return;
  }
  const way = (forward ? 1 : 0) - (back ? 1 : 0);
  pushing = way ? pushing + 1 : 0;
  if (!way) return;
  const now = session.aim.distance();
  session.aim.hold(now + (way * (PUSH + PUSH_FAR * now) * (1 + (PUSH_FASTER * pushing) / 60)) / 60);
}

// The ground under the target, a ray down every few frames
function probeGround(at: Vec3) {
  if (groundCasting || frames % GROUND_EVERY !== 0) return;
  groundCasting = true;
  world.ray(at, { x: at.x, y: at.y - 40, z: at.z }, { characters: false, water: true }).then(
    (h) => {
      groundCasting = false;
      if (h) ground = h.hit ? { x: at.x, z: at.z, y: h.position.y } : null;
    },
    () => {
      groundCasting = false;
    },
  );
}

const style = (color: string) => ({ color, width: 2, occlude: "fade" as const, maxDistance: REACH + 20 });

function drawTarget(at: Vec3, color: string) {
  const lo = { x: at.x - BOX, y: at.y - BOX, z: at.z - BOX }, hi = { x: at.x + BOX, y: at.y + BOX, z: at.z + BOX };
  if (!box) box = gfx.world.box(lo, hi, style(color));
  else {
    box.setPoints(lo, hi);
    box.setStyle(style(color));
  }
  box.setVisible(true);
  probeGround(at);
  // (the line down and its ring: on the ground found under where the target was a few frames ago)
  const g = ground && Math.hypot(ground.x - at.x, ground.z - at.z) < 0.5 && ground.y < at.y - BOX ? ground : null;
  if (!g) {
    drop?.setVisible(false);
    ring?.setVisible(false);
    return;
  }
  const foot = { x: at.x, y: g.y + 0.02, z: at.z };
  const under = { x: at.x, y: at.y - BOX, z: at.z };
  if (!drop) drop = gfx.world.line(under, foot, { ...style("#ffffff80"), width: 1 });
  else drop.setPoints(under, foot);
  drop.setVisible(true);
  if (!ring) ring = gfx.world.circle(foot, 0.12, { ...style("#ffffffa0"), width: 1 });
  else ring.moveTo(foot);
  ring.setVisible(true);
}

function draw(aim: Vec3 | null) {
  if (!aim) {
    aimed = null;
    for (const s of [dot, label, box, drop, ring, ...cord]) s?.setVisible(false);
    return;
  }
  const ray = session.aim, map = session.map;
  dot ??= gfx.world.billboard(aim, { color: "#ffffff", pixels: 6, occlude: "none", maxDistance: REACH + 20 });
  dot.moveTo(aim);
  dot.setVisible(true);
  // green: on what the ray met; amber: held along the view or on nothing
  const onHit = ray.held === null && ray.hit !== null;
  drawTarget(aim, onHit ? "#40ff70" : "#ffb030");
  const where = onHit ? [] : ray.held !== null ? [`held ${ray.held.toFixed(1)} m`] : ["nothing met"];
  const s = start ? stringTo(aim) : null;
  // (while no string is being made, the one the target or the sight line is on is drawn red, for undo to remove)
  if (s || !map) aimed = null;
  else if (frames % PICK_EVERY === 0) aimed = stringAt(map, aim, NEAR_STRING, ray.view, 0.5, REACH);
  const p = device() !== "keyboard", [hang, new_] = faces();
  const text = fit(aimed && !note
    ? [...where, p ? "R3: remove the red string" : "F9: remove the red string",
       p ? `${hang}: start a string` : "click: start a string", p ? "↑↓: depth" : "wheel: depth"]
    : s
    ? [...where, `${s.length.toFixed(1)} m, ${s.bulbs} bulbs, sag ${Math.round(s.sag * 100)} cm`,
       p ? `${hang}: hang` : "click: hang", p ? `${new_}: new` : "right-click: new", p ? "↑↓: depth" : "wheel: depth",
       p ? "LB/RB: sag" : "PgUp/PgDn: sag", p ? "R3: undo last" : "F9: undo last"]
    : note
    ? [note]
    : [...where, p ? `${hang}: start a string` : "click: start a string", p ? "↑↓: depth" : "wheel: depth",
       `${p ? "R3" : "F9"}: undo the last string you hung`]);
  const over = { x: aim.x, y: aim.y + 0.25, z: aim.z };
  if (!label) {
    label = gfx.world.billboard(over, {
      text, pixels: 20, color: "#ffffff", background: "#000000a0", occlude: "none", maxDistance: REACH + 20,
    });
  } else {
    label.moveTo(over);
    label.setText(text);
  }
  label.setVisible(true);
  const along = s ?? aimed;
  if (!along) {
    for (const c of cord) c.setVisible(false);
    return;
  }
  const look = { color: s ? "#ffffffc0" : "#ff3030", width: s ? 2 : 3, occlude: "fade" as const, maxDistance: REACH + 20 };
  for (let i = 0; i < SEGMENTS; i++) {
    const a = pointOf(along, i / SEGMENTS), b = pointOf(along, (i + 1) / SEGMENTS);
    if (!cord[i]) cord[i] = gfx.world.line(a, b, look);
    else {
      cord[i].setPoints(a, b);
      cord[i].setStyle(look);
    }
    cord[i].setVisible(true);
  }
}

const session: Session = new Session("lights", "lights helper", new Aim("lights helper", REACH, OUT, ON_TOP), {
  enabled: () => settings.get("lights_editor") === true,
  taken: () => { depthReady = false; pushing = 0; },
  before: () => { frames++; push(); },
  draw, clear,
  ended: () => { fresh(); aimed = null; },
});
session.toggle(bind("place_toggle"), true);
session.press(nearer, () => step(-1));
session.press(farther, () => step(1));

// The string being made let go of, and this run's undo with it
function fresh(): void {
  start = sag = note = null;
  chain = [];
}

session.press(bind("lights_place_mark"), () => {
  const { at: aim, map } = session;
  if (!aim || !map) return;
  if (start) {
    const s = stringTo(aim);
    if (s.length < 0.2) return;                       // the same point twice
    const made = { map, from: s.from, to: s.to, bulbs: s.bulbs, sag: s.sag };
    addString(made);
    chain.push(made);                                 // undo works down this run, never across the map
  } else {
    chain = [];                                       // a new run begins: the old one is off the undo list
  }
  start = aim;
  note = null;
  session.aim.held = null;                            // (held for one point only)
});

session.press(bind("place_new"), () => {
  fresh();
  session.aim.held = null;
});

function resag(by: number) {
  const { at: aim, map } = session;
  if (!map) return;
  if (start) {
    const s = aim ? stringTo(aim) : null;
    sag = Math.min(MAX_SAG, Math.max(0, (sag ?? s?.sag ?? 0) + by));
    return;
  }
  const now = resagLast(map, by);
  const p = device() !== "keyboard";
  note = now === null ? null : `the last string's sag: ${Math.round(now * 100)} cm · ${p ? "LB/RB" : "PgUp/PgDn"} · ${p ? `${faces()[1]}: new` : "click: a new one"}`;
}

session.press(bind("place_sag_up"), () => resag(SAG_STEP));
session.press(bind("place_sag_down"), () => resag(-SAG_STEP));

session.press(bind("place_undo"), () => {
  if (!start && aimed) {                              // the red string, the target on it
    removeString(aimed);
    aimed = null;
    note = null;
    return;
  }
  // (only this run's strings)
  const s = chain.pop();
  if (!s) {
    note = "nothing to undo in this string (aim at one to remove it)";
    return;
  }
  removeString(s);
  start = vec(s.from);                                // carry on from where the string taken back began
  note = null;
});

/** Each frame: `here` is the map, null over a load and while the event is off. */
export const updateHelper = (here: string | null, dt: number): void => session.frame(here, dt);
