// The two editors' free camera (src/lights/helper.ts, the lights helper; src/props/builder.ts, Build mode): the view taken from
// the game (camera.override, the claim `camera`), flown with W A S D or the left stick, Space / ZR (up) and Left Ctrl /
// ZL (down), Left Shift / LS held for faster, turned with the mouse (a pointer capture: the mouse's movement is the
// mod's while it holds the camera) or the right stick. The game gets no controller meanwhile (pad.intercept, cancelled
// each frame): Link stands where he was, and the mouse's buttons, which the game binds to Y and ZL, place things only.
// As the map editor's look mode. One editor flies at a time (src/editor/session.ts), each by its own keys.

import camera from "longshot/camera";
import { pad, pointer } from "longshot/input";
import log from "longshot/log";
import { bind } from "./input.ts";
import type { CameraOverride, PointerCapture, Subscription, Vec3 } from "longshot";

const SPEED = 4;         // metres a second
const FAST = 4;          // ...times this with Left Shift held
const LOOK = 0.08;       // degrees a mouse count turns the view

export type Editor = "lights" | "props";
const NAME = { lights: "lights helper", props: "props builder" } as const;

const keysOf = (who: Editor) => ({
  fwd: bind(`${who}_fly_forward`), back: bind(`${who}_fly_back`), left: bind(`${who}_fly_left`), right: bind(`${who}_fly_right`),
  up: bind(`${who}_fly_up`), down: bind(`${who}_fly_down`), fast: bind(`${who}_fly_fast`),
});
const keysFor = { lights: keysOf("lights"), props: keysOf("props") };

let flying: Editor | null = null;   // whose the view is
let view: CameraOverride | null = null;
let mouse: PointerCapture | null = null;
let mouseSub: Subscription | null = null;
let padHold: Subscription | null = null;
let eye: Vec3 = { x: 0, y: 0, z: 0 };
let yaw = 0;     // degrees: 0 looks along +z, 90 along +x (the game's yaw)
let pitch = 0;   // degrees, up positive
let tgt: Vec3 = { x: 0, y: 0, z: 1 };   // the target the host holds: the last one written, or the game's at the start

const look = (): Vec3 => {
  const y = (yaw * Math.PI) / 180, p = (pitch * Math.PI) / 180;
  return { x: Math.sin(y) * Math.cos(p), y: Math.sin(p), z: Math.cos(y) * Math.cos(p) };
};

/** The free camera's eye and a point ahead of it, while it flies; null when the game's camera is drawn. */
export function flyView(): { position: Vec3; target: Vec3 } | null {
  if (!view) return null;
  const d = look();
  return { position: eye, target: { x: eye.x + d.x, y: eye.y + d.y, z: eye.z + d.z } };
}

/** Takes the view from the game, where its camera is now: false when it cannot (no camera now, another mod's). */
export function flyStart(who: Editor): boolean {
  if (view) return flying === who;
  const c = camera.state();
  if (!c) return false;
  try {
    view = camera.override();
  } catch (e) {
    log.warn(`${NAME[who]}: no free camera (the camera is another mod's?): ${e}`);
    return false;
  }
  flying = who;
  eye = c.position;
  tgt = c.target;
  const d = { x: c.target.x - c.position.x, y: c.target.y - c.position.y, z: c.target.z - c.position.z };
  const l = Math.hypot(d.x, d.y, d.z) || 1;
  yaw = (Math.atan2(d.x, d.z) * 180) / Math.PI;
  pitch = (Math.asin(Math.max(-1, Math.min(1, d.y / l))) * 180) / Math.PI;
  try {
    mouse = pointer.capture();
    mouseSub = mouse.moved.on((m) => {
      yaw -= m.dx * LOOK;
      pitch = Math.max(-89, Math.min(89, pitch - m.dy * LOOK));
    });
  } catch (e) {
    log.warn(`${NAME[who]}: no mouse look: ${e}`);
  }
  try {
    padHold = pad.intercept((p) => p.cancel());
  } catch (e) {
    log.warn(`${NAME[who]}: Link is not held still: ${e}`);
  }
  log.info(`${NAME[who]}: free camera`);
  return true;
}

/** Gives the view back to the game, when it is this editor's. */
export function flyStop(who: Editor) {
  if (flying !== who) return;
  flying = null;
  mouseSub?.off();
  mouse?.release();
  padHold?.off();
  view?.release();
  [view, mouse, mouseSub, padHold] = [null, null, null, null];
}

/** Each frame while it flies: the keys and the left stick move the eye, the right stick turns the view. */
export function flyStep(dt: number) {
  if (!view || !flying) return;
  const keys = keysFor[flying];
  const h = (a: { held(): boolean } | null) => (a?.held() ? 1 : 0);
  let st: { left: { x: number; y: number }; right: { x: number; y: number } } | null = null;
  try {
    st = pad.state();
  } catch {
    st = null;
  }
  const dz = (v: number) => (Math.abs(v) < 0.12 ? 0 : v);
  const d = look();
  const flat = Math.hypot(d.x, d.z) || 1;
  // (looking along +z, +x is on the left: right is (-z, 0, x) of the flat way it faces, turned)
  const right = { x: -d.z / flat, y: 0, z: d.x / flat };
  const s = SPEED * (keys.fast?.held() ? FAST : 1) * Math.min(dt, 0.1);
  const f = h(keys.fwd) - h(keys.back) + (st ? dz(st.left.y) : 0);
  const r = h(keys.right) - h(keys.left) + (st ? dz(st.left.x) : 0);
  const u = h(keys.up) - h(keys.down);
  if (st) {
    const rx = dz(st.right.x), ry = dz(st.right.y);
    if (rx || ry) {
      yaw -= rx * 120 * Math.min(dt, 0.1);   // degrees a second at full tilt, as the game's own right stick
      pitch = Math.max(-89, Math.min(89, pitch + ry * 90 * Math.min(dt, 0.1)));
    }
  }
  const oldEye = eye;
  eye = {
    x: eye.x + (d.x * f + right.x * r) * s,
    y: eye.y + (d.y * f + u) * s,
    z: eye.z + (d.z * f + right.z * r) * s,
  };
  const newTarget = { x: eye.x + d.x, y: eye.y + d.y, z: eye.z + d.z };
  // The host refuses a position within a centimetre of the target it holds, and a target within a centimetre of the
  // eye it holds. Either write order is safe except in the one case it names: position first lands the eye on the held
  // target, target first lands the new target on the held eye. Test both distances and write in the order the host
  // will accept (if both would be refused, a full turn while stepping about a metre, park the target clear first).
  const dist = (a: Vec3, b: Vec3) => Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z);
  const eyeFirstRefused = dist(eye, tgt) < 0.011;
  const targetFirstRefused = dist(newTarget, oldEye) < 0.011;
  if (eyeFirstRefused && targetFirstRefused) {
    const cands = [d, { x: -d.x, y: -d.y, z: -d.z }, right, { x: -right.x, y: 0, z: -right.z },
      { x: 0, y: 1, z: 0 }, { x: 0, y: -1, z: 0 }];
    const at = (c: Vec3) => ({ x: oldEye.x + c.x, y: oldEye.y + c.y, z: oldEye.z + c.z });
    let side = cands[0];
    for (const c of cands) if (dist(at(c), eye) > dist(at(side), eye)) side = c;
    view.setTarget(at(side));
    view.setPosition(eye);
    view.setTarget(newTarget);
  } else if (eyeFirstRefused) {
    view.setTarget(newTarget);
    view.setPosition(eye);
  } else {
    view.setPosition(eye);
    view.setTarget(newTarget);
  }
  tgt = newTarget;
}
