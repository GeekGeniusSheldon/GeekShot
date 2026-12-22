// The day plan: what today's snowfall looks like (data/schedule.json). Each day gets its own storms, drawn from a random
// seeded by the day, so the plan stays the same across map loads and reloads and is everyone's.
//
// A day is clear with probability day.clear; otherwise it holds storms_min to storms_max storms. A storm starts at any
// hour, lasts hours_min to hours_max, and swells from light to its peak and back. It may run past midnight; none overlaps
// another, the day before's included. Its peak is a share of storm.max_cards on a log scale: light falls are common, a
// whiteout is rare. `force` pins the amount (testing), `maps` gives a map its own yes or no over src/snow/maps.ts.

import shippedSchedule from "../../data/schedule.json" with { type: "json" };

type Storm = { start: number; dur: number; peak: number };

interface Schedule {
  force: number | null;                                  // pins the amount 0..1; null asks the day plan
  day: { base_seed: number; clear: number; storms_min: number; storms_max: number };
  storm: { peak_min: number; peak_max: number; hours_min: number; hours_max: number; max_cards: number };
  maps: Record<string, boolean>;                         // a map's own yes/no, over the mod's snowy-map gate
}
const S = shippedSchedule as unknown as Schedule;

export const maxCards = () => S.storm.max_cards;
export const forceAmount = () => S.force;
export const mapAllows = (map: string): boolean | null => S.maps[map] ?? null;

const mulberry = (a: number) => () => {
  a = (a + 0x6d2b79f5) | 0;
  let t = a;
  t = Math.imul(t ^ (t >>> 15), t | 1);
  t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
};

// The weather's own clock, in hours: it runs while the player plays, a day in 12 minutes (the game's own pace), and starts
// at 6 on day 1. It is not the hour the game shows: the storms are drawn, so nothing tells the two apart.
const DAY_SECONDS = 720;
let hours = 6;

/** Seconds of play gone by. */
export const passTime = (seconds: number): void => { hours += (seconds / DAY_SECONDS) * 24; };
export const clockNow = (): { day: number; hour: number } => ({ day: Math.floor(hours / 24) + 1, hour: hours % 24 });

// A day's own storms, and with them what the day before still has running, in this day's hours: one from 20 h for 14 h
// falls here from -4 h to 10 h.
type Day = { storms: Storm[]; falling: Storm[] };
const cache = new Map<number, Day>();
const spilledFrom = (day: number): Storm[] =>
  day > 1
    ? planDay(day - 1).storms.filter((s) => s.start + s.dur > 24).map((s) => ({ ...s, start: s.start - 24 }))
    : [];

/** A day's plan; exported for the test. */
export function planDay(day: number): Day {
  const hit = cache.get(day);
  if (hit) return hit;
  // the day's own draw: the base seed folded with the day number, so each day rolls anew but repeatably
  const rng = mulberry(((S.day.base_seed * 2654435761) ^ (day * 40503)) >>> 0);
  const spill = spilledFrom(day), storms: Storm[] = [];
  if (rng() >= S.day.clear) {
    const min = S.day.storms_min;
    const want = min + Math.floor(rng() * (S.day.storms_max - min + 1));
    const gap = 0.25;
    const extraMax = S.storm.hours_max - S.storm.hours_min;
    const drawPeak = () => {
      // equal odds over equal ratios keep light falls common.
      const peak = S.storm.peak_min * Math.pow(S.storm.peak_max / S.storm.peak_min, rng());
      return Math.min(S.storm.peak_max, peak);
    };
    for (let tries = 0; tries < 8 && storms.length < want; tries++) {
      const dur = S.storm.hours_min + rng() * extraMax;
      const start = rng() * 24;                             // any hour: a long storm may run over midnight
      const clash = storms.concat(spill).some((s) => start < s.start + s.dur + gap && s.start < start + dur + gap);
      if (!clash) storms.push({ start, dur, peak: drawPeak() });
    }
    if (storms.length < min) {
      // reserve space after yesterday's spill when random placement misses the minimum. the last storm may spill too.
      let earliest = spill.reduce((hour, s) => Math.max(hour, s.start + s.dur + gap), 0);
      const minSpan = S.storm.hours_min + gap;
      if (earliest + (min - 1) * minSpan < 24) {
        storms.length = 0;
        for (let left = min - 1; left >= 0; left--) {
          const slack = 24 - earliest - left * minSpan;
          const extra = rng() * (left > 0 ? Math.min(extraMax, slack) : extraMax);
          const start = earliest + rng() * (slack - (left > 0 ? extra : 0));
          const dur = S.storm.hours_min + extra;
          storms.push({ start, dur, peak: drawPeak() });
          earliest = start + dur + gap;
        }
      }
    }
  }
  const d: Day = { storms, falling: [...storms, ...spill] };
  cache.set(day, d);
  return d;
}

export function describeDay(day: number): string {
  const { storms, falling } = planDay(day), carry = falling.length - storms.length;
  const own = storms.map((s) => `${s.start.toFixed(1)} h for ${s.dur.toFixed(1)} h, peak ${(s.peak * 100).toFixed(0)}%`);
  return `day ${day}: ${own.length ? own.join("; ") : "clear"}${carry ? `; ${carry} still running from the day before` : ""}`;
}

/** How much falls at an hour of a day, 0 to 1. */
export function amountAt(day: number, hour: number): number {
  let a = 0;
  for (const s of planDay(day).falling) {
    const x = (hour - s.start) / s.dur;
    if (x > 0 && x < 1) a += s.peak * Math.pow(Math.sin(Math.PI * x), 1.3);
  }
  return Math.min(1, a);
}
