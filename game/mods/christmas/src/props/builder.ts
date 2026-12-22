// The props builder: a minimal in-game level editor for the event config. F6 turns it on and gives you a free
// camera (src/editor/fly.ts). A translucent ghost of the chosen prop stands where the middle of the screen meets the
// game's collision. MouseLeft places it and MouseRight removes the aimed placement. Q and E turn, the wheel sizes,
// and F8 tilts in 15-degree steps: all three adjust the ghost unless you pick up a placement with R first. [ and ]
// choose the prop. Edits are saved in the mod's storage (src/props/store.ts) and logged. Use tools/merge-event-config.py
// to fold stored edits into data/props.json for the event. Changing maps turns the builder off, as in the lights helper.

import game from "longshot/game";
import gfx from "longshot/gfx";
import log from "longshot/log";
import settings from "longshot/settings";
import { tGame } from "longshot/i18n";
import { h, mount, styles, Text, type Mounted } from "longshot/ui";
import type { PauseMenuButton, Vec3, WorldShape } from "longshot";
import palette from "../../data/palette.json" with { type: "json" };
import { eventOn } from "../event.ts";
import { Aim } from "../editor/aim.ts";
import { bind, device, faces } from "../editor/input.ts";
import { fit } from "../editor/label.ts";
import { Session } from "../editor/session.ts";
import { add, all, near, remove, retune, spotOf, type Place } from "./store.ts";
import { boundsOf, modelOf, setGhost, trianglesOf, uncounted, usedTriangles } from "./models.ts";
import { tintFor } from "./ambient.ts";

// The readout in the corner while building
const HUD_STYLE = styles({
  readout: { fontSize: 32, font: "game", fontVariantNumeric: "tabular", color: "#ffffff", background: "#000000a0", padding: 12, borderRadius: 8 },
}).readout;

type PaletteEntry = { prop: string; label: string; scale?: number };
const ITEMS = palette as PaletteEntry[];
const currentItem = (): PaletteEntry => ITEMS[item];
// (off as shipped, and while the event is: its keys and its pause menu button do nothing then)
const editorEnabled = () => settings.get("props_editor") === true && eventOn();

const REACH = 80;       // metres the aim ray reaches
const OUT = 0.04;       // metres out from the surface a placement goes
const NEAR = 0.6;       // metres from a placement's spot that grabs it for pick up and remove; props may sit
                        // closer than this and still have room to place between them, and the glow frame shows
                        // which placement a press would actually take
const TURN = 15;        // degrees a turn key steps
const SIZE = 1.15;      // ...and a size key steps by
const MIN_SIZE = 0.3;
const MAX_SIZE = 4;
const BOX = 0.06;       // the aim box's half-size, a bit smaller than the lights helper's

let item = 0;                       // the palette index the ghost shows
let ghostYaw = 0;
let ghostPitch = 0;
let ghostScale = 1;
let aimed: Place | null = null;      // the placement the ghost stands on: what a press picks up or removes
let selected: Place | null = null;   // the one picked up: turn, tilt and size change it, else the ghost

let box: WorldShape | null = null;
let label: WorldShape | null = null;
let ring: WorldShape | null = null;
let frame: WorldShape | null = null; // glow wireframe hugging the placement a press would take
let frameFor = "";                   // the placement id that frame belongs to
let ghost: WorldShape | null = null;
let hud: Mounted | null = null;
let hudText = "";               // the readout's last text: only a change re-sends it
let ghostRequest: { name: string } | null = null;
let ghostTint = "#ffffff"; // the ambient tint the ghost currently wears

function clearGhost() {
  ghostRequest = null;
  ghost?.release();
  ghost = null;
  setGhost([]);
}

async function showGhost(name: string) {
  if (ghostRequest?.name === name && ghost) return;
  clearGhost();
  // a name can come round again before its first load finishes, so only this request can draw it
  const request = { name };
  ghostRequest = request;
  setGhost([name]);
  try {
    const model = await modelOf(name);
    if (ghostRequest !== request) return;
    if (!session.map || trianglesOf(name) === null || usedTriangles(session.map) > TRI_LIMIT) {
      clearGhost();
      return;
    }
    ghost = gfx.world.model(model, { x: 0, y: -1000, z: 0 }, {
      color: "#ffffff80", occlude: "none", maxDistance: 120, yaw: ghostYaw, pitch: ghostPitch, scale: ghostScale,
    });
  } catch (e) {
    if (ghostRequest !== request) return;
    clearGhost();
    log.warn(`props builder: no preview for ${name}: ${e}`);
  }
}

function showItem() {
  const it = currentItem();
  ghostScale = it.scale ?? 1;
  void showGhost(it.prop);
}

function pick(step: number) {
  const count = ITEMS.length;
  item = (item + step + count) % count;
  showItem();
}
function clear() {
  box?.release();
  label?.release();
  ring?.release();
  frame?.release();
  box = label = ring = frame = null;
  frameFor = "";
  clearGhost();
}

function ended() {
  selected = aimed = null;
  ghostYaw = ghostPitch = 0;
  noRoomFor = 0;
  try {
    hud?.unmount();
  } catch {
    /* already gone */
  }
  hud = null;
  hudText = "";
}

