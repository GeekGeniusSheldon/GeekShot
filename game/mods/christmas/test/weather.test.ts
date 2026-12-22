// The day plan of the falling snow (cargo test -p modtool runs these too).
import type { Tests } from "longshot/testing";
import { amountAt, planDay } from "../src/snow/weather.ts";
import schedule from "../data/schedule.json" with { type: "json" };

export default {
  "every day has as many storms as the schedule says, of its lengths and peaks, and none over another": async (_game, assert) => {
    const { day: { storms_min, storms_max }, storm } = schedule, counts = new Set<number>();
    for (let day = 1; day <= 2000; day++) {
      const { storms, falling } = planDay(day);
      counts.add(storms.length);
      for (const s of storms) {
        assert.ok(s.start >= 0 && s.start < 24 && s.dur >= storm.hours_min && s.dur <= storm.hours_max, `day ${day}`);
        assert.ok(s.peak >= storm.peak_min && s.peak <= storm.peak_max, `day ${day}`);
      }
      const inOrder = [...falling].sort((a, b) => a.start - b.start);
      for (let i = 1; i < inOrder.length; i++)
        assert.ok(inOrder[i].start >= inOrder[i - 1].start + inOrder[i - 1].dur, `day ${day}: two at once`);
    }
    assert.ok(Math.min(...counts) >= storms_min && Math.max(...counts) <= storms_max, [...counts].join());
  },

  "a storm that runs past midnight falls on without a step": async (_game, assert) => {
    let over = 0;
    for (let day = 1; day <= 200; day++) {
      const before = amountAt(day, 24 - 1e-6), after = amountAt(day + 1, 1e-6);
      assert.ok(Math.abs(before - after) < 1e-3, `day ${day}: ${before} then ${after}`);
      if (before > 0.01) over++;
    }
    assert.ok(over > 0, "some do");
  },
} satisfies Tests;
