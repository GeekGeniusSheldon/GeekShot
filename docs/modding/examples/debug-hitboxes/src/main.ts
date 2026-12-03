// Debug Hitboxes: an outline around each enemy within 20 m of Link, drawn in the scene and seen dimmed through walls; a ring
// on the ground around Link, his sword's reach; and a floating marker over his head with his life. Built on the world layer
// (gfx.world of longshot/gfx): each shape is a handle the mod moves or releases, and an enemy's box follows its actor, so
// the game moves it every frame with no script running. TypeScript, compiled by the game as it loads it.

import type { PlayerState, Vec3, WorldShape, WorldStyle } from "longshot";
import { list } from "longshot/actors";
import game from "longshot/game";
import gfx from "longshot/gfx";
import log from "longshot/log";
import player from "longshot/player";

const RANGE = 20;      // metres from Link
const MOST = 32;       // boxes at once
const REACH = 1.8;     // the ring's radius, metres (about his sword's)
const HEAD = 2.1;      // the marker's height over his feet, metres
// (an outline around an enemy's feet, where its position is: offsets from the actor, its follow() moves them with it)
const BOX_MIN = { x: -0.6, y: 0, z: -0.6 }, BOX_MAX = { x: 0.6, y: 1.4, z: 0.6 };
const BOX_STYLE: WorldStyle = { color: "#ff5040", width: 2, occlude: "fade", maxDistance: 40 };

let ring: WorldShape | null = null, marker: WorldShape | null = null, life: string | null = null;
const boxes = new Map<string, WorldShape>();   // an enemy's key -> its box

const above = (p: Vec3, h: number): Vec3 => ({ x: p.x, y: p.y + h, z: p.z });

function linkShapes(state: PlayerState, at: Vec3) {
  if (!ring || !marker) {
    ring = gfx.world.circle(at, REACH, { color: "#40c0ff", width: 2, occlude: "fade" });
    marker = gfx.world.billboard(above(at, HEAD), { text: "Link", size: 0.25, color: "#ffe680", background: "#00000099" });
  } else {
    ring.moveTo(at);
    marker.moveTo(above(at, HEAD));
  }
  const now = state.life !== null && state.maxLife ? `Link ${state.life}/${state.maxLife}` : "Link";
  if (now !== life)
    marker.setText(now), life = now;
}

function enemyBoxes(at: Vec3) {
  const near = list({ typePrefix: "Enemy_", near: { position: at, within: RANGE }, nearest: true, limit: MOST })
    .filter((a) => a.life === null || a.life > 0);
  const keep = new Set(near.map((a) => a.key));
  for (const [key, box] of boxes)
    if (!keep.has(key)) {
      box.release();
      boxes.delete(key);
    }
  for (const a of near)
    if (!boxes.has(a.key)) {
      const box = gfx.world.box(BOX_MIN, BOX_MAX, BOX_STYLE);
      box.follow(a.actor);
      boxes.set(a.key, box);
    }
}

let since = 0;
game.update.on((f) => {
  const state = player.state();
  if (!state?.position)
    return;
  linkShapes(state, state.position);
  enemyBoxes(state.position);
  since += f && f.dt > 0 ? f.dt : 0;
  if (since >= 1) {
    since = 0;
    log.debug(`hitboxes: ${boxes.size} enemies outlined`);
  }
});
