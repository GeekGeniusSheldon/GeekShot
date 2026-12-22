// Snow lying on whatever faces the sky, on the outdoor maps: a coat (gfx.coat), which the game draws inside its own
// materials, so the snow takes the scene's sun, shadows and lamps, and lies on what is drawn (tiles, treetops, flower
// boxes). It keeps itself off the characters and the water, and off what the game's collision has a roof over.
//
// The maps' rooms (a shop, a house) are inside the same maps as the streets. data/rooms.json has them as boxes, from the
// game's own interior models (tools/interiors.py), and they are named to the coat as shelters: bare from the first frame
// on a map, before the game has looked at what is over them. A room's "passage" is its way in, a narrower strip past its
// end. Up to its "top" alone: the roofs over it keep their snow.

import gfx from "longshot/gfx";
import log from "longshot/log";
import settings from "longshot/settings";
import type { Coat, GameState } from "longshot";
import { roomsOf, shelters } from "../rooms.ts";
import { gate } from "./maps.ts";

const SNOW = "#c2ccd3";
let coat: Coat | null = null;
let lying = "";   // the map the coat lies on now ("" none)
let refused = "";   // the map it was refused on ("" none): asked again on the next one

// The coat follows the map at once, behind the load's black, and the switches over a second. Where none lies the coat is
// given back, so that another mod's can lie.
function lie(to: string, atOnce: boolean): void {
  if (to !== refused) refused = "";
  if (!to && !lying && coat) {   // (gone at once the frame before)
    coat.release();
    coat = null;
  }
  if (to === lying || refused) return;
  const fade = atOnce ? 0 : 1;
  try {
    if (!to) {
      if (atOnce) {
        coat?.set({ amount: 0, fade });   // (a release fades: it follows on the next frame)
      } else {
        coat?.release();   // (over a second)
        coat = null;
      }
    } else {
      const options = { amount: 1, color: SNOW, fade, shelters: shelters(roomsOf(to)) };
      if (coat) coat.set(options);
      else coat = gfx.coat(options);
    }
    lying = to;
  } catch (e) {
    // (a change refused would leave the last map's snow: none at all, then)
    coat?.release();
    coat = null;
    lying = "";
    refused = to;
    log.warn(`snow: it cannot lie here: ${e}`);
  }
}

let map: string | null = null;     // the map of the last frame, null over a load and while the event is off
let snowy = false;                 // whether it is one the mod snows on, asked as it loads
let loaded = false;                // whether the frame before was in a load: the first one after it is still the load's
let stood: string | null = null;   // the game's own map last frame, whether the event is on or not

/** Each frame: `here` is the map, null over a load and while the event is off. */
export function updateLying(here: string | null, g: GameState): void {
  if (here !== map) {
    map = here;
    snowy = here !== null && gate(here);
    if (snowy) log.info(`snow: ${here}`);
  }
  const moved = g.loading || loaded || g.map !== stood;
  loaded = g.loading;
  stood = g.map;
  // (its own switch, live: the snow melts where the player stands, as it does when the event ends there)
  lie(here && snowy && settings.get("lie_snow") !== false ? here : "", moved);
}
