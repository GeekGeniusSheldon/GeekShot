// "custom-enemy.Flee": a scripted component (docs/modding/behaviour.md). Below half its life, an actor runs from Link:
// each frame it is pushed away from him, as fast as FLEE m/s, for RUN seconds, then fights again. Its state is its own,
// kept by the mod's runtime by the actor's key and dropped when the actor is removed.

import { component } from "longshot/behaviour";
import log from "longshot/log";
import player from "longshot/player";

const FLEE = 6;   // metres a second
const RUN = 3;    // seconds

type Flee = { max: number | null; left: number; fled: number };

export default component<Flee>("custom-enemy.Flee", {
  rate: "frame",
  state: () => ({ max: null, left: 0, fled: 0 }),
  onSpawn(a, s) {
    s.max = a.maxLife;
  },
  onDamaged(a, s, hit) {
    if (hit.life > 0 && s.max !== null && hit.life * 2 < s.max && s.left <= 0) {
      s.left = RUN;
      s.fled++;
    }
  },
  onRemoved(a, s) {
    log.info(`${a.type} gone: it fled ${s.fled} time${s.fled === 1 ? "" : "s"}`);
  },
  onUpdate(a, s, dt) {
    if (s.left <= 0)
      return;
    s.left -= dt;
    const link = player.state()?.position, at = a.position;
    if (!link || !at)
      return;
    const dx = at.x - link.x, dz = at.z - link.z, d = Math.hypot(dx, dz) || 1;
    a.actor.setVelocity({ x: (dx / d) * FLEE, y: 0, z: (dz / d) * FLEE });
  },
});
