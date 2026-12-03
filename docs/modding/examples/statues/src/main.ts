// Statues: a few seconds after Link enters a map, the enemies near him stand still for a while, drawn as they stood
// (actors.freeze: the game skips their whole update), and Link tilts his head at them (actors.setPose: bones of his
// model turned on top of his animation) until they move again. docs/modding/actors.md#posing.
// TypeScript: the game compiles src/ as it loads it.

import type { Actor } from "longshot";
import { clearPose, freeze, list, setPose } from "longshot/actors";
import { after, mapLoaded } from "longshot/game";
import log from "longshot/log";
import { state } from "longshot/player";

/** Seconds of play after the map is entered, and how long the enemies stand still. */
const DELAY = 2;
const STILL = 5;
/** Metres from Link an enemy may be. */
const NEAR = 15;
/** The tilt of Link's head and the lean of his spine, degrees: his bones by the API's aliases (`head`, `spine`; `pose(link)`
 *  lists his model's own names too). */
const TILT = 15;
const LEAN = 5;

let statues: Actor[] = [];

mapLoaded.on(() => {
  statues = [];   // (the game took them with its map: their holds ended with them)
  after(DELAY, () => {
    const at = state()?.position;
    const [link] = list({ type: "Player", limit: 1 });
    if (!at || !link)
      return;
    statues = list({ typePrefix: "Enemy_", near: { position: at, within: NEAR } })
      .filter((e) => freeze(e.actor, true))
      .map((e) => e.actor);
    if (statues.length === 0)
      return;
    // (the whole pose in one call, taken in one frame: roll about the bone's own z axis, on top of his animation)
    setPose(link.actor, [{ bone: "head", rotation: { roll: TILT } }, { bone: "spine", rotation: { pitch: LEAN } }]);
    log.info(`${statues.length} statues`);
    after(STILL, () => {
      for (const s of statues)
        freeze(s, false);
      statues = [];
      clearPose(link.actor);
      log.info("they move again");
    });
  });
});
