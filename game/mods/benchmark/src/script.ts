// The benchmark's script (#2501): the areas in their order, and what Link does in each while it is measured. One
// pass is every area once; a run of several passes goes round them again. The same for every run, so two runs compare.

/** The benchmark's own version, in every result: raised when the script, the areas or the numbers change, so results of
 *  two versions are known not to compare. mod.toml's `version` is the same (a mod cannot read its own manifest). */
export const BENCHMARK_VERSION = "0.1";

/** What Link does for a step: stands still, or runs forward (the left stick held up, the camera behind him). */
export type StepKind = "idle" | "forward";

/** One step of an area's measured stretch. */
export interface Step {
  readonly kind: StepKind;
  readonly seconds: number;
}

/** An area: its name in the results, and the Debug tab's destination the benchmark teleports to. */
export interface Area {
  readonly name: string;
  readonly destination: string;
  /** A route played in place of the travel and the steps (`routes/<route>.jsonl`, `benchmark.play`): Link moved by
   *  a recording of a player's, measured in every map it plays in (a row each), or only in `maps` when given. */
  readonly route?: string;
  readonly maps?: readonly string[];
}

/** The areas, in order: the Market's crowd, the open field as Link comes out of the Market, then Zora's Domain played
 *  by a recorded route. */
export const AREAS: readonly Area[] = [
  { name: "Market", destination: "Market" },
  { name: "Hyrule Field (Market side)", destination: "Hyrule Field (Market side)" },
  { name: "Zora's Domain", destination: "Zora's Domain", route: "zora-domain" },
];

/** The longest a route may play, in seconds, before the run is stopped. */
export const ROUTE_MAX_S = 600;

/** Each area's measured stretch: 10 s still, 5 s forward, 10 s still, 5 s forward, 10 s still. */
export const STEPS: readonly Step[] = [
  { kind: "idle", seconds: 10 },
  { kind: "forward", seconds: 5 },
  { kind: "idle", seconds: 10 },
  { kind: "forward", seconds: 5 },
  { kind: "idle", seconds: 10 },
];

/** Seconds after an area is in play (and its clock set to noon) before it is measured: the arrival's own settling, its
 *  first streaming and the light's change. Not measured; a shader built later still counts. */
export const SETTLE_S = 3;

/** Seconds after each load on a route (its start's teleport, a door, a loading zone) before its frames count: the
 *  arrival's streaming and shader building belong to the load, not to the place. */
export const ROUTE_SETTLE_S = 2;

/** A route's maps as the results name them; a map not here is named by its id. */
export const MAP_NAMES: Readonly<Record<string, string>> = {
  ZoraDomain_Child: "Zora's Domain",
  ZoraRiver_Child: "Zora's River",
  ZoraFountain_Child: "Zora's Fountain",
  KokiriForest_Child: "Kokiri Forest",
  HyruleField_Child: "Hyrule Field",
  Market_Child: "Market",
};

/** The measured stretch's length, in seconds. */
export const MEASURED_S = STEPS.reduce((sum, s) => sum + s.seconds, 0);

/** The step `seconds` into an area's measured stretch: its index, or -1 before it and past its end. */
export function stepAt(seconds: number): number {
  if (!(seconds >= 0))
    return -1;
  let start = 0;
  for (let i = 0; i < STEPS.length; i++) {
    start += STEPS[i]!.seconds;
    if (seconds < start)
      return i;
  }
  return -1;
}

/** The presets the menu's Benchmark settings row offers, after "Your settings" (its index 0): as `benchmark.request`
 *  names them. */
export const PRESETS = ["720p", "1080p", "1440p", "4k"] as const;

/** The preset of the row's value (0: the player's own settings, `""`). */
export function presetOf(choice: number): string {
  return PRESETS[choice - 1] ?? "";
}
