// Seasonal events: each event's live flag, from its dates (src/events.ts), its switch and, for testing, the date
// pretended (mock_now); its switch on the Gameplay tab within its dates; and each live event's welcome, once a run.
//
// The welcome is once a run, not once a load of this mod: which events have had theirs is kept in a setting kept for
// the run (welcomed), so a map change, a reload of the mod or the event switched off and on again does not show it again.
import game, { update } from "longshot/game";
import settings, { readChanged } from "longshot/settings";
import log from "longshot/log";
import { running } from "longshot/mods";
import { EVENTS, inDates, parseMock } from "./events.ts";
import type { SeasonalEvent } from "./events.ts";
import { showWelcome } from "./welcome.tsx";

let mockSaid = "";
let ahead = 0;   // ms the date pretended was ahead of the PC's clock when it was set: it runs on from there

// The clock the dates are read by: the date pretended, when one is set and reads as one, else the PC's
function clock(): Date {
  const text = String(settings.get("mock_now") ?? "").trim();
  if (!text) { mockSaid = ""; return new Date(); }
  const at = parseMock(text);
  if (text !== mockSaid) {
    mockSaid = text;
    ahead = at ? at.getTime() - Date.now() : 0;
    if (at) log.info(`seasonal events: pretending it is ${at.toString()}`);
    else log.warn(`seasonal events: "${text}" is not a date (2026-12-25, or 2026-12-25 18:00): the PC's clock it is`);
  }
  return new Date(Date.now() + (at ? ahead : 0));
}

function set(id: "welcomed" | SeasonalEvent["on" | "onNow" | "dates" | "live"], value: boolean | string): void {
  if (settings.get(id) !== value) settings.set(id, value as never);
}

function refresh(): void {
  const at = clock();
  for (const e of EVENTS) {
    const dated = inDates(e, at), on = settings.get(e.on) !== false;
    const live = dated && on;
    if (settings.get(e.live) !== live) log.info(`seasonal events: ${e.id} ${live ? "on" : "off"}${dated && !on ? " (its switch is off)" : ""}`);
    set(e.live, live);
    set(e.dates, dated);
  }
}

// Each live event's welcome, once a run, on a frame of play (not over a load or the title screen)
function welcome(): void {
  const live = EVENTS.filter((e) => settings.get(e.live) === true && running(e.mod));
  if (!live.length) return;
  const s = game.state();
  if (s.mode !== "play" || s.loading || !s.map) return;
  const done = String(settings.get("welcomed") ?? "").split(",").filter((x) => x);
  for (const e of live) {
    if (done.includes(e.id)) continue;
    showWelcome(e.id, e.welcome);
    done.push(e.id);
    set("welcomed", done.join(","));
    log.info(`seasonal events: ${e.id}'s welcome shown`);
    return;                                    // (one at a time: another live event's waits for the next frame)
  }
}

refresh();
settings.changed.on("mock_now", refresh);
for (const e of EVENTS) {
  // The Gameplay tab's row follows the switch at the start and when the switch changes, never in refresh(): `changed` is
  // told after the frame's update, so the refresh of that frame would take back a press it has not heard of yet.
  const follow = () => set(e.onNow, settings.get(e.on) !== false);
  follow();
  settings.changed.on(e.on, ({ by }) => { if (by !== "mod") follow(); refresh(); });
  settings.changed.on(e.onNow, ({ by }) => {
    if (by === "mod") return;
    set(e.on, settings.get(e.onNow) !== false);
    refresh();
  });
}
// The switch on the event's own mod's page, pressed: that mod follows this one's switch (its src/event.ts), and this one
// follows that. A switch already the same stays as it is, so neither answers the other's answer.
readChanged.on(({ mod, id, value }) => {
  const e = EVENTS.find((x) => x.mod === mod && x.onMod === id);
  if (!e || typeof value !== "boolean" || value === (settings.get(e.on) !== false)) return;
  set(e.on, value);
  set(e.onNow, value);
  refresh();
});
let since = 0;
update.on((f) => {
  since += f.dt;
  if (since >= 1) { since = 0; refresh(); }    // (a date turns over while the game runs)
  welcome();
});
