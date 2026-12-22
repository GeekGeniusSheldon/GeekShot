// Whether and how much snow falls: the day plan's amount (src/snow/weather.ts), on the maps the mod snows on, eased.
import type { GameState } from "longshot";
import camera from "longshot/camera";
import settings from "longshot/settings";
import log from "longshot/log";
import { gate } from "./maps.ts";
import { snowfallUpdate } from "./flakes.ts";
import { amountAt, clockNow, describeDay, forceAmount, passTime } from "./weather.ts";

let map: string | null = null;        // the map of the last frame
let falls = false;                    // whether snow may fall on it, asked as it loads
let amount = 0;                       // what the cards get, easing to the plan's over a couple of seconds
let day = 0;                          // the day whose plan was logged
let ran = 0;                          // real seconds since the mod started

/** Each frame: `here` is the map, null over a load and while the event is off. */
export function updateStorm(here: string | null, g: GameState, dt: number): void {
  ran += dt;
  if (here !== map) {
    map = here;
    falls = here !== null && gate(here);
  }
  // (the bound is for a stall: no afternoon of weather in one frame)
  if (here !== null && g.mode === "play") passTime(Math.min(0.25, dt));
  const now = clockNow();
  if (falls && now.day !== day) {
    day = now.day;
    log.info(`weather: ${describeDay(day)}`);
  }
  // (the switch off: the flakes fade out where the player stands)
  const want = falls && settings.get("fall_snow") !== false ? (forceAmount() ?? amountAt(now.day, now.hour)) : 0;
  amount += Math.max(-dt / 2, Math.min(dt / 2, want - amount));
  snowfallUpdate(falls ? here : null, camera.state()?.position ?? null, Math.min(0.05, dt), ran, amount);
}