const style = (color: string) => ({ color, width: 2, occlude: "fade" as const, maxDistance: REACH + 20 });

// The readout: the map, its placements and what they take of the triangles one mod may draw at once (crates/api gfx.rs)
const TRI_LIMIT = 200_000;
const group = (n: number) => n.toString().replace(/\B(?=(\d{3})+(?!\d))/g, ",");
let noRoomFor = 0;           // frames left to say why the last prop was turned away
let refusal = "";
function hudReadout(map: string): string {
  const used = group(usedTriangles(map));
  const count = all().filter((p) => p.map === map).length;
  return `${map.replace(/_/g, " ")} · ${count} placement${count === 1 ? "" : "s"} · ${used} / ${group(TRI_LIMIT)} tri` +
    (noRoomFor > 0 ? ` · ${refusal}` : "");
}
function hudShow(map: string) {
  if (noRoomFor > 0) noRoomFor--;
  const text = hudReadout(map);
  if (!hud) {
    try {
      hud = mount(h(Text, { style: HUD_STYLE }, text), { surface: "hud", region: "bottom-left", id: "props-budget", anchor: "start" });
      hudText = text;
    } catch (e) {
      log.warn(`props builder: no screen readout: ${e}`);
    }
    return;
  }
  if (text === hudText) return;
  hudText = text;
  try {
    hud.update(h(Text, { style: HUD_STYLE }, text));
  } catch {
    hud = null; // the mount went stale: the next frame makes a new one
  }
}

function draw(aim: Vec3 | null) {
  const map = session.map;
  if (map) hudShow(map);
  aimed = aim && map ? near(map, aim, NEAR) : null;
  if (!aim || !map) {
    for (const s of [box, label, ring, ghost, frame]) s?.setVisible(false);
    return;
  }
  const onHit = session.aim.hit !== null;
  const boxColor = selected && aimed === selected ? "#40c0ff" : onHit ? "#40ff70" : "#ffb030";
  const lo = { x: aim.x - BOX, y: aim.y - BOX, z: aim.z - BOX };
  const hi = { x: aim.x + BOX, y: aim.y + BOX, z: aim.z + BOX };
  if (!box) box = gfx.world.box(lo, hi, style(boxColor));
  else {
    box.setPoints(lo, hi);
    box.setStyle(style(boxColor));
  }
  box.setVisible(true);
  if (!ring) ring = gfx.world.circle(aim, 0.3, { ...style("#ffffffa0"), width: 1 });
  else ring.moveTo(aim);
  ring.setVisible(true);

  const it = currentItem();
  const at = aimed;
  const cur = selected ?? at;
  const yaw = cur?.yaw ?? ghostYaw;
  const pitch = cur?.pitch ?? ghostPitch;
  const scale = cur?.scale ?? ghostScale;
  if (ghost) {
    ghost.moveTo(aim);
    ghost.setRotation({ yaw: ghostYaw, pitch: ghostPitch, roll: 0 });
    ghost.setScale(ghostScale);
    ghost.setVisible(true);
    const tint = `${tintFor(map, aim)}a6`;   // (the light of where it stands, as the prop will wear, and seen through)
    if (tint !== ghostTint) {
      ghostTint = tint;
      ghost.setStyle({ color: tint });
    }
  }
  // The frame around what a press would pick up or remove: orange, or blue while it is picked up
  const fr = selected ?? at;
  const frId = fr?.id ?? "";
  if (frameFor !== frId) {
    frame?.release();
    frame = null;
    frameFor = frId;
  }
  if (fr) {
    const d = boundsOf(fr.prop);
    const a = spotOf(fr);
    if (d && a) {
      const s = fr.scale ?? 1;
      const flo = { x: a.x + d.min.x * s, y: a.y + d.min.y * s, z: a.z + d.min.z * s };
      const fhi = { x: a.x + d.max.x * s, y: a.y + d.max.y * s, z: a.z + d.max.z * s };
      const fs = { color: fr === selected ? "#40c0ff" : "#ff9020", width: 3, occlude: "fade" as const, maxDistance: REACH + 20 };
      if (!frame) frame = gfx.world.box(flo, fhi, fs);
      else {
        frame.setPoints(flo, fhi);
        frame.setStyle(fs);
      }
      frame.setVisible(true);
    }
  } else if (frame) frame.setVisible(false);
  const padish = device() !== "keyboard";
  const [placeBtn, removeBtn] = faces();
  const text = fit([
    selected ? `${selected.prop} picked up` : at ? `${at.prop} here` : it.label,
    `yaw ${Math.round(((yaw % 360) + 360) % 360)}° pitch ${Math.round(((pitch % 360) + 360) % 360)}° x${scale.toFixed(2)}`,
    padish
      ? selected ? `X: let go · ${removeBtn}: remove` : at ? `X: pick up · ${removeBtn}: remove` : `${placeBtn}: place · X: pick up`
      : selected ? "R: let go" : at ? "R: pick up · right: remove" : "click: place",
    padish ? "dpad: prop/turn · L/R: size · Y: tilt" : "[]: prop · wheel: size · F8: tilt",
  ]);
  const over = { x: aim.x, y: aim.y + 0.55, z: aim.z };
  if (!label) {
    label = gfx.world.billboard(over, { text, pixels: 20, color: "#ffffff", background: "#000000a0", occlude: "none", maxDistance: REACH + 20 });
  } else {
    label.moveTo(over);
    label.setText(text);
  }
  label.setVisible(true);
}

