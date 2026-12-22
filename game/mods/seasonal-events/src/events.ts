// The seasonal events and their dates. An event's settings are in mod.toml: its switch, the same switch for the
// Gameplay tab, whether it is within its dates, and `live`, which its mods read. Its dates are a month and day to a month
// and day, both days included, and may run over the new year. Add an event here, its four settings, its heading
// (game/mods/menu/src/layout.ts, seasonal_events_page), and its welcome's text.

export interface SeasonalEvent {
  readonly id: string;            // its heading on the Seasonal events page, and its key in `welcomed`
  readonly on: "christmas_event";         // its switch, on the Seasonal events page
  readonly onNow: "christmas_event_now";  // the same switch at the top of the Gameplay tab, shown within its dates
  readonly dates: "christmas_dates";      // whether it is within its dates
  readonly mod: string;           // the mod that is the event: no welcome while the player has it switched off
  readonly onMod: string;         // the same switch on that mod's own page (its setting, named in mod.toml's `reads`)
  readonly live: "christmas_live";        // its live flag, read by its mods
  readonly from: readonly [number, number];   // [month, day], the first day
  readonly to: readonly [number, number];     // [month, day], the last day
  readonly welcome: string;       // its welcome, a key of strings/ (English as it is shown)
}

export const EVENTS: readonly SeasonalEvent[] = [
  {
    id: "christmas", mod: "system/christmas", onMod: "christmas_enabled", on: "christmas_event", onNow: "christmas_event_now", dates: "christmas_dates", live: "christmas_live",
    from: [12, 24], to: [12, 25],
    welcome: "Merry Christmas!\nLongshot's Christmas event is on.\nTurn it off with Christmas, at the top of the Gameplay tab.",
  },
];

// Whether a day of the year is within an event's dates
export function inDates(e: SeasonalEvent, at: Date): boolean {
  const day = (at.getMonth() + 1) * 100 + at.getDate();
  const from = e.from[0] * 100 + e.from[1], to = e.to[0] * 100 + e.to[1];
  return from <= to ? day >= from && day <= to : day >= from || day <= to;
}

// "2026-12-25" or "2026-12-25 18:00" (or with a T), in the PC's own time zone; null for anything else
export function parseMock(text: string): Date | null {
  const m = /^\s*(\d{4})-(\d{1,2})-(\d{1,2})(?:[ T](\d{1,2}):(\d{2}))?\s*$/.exec(text);
  if (!m) return null;
  const [y, mo, d, h, mi] = [m[1], m[2], m[3], m[4] ?? "0", m[5] ?? "0"].map(Number);
  const at = new Date(y, mo - 1, d, h, mi);
  return at.getFullYear() === y && at.getMonth() === mo - 1 && at.getDate() === d && h < 24 && mi < 60 ? at : null;
}
