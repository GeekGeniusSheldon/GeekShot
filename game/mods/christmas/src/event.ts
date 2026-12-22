// Whether the event is on: system/seasonal-events's flag (within its dates, and its switch on). Null while that mod does
// not run: off. Read by the content module too, which may hear no event: nothing here subscribes as it loads. (Another mod's setting, named in mod.toml's `reads`: not in this mod's own typed ids.)
import settings, { readChanged } from "longshot/settings";

const CHRISTMAS_LIVE = "system/seasonal-events:christmas_live";
export const eventOn = () => settings.get(CHRISTMAS_LIVE as never) === true;

// The event's switch is system/seasonal-events'; this mod's page has it too (christmas_enabled), in step with it: a press
// here is that mod's to hear (its src/main.ts), and a change there comes back here.
const CHRISTMAS_EVENT = "system/seasonal-events:christmas_event";
function follow(): void {
  const on = settings.get(CHRISTMAS_EVENT as never) as unknown;
  if (typeof on === "boolean" && on !== settings.get("christmas_enabled")) settings.set("christmas_enabled", on);
}
/** Follows the switch from here on (src/main.ts, once). */
export function followSwitch(): void {
  follow();
  readChanged.on((c) => { if (`${c.mod}:${c.id}` === CHRISTMAS_EVENT) follow(); });
}