const session = new Session("props", "props builder", new Aim("props builder", REACH, OUT), {
  enabled: editorEnabled,
  taken: () => { if (!ghostRequest) showItem(); },
  draw, clear, ended,
  changed: () => {
    try {
      menu?.setLabel(tGame(session.on || session.wanted ? "Build mode: on" : "Build mode: off"));
    } catch {
      /* the label is a courtesy */
    }
  },
});
session.toggle(bind("build_toggle"));

// The pause menu has two slots for mods, so its button is there only while editing is allowed. A slot that is taken is
// asked for again every few seconds: the mod in it may be switched off.
let menu: PauseMenuButton | null = null;
let menuIn = 0;           // seconds until it is asked for
let menuRefused = false;  // (said once)
function menuButton(dt: number): void {
  const wanted = editorEnabled();
  if (!wanted) {
    menu?.release();
    menu = null;
    menuIn = 0;
  } else if (!menu && (menuIn -= dt) <= 0) {
    menuIn = 5;
    try {
      menu = game.pauseMenu.addButton({ label: tGame("Build mode: off") });
      menu.pressed.on(() => session.ask());
    } catch (e) {
      if (!menuRefused) log.warn(`props builder: no pause menu button: ${e}`);
      menuRefused = true;
    }
  }
}

session.press(bind("props_place_mark"), () => {
  const { map, at: aim } = session;
  if (!map || !aim || aimed) return;   // (none on top of another)
  const at = { x: +aim.x.toFixed(3), y: +aim.y.toFixed(3), z: +aim.z.toFixed(3) };
  const it = currentItem();
  // the new placement costs one copy even if the preview was cleared or could not load
  const carry = trianglesOf(it.prop);
  const cost = usedTriangles(map) + (ghostRequest?.name === it.prop ? 0 : carry ?? 0);
  const loading = carry === null || uncounted(map);
  if (loading || cost > TRI_LIMIT) {
    if (cost > TRI_LIMIT) clearGhost();
    log.warn(`props builder: ${it.prop} in ${map}: ${cost} triangles${loading ? " and props not loaded yet" : ""}, against the ${TRI_LIMIT} a mod may draw at once`);
    refusal = cost > TRI_LIMIT ? "Triangle budget exceeded" : "Not every prop here has loaded yet";
    noRoomFor = 240; // about four seconds of builder frames
    return;
  }
  // the hang needs the preview's space if there is no room for both copies
  const roomForGhost = cost + carry <= TRI_LIMIT;
  if (!roomForGhost) clearGhost();
  add({ map, prop: it.prop, ...at, yaw: ghostYaw, pitch: ghostPitch, scale: ghostScale });
  noRoomFor = 0;
  if (roomForGhost && !ghostRequest) void showGhost(it.prop);
});

// Turn, tilt and size change the ghost, or the placement picked up; never one the target only passes over.
session.press(bind("place_select"), () => {
  if (selected) {
    log.info(`props builder: let go of ${selected.prop}`);
    selected = null;
    return;
  }
  const p = aimed;
  if (p) {
    selected = p;
    log.info(`props builder: picked ${p.prop} to adjust`);
  }
});

session.press(bind("place_remove"), () => {
  const p = aimed;
  if (p) {
    remove(p);
    if (selected === p) selected = null;
    if (!ghostRequest) void showGhost(currentItem().prop);
  }
});

const turned = (a: number, by: number) => (((a + by) % 360) + 360) % 360;
const sized = (s: number, by: number) => Math.min(MAX_SIZE, Math.max(MIN_SIZE, s * by));
function tuned(yawBy: number, scaleBy: number, pitchBy = 0) {
  if (selected) {
    selected = retune(selected, turned(selected.yaw ?? 0, yawBy), sized(selected.scale ?? 1, scaleBy), turned(selected.pitch ?? 0, pitchBy));
    return;
  }
  ghostYaw = turned(ghostYaw, yawBy);
  ghostPitch = turned(ghostPitch, pitchBy);
  ghostScale = sized(ghostScale, scaleBy);
}
session.press(bind("turn_left"), () => tuned(-TURN, 1));
session.press(bind("turn_right"), () => tuned(TURN, 1));
session.press(bind("turn_tilt"), () => tuned(0, 1, TURN));
session.press(bind("size_up"), () => tuned(0, SIZE));
session.press(bind("size_down"), () => tuned(0, 1 / SIZE));
session.press(bind("prop_prev"), () => pick(-1));
session.press(bind("prop_next"), () => pick(1));

/** Each frame: `here` is the map, null over a load and while the event is off. */
export function updateBuilder(here: string | null, dt: number): void {
  menuButton(dt);
  session.frame(here, dt);
}
