// Benchmark, a system mod (#2501): the same short run through demanding areas, timed, so players compare settings and
// PCs. The Graphics tab's Benchmark rows start one (the game starts again into it, then back into the player's game
// with the results window); `longshot-builder play --benchmark` starts one from a command line and prints its results.
//
// A start is a benchmark run or a player's game, never both (`benchmark.run()`): a run is driven by run.ts; a player's
// game has the rows' buttons, and shows the results of a run the menu asked for once, as it starts.

import benchmark from "longshot/benchmark";
import log from "longshot/log";
import settings, { changed } from "longshot/settings";
import storage from "longshot/storage";
import { after } from "longshot/time";
import { showResults, showStopped } from "./results.tsx";
import { drive, stopRun, takeStopped } from "./run.ts";
import { presetOf } from "./script.ts";

/** The newest kept results, or null. */
function newest(): Record<string, unknown> | null {
  const h = storage.global.get("history");
  return Array.isArray(h) && h[0] && typeof h[0] === "object" ? (h[0] as Record<string, unknown>) : null;
}

const run = benchmark.run();
if (run) {
  // (whatever goes wrong ends the run: never a run left waiting)
  drive(run).catch((e: unknown) => { stopRun(run, `The benchmark failed: ${String(e)}`); });
} else {
  changed.on("run_benchmark", () => {
    const v: unknown = settings.get("benchmark_preset");
    if (!benchmark.request(1, presetOf(typeof v === "number" ? v : 2)))
      log.warn("benchmark: the game could not start again into the benchmark");
  });
  // (Last results shown only once a run has left some: the history only grows in a benchmark run, before this start)
  settings.set("benchmark_has_results", newest() !== null);
  changed.on("last_benchmark", () => {
    const r = newest();
    if (r)
      showResults(r);
    else
      log.info("benchmark: no results yet");
  });
  // (a run the menu asked for that stopped, back in the player's game: why, once)
  const stopped = takeStopped();
  if (stopped !== null)
    after(1, () => {
      try {
        showStopped(stopped);
        log.info("benchmark: the last run's stop shown");
      } catch (e) {
        log.warn(`benchmark: the stopped window could not open: ${String(e)}`);
      }
    });
  // (a run the menu asked for, back in the player's game: its results, once)
  if (storage.global.get("unseen") === true) {
    storage.global.set("unseen", false);
    const r = newest();
    if (r)
      after(1, () => {
        try {
          showResults(r);
          log.info("benchmark: the last run's results shown");
        } catch (e) {
          log.warn(`benchmark: the results window could not open: ${String(e)}`);
        }
      });
  }
}
