// The Progress window's rules, apart from its drawing (main.tsx): the list the window shows, from the catalogue and the
// lines' states that longshot/progress gives (the game works the states out, once for every mod), and each line's
// texts. Pure, so the tests run it alone.
//
// The list is the launcher's Progress page's: the story's next steps first, then area by area (the area Link is in
// first, then those with something feasible, then the story's order), each area's lines by kind, what is done or
// feasible first. What it shows is one choice of three (Show: what is feasible now, what is left, or all of the game
// with what is done), whatever the line's chapter. Each line's value cell says the one thing to know
// about it, by what it is (cell()).

import type { IconName } from "longshot/ui";
import type { lists } from "longshot/progress";

/** A line of the catalogue (longshot/progress's catalogue(), what the window uses of it) */
export interface Line {
  /** Its named id, `<kind>.<area>.<name>`: its texts' key */
  id: string;
  kind: string;
  /** The game's map key it happens in */
  area: string;
  /** Where the catalogue lists it: an area key, STORY or SideQuests */
  place: string;
  chapter: number;
  /** What it gives (a key of the catalogue's rewards) */
  reward: string;
  /** The placement ids (16 hex digits) where a map has the thing: a chest, a Piece of Heart, a Gold Skulltula */
  placements: string[];
  /** Its ways to do it: each one's requirements, each met by one of its tests (the catalogue's) */
  needs?: readonly (readonly (readonly string[])[])[];
}

/** The catalogue and its lists, as longshot/progress's catalogue() and lists() give them */
export interface Catalogue {
  lines: readonly Line[];
  /** How many chapters the story has */
  chapters: number;
  /** Every key a line's place or area can be */
  places: string[];
  /** The game's areas in the order the story reaches them (one unknown goes last) */
  areas: string[];
  /** The kinds of lines, in the order an area shows them (BOSS after the chests: the view's, not the catalogue's) */
  kinds: string[];
  /** The Heart Containers' ids: heart lines the view shows apart, as BOSS (kindOf) */
  bosses: ReadonlySet<string>;
  /** The kinds whose lines say what they give by their kind or name (a Piece of Heart, a token) */
  rewardInName: ReadonlySet<string>;
  /** The kinds of reward the window filters by; the last takes what no other fits */
  rewards: string[];
  /** The lines that need a bean planted whatever the way (beanGates): each way's bean lines, one of which opens it */
  beans: ReadonlyMap<number, number[][]>;
}

/** The catalogue as the window keeps it, from longshot/progress's catalogue() (its lines, as they are) and lists();
 *  `boss` tells a Heart Container among the heart lines (shared.ts: the one with a reward of its own in its texts) */
export function catalogueOf(lines: readonly Line[], ls: ReturnType<typeof lists>, boss: (l: Line) => boolean = () => false,
  tests: readonly string[] = []): Catalogue {
  const kinds = ls.kinds.map((k) => k.key);
  kinds.splice(kinds.indexOf("chest") + 1, 0, BOSS);
  return {
    lines,
    chapters: ls.chapters.length,
    places: ls.places.map((p) => p.key),
    areas: ls.areas.map((a) => a.key),
    kinds,
    bosses: new Set(lines.filter((l) => l.kind === "heart" && boss(l)).map((l) => l.id)),
    rewardInName: new Set(ls.kinds.filter((k) => k.rewardInName).map((k) => k.key)),
    rewards: ls.rewards.map((r) => r.key),
    beans: beanGates(lines, tests),
  };
}

/** The lines a bean must be planted for, whatever the way: a bean line's test (`tests`, details()' in the catalogue's
 *  order) is the requirement the lines it grows a plant for name. For each such line, each way's bean lines (a way with
 *  two bean requirements keeps the first); a line with a way that needs no bean is not one */
export function beanGates(lines: readonly Line[], tests: readonly string[]): Map<number, number[][]> {
  const beanOf = new Map<string, number>();
  lines.forEach((l, i) => {
    if (l.kind === "bean")
      (tests[i] ?? "").split("/").filter((t) => t).forEach((t) => beanOf.set(t, i));
  });
  const out = new Map<number, number[][]>();
  if (!beanOf.size)
    return out;
  lines.forEach((l, i) => {
    if (l.kind === "bean" || !l.needs?.length)
      return;
    const ways = l.needs.map((way) => way.find((req) => req.length && req.every((t) => beanOf.has(t))));
    if (ways.every((req) => req))
      out.set(i, ways.map((req) => [...new Set(req!.map((t) => beanOf.get(t)!))]));
  });
  return out;
}

/** Whether a line waits on a bean: not done, and none of its ways has one of its beans planted (beanGates) */
export function waitsForBean(c: Catalogue, states: State[], line: number): boolean {
  const ways = c.beans.get(line);
  return !!ways && states[line] !== "done" && !ways.some((beans) => beans.some((b) => states[b] === "done"));
}

/** The view's kind of the Heart Containers (a boss's): their own group, after the chests, and the boss's icon. Their
 *  ids stay `heart.*` (the catalogue's, an API) */
export const BOSS = "boss";

/** A line's kind as the view groups it: BOSS for a Heart Container, else the catalogue's */
export const kindOf = (c: Catalogue, l: Line): string => (c.bosses.has(l.id) ? BOSS : l.kind);

/** A line's state now, as longshot/progress's states() says it: "available", not done and feasible now (one of its
 *  paths has every requirement met) */
export type State = "done" | "available" | "locked";

/** Each kind's built-in icon (longshot/ui's Icon names): the lines the game's map screen has no icon of (mapIconOf), and
 *  the corner panel's and the marks' */
export const KIND_ICONS: Record<string, IconName> = {
  story: "flag", quest: "flag", minigame: "clock", trade: "rupee", chest: "key", heart: "heart", fairy: "plus",
  bean: "dot", poe: "eye", skulltula: "star", [BOSS]: "heart",
};

/** One of the game's map screen's icons (`<Icon mapIcon>`), and its taken variant (the same picture with the game's
 *  check mark) when the game has one */
export interface MapIcon {
  icon: string;
  taken: string | null;
}

const icon = (name: string, taken: string | null = null): MapIcon =>
  ({ icon: `MapIcon${name}`, taken: taken && `MapIcon${taken}` });

/** The map screen's icon of each kind that has one */
const KIND_MAP_ICONS: Record<string, MapIcon> = {
  chest: icon("Treasure_00", "Treasure_01"), skulltula: icon("CollectSkullSign_00", "CollectSkullSignCheck_00"),
  heart: icon("CollectHeartPiece_00", "CollectHeartPieceCheck_00"), [BOSS]: icon("Boss_01"), fairy: icon("GreatFairy_00"),
  bean: icon("MagicBean_00"), poe: icon("GhostShop_00"),
};

/** Lines of the other kinds with an icon on the map screen, by a part of their id's name: [kind ("*": any), part, icon] */
const NAMED_MAP_ICONS: [string, string, MapIcon][] = [
  ["quest", "skulltula_house", icon("Sign_00")], ["quest", "poe_collector", icon("GhostShop_00")],
  ["*", "happy_mask", icon("ShopMask_00")], ["quest", "potion_shop", icon("ShopMedicine_00")],
  ["quest", "the_race", icon("RunningRace_00")], ["minigame", "bombchu_bowling", icon("MiniGameBowling_00")],
  ["minigame", "shooting_gallery", icon("MiniGameTarget_00")], ["minigame", "deku_scrubs_target", icon("MiniGameTarget_00")],
  ["minigame", "horseback_archery", icon("MiniGameArchery_00")], ["minigame", "fishing_pond", icon("MiniGameFishing_00")],
  ["minigame", "diving_game", icon("MiniGameDiving_00")], ["minigame", "cucco", icon("MiniGameCocco_00")],
];

/** A line's icon among the game's map screen's, null when it has none (it keeps its kind's built-in one, KIND_ICONS) */
export function mapIconOf(c: Catalogue, l: Line): MapIcon | null {
  const kind = kindOf(c, l), name = l.id.split(".")[2] ?? "";
  return KIND_MAP_ICONS[kind] ?? NAMED_MAP_ICONS.find(([k, part]) => (k === "*" || k === kind) && name.includes(part))?.[2] ?? null;
}

/** The lines worth a mark in the world now: feasible, not done, with a placement in `positions` (by its id), not
 *  `shown` otherwise (a line marked, with its gold label); at most `max`, the nearest to `from` first when it is known,
 *  and none farther than `reach` metres from it */
export function marks(c: Catalogue, states: State[], positions: ReadonlyMap<string, [number, number, number]>,
  from: [number, number, number] | null, max: number, reach = Infinity, shown: (line: number) => boolean = () => false):
  { line: number; at: [number, number, number] }[] {
  // (each one's distance worked out once, not at every comparison of the sort; none farther than reach from `from`)
  const out: { line: number; at: [number, number, number]; d: number }[] = [];
  const far = from ? reach * reach : Infinity;
  for (let i = 0; i < c.lines.length; i++) {
    // (the Big Poes' points are for the Progress map: the save does not tell a Poe sold from one left, so a label
    // over a spawn could name one already gone)
    if (states[i] !== "available" || c.lines[i].kind === "poe" || shown(i))
      continue;
    // (a Gold Skulltula's placement is its second id (+2), not the first: both are listed)
    for (const id of c.lines[i].placements) {
      const at = positions.get(id);
      if (at) {
        const d = from ? (at[0] - from[0]) ** 2 + (at[1] - from[1]) ** 2 + (at[2] - from[2]) ** 2 : 0;
        if (d <= far)
          out.push({ line: i, at, d });
        break;
      }
    }
  }
  if (from)
    out.sort((a, b) => a.d - b.d);
  return out.slice(0, max).map(({ line, at }) => ({ line, at }));
}

const rank = (list: readonly string[], key: string): number => {
  const i = list.indexOf(key);
  return i < 0 ? list.length : i;
};

/** The areas the map Hyrule Field holds */
const IN_FIELD = new Set(["HyruleField", "LakeHylia", "LonLonRanch"]);

/** A map's placements read for their positions (only the catalogue's lines', by id), the one map Link is in. A read
 *  refused, at once (LimitError with the content queue full of other mods' reads: `ask` throws) or later, is asked again
 *  RETRY_MS after, until it is read; `warn` says it once for that map, after WARN_AFTER refusals in a row (one or two
 *  are the queue full for a moment). `read` is told once a map's placements are read: the window, which reads Link's
 *  area again only when told, draws it again then. `ask` and `clock` are the game's (content.read.placements,
 *  time.now), a test's in the tests. */
export class PlacementReads {
  static readonly RETRY_MS = 1000;
  static readonly WARN_AFTER = 30;
  /** The map whose placements were read last (or are being read), and their positions by id */
  private map = "";
  private positions = new Map<string, [number, number, number]>();
  /** Whether that map's read came (none of the catalogue's placements in it, as well as some) */
  private done = false;
  /** When a read refused is asked again, and the refusals in a row since the last load */
  private retryAt = 0;
  private refused = 0;
  /** The maps whose failure `warn` has said */
  private readonly said = new Set<string>();

  constructor(
    private readonly ask: (map: string) => Promise<readonly { id: string; position: [number, number, number] }[] | null>,
    private readonly clock: () => number,
    private readonly warn: (map: string, e: unknown) => void,
    private readonly read: () => void = () => {},
  ) {}

  /** The positions in `map` of `c`'s placements, by id: empty until its placements are read */
  of(c: Catalogue, map: string | null): ReadonlyMap<string, [number, number, number]> {
    if (map && map !== this.map && this.clock() >= this.retryAt) {
      this.map = map;
      this.positions = new Map();
      this.done = false;
      const got = this.positions, wanted = new Set(c.lines.flatMap((l) => l.placements));
      let asked: Promise<readonly { id: string; position: [number, number, number] }[] | null>;
      try {
        asked = this.ask(map);
      } catch (e) {
        asked = Promise.reject(e);   // (refused at once: as a read refused later, asked again)
      }
      // (another map's read since, or a load: that one's)
      asked.then((list) => {
        if (this.positions !== got)
          return;
        for (const p of list ?? [])
          if (wanted.has(p.id))
            got.set(p.id, p.position);
        this.done = true;
        this.read();
      }, (e: unknown) => {
        if (this.positions !== got)
          return;
        this.map = "";
        this.retryAt = this.clock() + PlacementReads.RETRY_MS;
        if (++this.refused === PlacementReads.WARN_AFTER && !this.said.has(map)) {
          this.said.add(map);
          this.warn(map, e);
        }
      });
    }
    return this.positions;
  }

  /** Whether `map`'s placements were read (asked by `of`): its positions are all there is, none included */
  readOf(map: string | null): boolean {
    return !!map && this.map === map && this.done;
  }

  /** A map loaded: what was read or refused before goes, its next read asked at once */
  reset(): void {
    this.map = "";
    this.positions = new Map();
    this.done = false;
    this.retryAt = 0;
    this.refused = 0;
  }
}

/** How near Link a line of Hyrule Field's areas must be for its area to be his (metres) */
export const NEAR_AREA = 60;

/** Of the lines of Hyrule Field's areas placed in `positions` (the map's), the area of the one nearest `at`: the game
 *  keeps no place of Link's to read inside the field (its own place volumes only show a banner, the ranch's at its
 *  gate), so its lines tell the lake, the ranch and the field apart; none within NEAR_AREA metres: the field (Link
 *  out in it, between them: the ranch's tower is not his area 100 metres away); null: no placement read yet */
export function nearestArea(c: Catalogue, positions: ReadonlyMap<string, [number, number, number]>,
  at: [number, number, number]): string | null {
  let best = NEAR_AREA ** 2, area: string | null = null, seen = false;
  for (const l of c.lines) {
    if (!IN_FIELD.has(l.place))
      continue;
    for (const id of l.placements) {
      const p = positions.get(id);
      if (!p)
        continue;
      seen = true;
      const d = (p[0] - at[0]) ** 2 + (p[1] - at[1]) ** 2 + (p[2] - at[2]) ** 2;
      if (d < best) {
        best = d;
        area = l.place;
      }
    }
  }
  return area ?? (seen ? "HyruleField" : null);
}

/** `lines` the nearest first: those placed in the map Link is in (`positions`, the map's) by their distance from `at`
 *  (his last place seen); the others after, `area`'s first, then in the catalogue's order. `near`: the first one's
 *  distance is known (the order then the nearest first; else, `area`'s first) */
export function nearestFirst(c: Catalogue, lines: readonly number[], positions: ReadonlyMap<string, [number, number, number]>,
  at: [number, number, number] | null, area: string): { lines: number[]; near: boolean } {
  const far = (i: number): number => {
    let d = Infinity;
    for (const id of at ? c.lines[i].placements : []) {
      const p = positions.get(id);
      if (p && at)
        d = Math.min(d, (p[0] - at[0]) ** 2 + (p[1] - at[1]) ** 2 + (p[2] - at[2]) ** 2);
    }
    return d;
  };
  const ranked = lines.map((i) => ({ i, d: far(i), here: c.lines[i].area === area }))
    .sort((a, b) => (a.d === b.d ? 0 : a.d - b.d) || Number(b.here) - Number(a.here) || a.i - b.i);
  return { lines: ranked.map((r) => r.i), near: ranked.length > 0 && ranked[0].d < Infinity };
}

/** Reads kept by key as they come, each asked once until `clear`: the pause menu's Map layout keeps its area's maps
 *  so, one where a fallback map's read failed too (shared.ts's caches leave it out; the window's map tab keeps it in
 *  its state alike). A read that failed keeps nothing and is asked again after the next `clear` (the page's next
 *  visit), not at each drawing; `came`, after each read, kept or failed */
export class KeptReads<T> {
  /** Each key's entry, its read's value once come; a read keeps only into its own entry, while it is the key's */
  private readonly got = new Map<string, { v?: { v: T } }>();
  constructor(private readonly came: () => void) {}

  /** The key's read if it came (undefined: not yet, or it failed), `read` asked the first time; a read asked before a
   *  `clear` and come after it is let go (the next visit asks its own) */
  of(key: string, read: () => Promise<T>): T | undefined {
    let entry = this.got.get(key);
    if (!entry) {
      const mine: { v?: { v: T } } = {};
      entry = mine;
      this.got.set(key, mine);
      const mineStill = (): boolean => this.got.get(key) === mine;
      read().then((v) => {
        if (mineStill()) {
          mine.v = { v };
          this.came();
        }
      }, () => {
        if (mineStill())
          this.came();
      });
    }
    return entry.v?.v;
  }

  clear(): void {
    this.got.clear();
  }
}

// ---- the map tab ----

/** The area whose maps hold an area's places: Hyrule Field's for the lake and the ranch, which lie in it */
export const mapAreaOf = (area: string): string => (IN_FIELD.has(area) ? "HyruleField" : area);

/** What the map tab uses of a map screen's frame (content.read's mapFrame): the world's X at its picture's left and
 *  right edges, its Z at the top and bottom ones */
export interface Frame {
  left: number;
  right: number;
  top: number;
  bottom: number;
}

/** A point of the map: a line, and where on the picture its first placement found lies (0 to 1 across and down);
 *  `spot`, for a Big Poe's spawn (poeSpots), the line whose placement it is */
export interface MapPoint {
  line: number;
  x: number;
  y: number;
  spot?: number;
}

/** The Hyrule Field Big Poes' spots caught (1 to 10, a placement's `PoeBig_FenceID`), from the save's
 *  `PoeBigInfoData` arrays, one slot a Big Poe met: its spot (`FenceId`, written once it appears) counts once its Poe is
 *  in a bottle (`BottleType`) or sold (`IsCompleted`). Null when an array is not read */
export function poesCaught(spots: readonly number[] | null, sold: readonly number[] | null,
  bottles: readonly (string | null)[] | null): Set<number> | null {
  if (!spots || !sold || !bottles)
    return null;
  const out = new Set<number>();
  spots.forEach((spot, i) => {
    if (spot > 0 && (sold[i] === 1 || (bottles[i] ?? "Empty") !== "Empty"))
      out.add(spot);
  });
  return out;
}

/** The Big Poes on the map: their lines count the Poes sold (the Poe Collector's points), not where they were caught,
 *  so while one is left the spawns of its area show for the next one (`line`, the first of `lines` not done; `of`, the
 *  lines whose placements are the spawns; `from`, those shown). `caught` (a line's spawn caught, poesCaught's) leaves
 *  those out; without it (the save's arrays not read) every spawn shows. Null with none of `lines` left */
export function poeSpots(c: Catalogue, states: readonly State[], lines: readonly number[],
  caught: ((line: number) => boolean) | null = null): { line: number; of: number[]; from: number[] } | null {
  const left = lines.filter((i) => c.lines[i].kind === "poe" && states[i] !== "done");
  if (!left.length)
    return null;
  const line = Math.min(...left), area = c.lines[line].area;
  const of = c.lines.flatMap((l, i) => (l.kind === "poe" && l.area === area ? [i] : []));
  return { line, of, from: caught ? of.filter((i) => !caught(i)) : of };
}

/** The spawn a line's mark on the spot is at, for a line shown at several (a Big Poe: poeSpots): marked from the List,
 *  at its own line's spawn; from the map, at the spawn picked (`spot`) */
export const spotOf = (c: Catalogue, line: number, spot?: number): number | undefined =>
  spot ?? (c.lines[line].kind === "poe" ? line : undefined);

/** Whether a map point carries a pin: its line marked, or for a Big Poe's spawn, any Big Poe of its area marked at that
 *  spawn. `mark`: a line's mark by its id, its spawn (spotOf) or null when it has none */
export function pointMarked(c: Catalogue, p: MapPoint, mark: (id: string) => number | undefined | null): boolean {
  if (p.spot === undefined)
    return mark(c.lines[p.line].id) !== null;
  const area = c.lines[p.line].area;
  return c.lines.some((l) => l.kind === "poe" && l.area === area && mark(l.id) === p.spot);
}

/** Where a point of the world lies on a frame's picture: 0 to 1 across and down (outside: off the picture) */
export function onFrame(f: Frame, at: readonly [number, number, number]): [number, number] {
  return [(at[0] - f.left) / (f.right - f.left), (at[2] - f.top) / (f.bottom - f.top)];
}

type XZ = readonly [number, number];

/** The Lost Woods as a player finds their way through them, drawn over their map (the game's picture shows only the
 *  treetops of a maze): world metres, X and Z, measured in play. `view` is the part shown, `clearings` the clearings,
 *  `way` the way from Kokiri Forest to the Sacred Forest Meadow, `goron` and `zora` the ways off it to Goron City and
 *  to Zora's River, `side` the ways to the other places, `back` the exits that lead back to Kokiri Forest. `theater`
 *  is the Deku Theater, a grotto drawn as no place (no grotto is): `stage`, under the ground just west of its hole,
 *  where its lines are done (the leader of the Deku Scrubs) and Link stands on the map when there. `labels`: a name, where it is, its colour, the side of the place it sits on and
 *  its distance from it in pixels, and the place a `{place}` in the name is (its name in the game's language).
 *  `locked`: the ways off the way through a save can't take without one of their items, by the place their label
 *  names, hidden until it has one: Goron City's (its boulder: bombs or the hammer), Zora's River's (a dive: a scale
 *  that dives deeper than the one Link starts with). */
export const WOODS = {
  view: { left: -62, right: 84, top: -104, bottom: 80 },
  clearings: [[0, 0], [24, 0], [24, -24], [48, -26], [48, -48], [48, -72], [24, -72], [14, -47], [-34, -4], [44, 10],
    [-40, 62]] as XZ[],
  way: [[0, 7], [0, 0], [24, 0], [24, -24], [48, -26], [48, -48], [48, -72], [24, -72], [24, -84]] as XZ[],
  goron: [[24, -24], [24, -36]] as XZ[],
  zora: [[48, -26], [69, -26]] as XZ[],
  side: [[[0, 0], [-34, -4]], [[-34, -4], [-38, 12], [-33, 31], [-31, 49], [-40, 62]], [[24, 0], [40, 2], [48, 16]],
    [[48, -48], [14, -47]]] as XZ[][],
  back: [[0, -9], [24, 10], [15, -24], [48, -14], [58, -48], [58, -72], [48, -81], [15, -72], [24, -62]] as XZ[],
  theater: { stage: [-10, -54.5] as XZ, lines: ["minigame.lost_wood.forest_stage_skull_mask",
      "minigame.lost_wood.forest_stage_mask_of_truth"] },
  labels: [[24, -84, "{place}", "#7fe08a", "up", 14, "SacredForestMeadow"],
    [24, -31, "{place}", "#f5b450", "left", 8, "GoronCity"], [69, -26, "{place}", "#6cbcf5", "right", 10, "ZoraRiver"],
    [0, 7, "{place}", "#ffffff", "down", 14, "KokiriForest"], [-34, -4, "Skull Kid", "#e8dfc8", "up", 14],
    [44, 10, "Skull Kids", "#e8dfc8", "right", 36], [-40, 62, "Bridge", "#e8dfc8", "right", 14],
  ] as [number, number, string, string, "up" | "down" | "left" | "right", number, string?][],
  locked: {
    GoronCity: ["IsGet.Item_BombBag_Small", "IsGet.Item_BombBag_Medium", "IsGet.Item_BombBag_Large", "IsGet.Item_Hammer"],
    ZoraRiver: ["IsGet.Item_Scale_Silver", "IsGet.Item_Scale_Gold"],
  } as Record<string, readonly string[]>,
};

/** The places WOODS.locked keeps hidden for a save, `has` telling whether it has an item (its IsGet flag set) */
export function woodsHidden(has: (flag: string) => boolean): Set<string> {
  return new Set(Object.entries(WOODS.locked).filter(([, items]) => !items.some(has)).map(([place]) => place));
}

/** The item flags WOODS.locked reads, each once: what the Lost Woods' map follows to redraw when one changes */
export function woodsFlags(): string[] {
  return [...new Set(Object.values(WOODS.locked).flat())];
}

/** The room a Lost Woods name has beside its point `(px, py)` in a `box`: its left edge, top and width (at most `wide`,
 *  `high` tall), on the `side` of the point at `gap` from it, within the box whatever its size: a name that has less room
 *  on its side than the other takes the other, and is narrowed to the room there is */
export function woodsLabelBox(side: "up" | "down" | "left" | "right", px: number, py: number, gap: number,
  box: { width: number; height: number }, wide = 400, high = 26): { left: number; top: number; width: number;
    align: "flexStart" | "flexEnd" | "center" } {
  const room = { left: px - gap, right: box.width - px - gap };
  // (a side with little room, 120 px, and more on the other: the other)
  if (side === "left" && room.left < 120 && room.right > room.left)
    side = "right";
  else if (side === "right" && room.right < 120 && room.left > room.right)
    side = "left";
  const clamp = (v: number, lo: number, hi: number): number => Math.max(lo, Math.min(hi, v));
  const top = clamp(side === "up" ? py - gap - high : side === "down" ? py + gap : py - high / 2, 0, Math.max(0, box.height - high));
  if (side === "left") {
    const width = clamp(room.left, 0, wide);
    return { left: px - gap - width, top, width, align: "flexEnd" };
  }
  if (side === "right") {
    const width = clamp(room.right, 0, wide);
    return { left: px + gap, top, width, align: "flexStart" };
  }
  const width = clamp(2 * Math.min(px, box.width - px), 0, wide);
  return { left: px - width / 2, top, width, align: "center" };
}

/** The map's area key the Lost Woods' drawing is for */
export const WOODS_AREA = "LostWood";

/** Where `frame`'s picture is drawn in a `w` x `h` box for WOODS.view to fill it, proportions kept */
export function woodsFit(frame: Frame, w: number, h: number): { x: number; y: number; w: number; h: number } {
  const v = WOODS.view, k = Math.min(w / (v.right - v.left), h / (v.bottom - v.top));
  const ox = (w - (v.right - v.left) * k) / 2, oy = (h - (v.bottom - v.top) * k) / 2;
  return { x: ox - (v.left - frame.left) * k, y: oy - (v.top - frame.top) * k, w: k * (frame.right - frame.left),
    h: k * (frame.bottom - frame.top) };
}

/** The lines done inside a building, a game or a fairy's fountain, which have no placement on their area's map: by
 *  line id, the facility the game's map screen shows its icon for at the door (its `MapIconFacilityAnchor`, named by
 *  its `MapIconFacilityIsOpen`), in the area's maps */
export const DOORS: Readonly<Record<string, string>> = (() => {
  const at: Record<string, string[]> = {
    Market_HappyMaskShop_FirstTalk: ["trade.market.happy_mask_shop_borrow_the_keaton_mask",
      "trade.market.happy_mask_shop_pay_for_the_keaton_mask", "trade.market.happy_mask_shop_borrow_the_skull_mask",
      "trade.market.happy_mask_shop_pay_for_the_skull_mask", "trade.market.happy_mask_shop_borrow_the_spooky_mask",
      "trade.market.happy_mask_shop_pay_for_the_spooky_mask", "trade.market.happy_mask_shop_borrow_the_bunny_hood",
      "trade.market.happy_mask_shop_pay_for_the_bunny_hood", "trade.market.trade_5_of_8_mask_of_truth",
      "quest.market.happy_mask_shopkeeper"],
    Market_MiniGame_HitTarget_FirstTalk: ["minigame.market.castle_town_shooting_gallery"],
    Market_MiniGame_BombchuBowling_FirstTalk: ["minigame.market.bombchu_bowling_level_1",
      "minigame.market.bombchu_bowling_level_2", "heart.market.bombchu_bowling"],
    Market_MiniGame_ChoiceTreasure_FirstTalk: ["heart.market.treasure_chest_game"],
    Market_DrugStore_FirstTalk: ["quest.market.potion_shop_empty_bottle"],
    "HaveTalked_Special.Npc_Hylia_048_BottleShop_Talk_Event5": ["quest.market.the_poe_collector"],
    GatheringTokenGold_FirstTalk: ["quest.kakariko_village.skulltula_house_10_tokens",
      "quest.kakariko_village.skulltula_house_20_tokens", "quest.kakariko_village.skulltula_house_30_tokens",
      "quest.kakariko_village.skulltula_house_40_tokens", "quest.kakariko_village.skulltula_house_100_tokens",
      "heart.kakariko_village.skulltula_house"],
    KakarikoVillage_MiniGame_HitTarget_FirstTalk: ["minigame.kakariko_village.kakariko_shooting_gallery"],
    KakarikoVillage_ObabaShop_FirstTalk: ["trade.kakariko_village.trade_5_of_12_odd_poultice"],
    MiniGame_Unlock_FindOutCucco: ["minigame.lon_lon_ranch.talons_super_cuccos"],
    MiniGame_Unlock_HorseRace: ["story.lon_lon_ranch.malons_friend"],
    "HaveTalked.Npc_Hylia_Fishman_001_Child": ["heart.lake_hylia.fishing_pond", "minigame.lake_hylia.fishing_pond_golden_scale"],
    MiniGame_DiggingHole_MinigameIconOn: ["heart.graveyard.dampes_grave_visit"],
    MiniGame_Diving_Mapicon: ["minigame.zora_domain.zoras_domain_diving_game"],
    HaveTalked_Animal_Frog_Blue: ["heart.zora_river.frogs_the_six_song_chorus", "heart.zora_river.frogs_in_the_rain"],
    MagicBean_Talked: ["bean.zora_river.magic_beans_the_bean_seller"],
    MiniGame_HorsebackArchery_MapIcon_Flag: ["heart.gerudo_fortress.horseback_archery",
      "minigame.gerudo_fortress.horseback_archery_quiver"],
    LostWood_ScrubForestStage_SurfaceFairPlayed: ["minigame.lost_wood.forest_stage_skull_mask",
      "minigame.lost_wood.forest_stage_mask_of_truth"],
    Npc_SkullKid_Child_02_Talked: ["heart.lost_wood.skull_kids_gift", "trade.lost_wood.trade_2_of_8_skull_mask"],
    "HaveTalked_Special.Npc_Hylia_RunningMan_Adult_Talk_Event4": ["quest.hyrule_field.the_race"],
    "HavePlayedEvent.Dm_FairyFountain_Din": ["fairy.death_mountain_trail.dins_fire"],
    "HavePlayedEvent.Dm_FairyFountain_Wisdom": ["fairy.death_mountain_crater.gift_of_doubled_magic"],
    "HavePlayedEvent.Dm_FairyFountain_Nayru": ["fairy.desert_colossus.nayrus_love"],
    "HavePlayedEvent.Dm_FairyFountain_Frore": ["fairy.zora_fountain.farores_wind"],
    "HavePlayedEvent.Dm_FairyFountain_Power": ["fairy.hyrule_castle.gift_of_improved_spin", "story.hyrule_castle.to_the_great_fairy"],
    "HavePlayedEvent.Dm_FairyFountain_Courage": ["fairy.ganon_castle.gift_of_halved_damage"],
  };
  return Object.fromEntries(Object.entries(at).flatMap(([door, ids]) => ids.map((id) => [id, door])));
})();

/** A facility's door in areaPlaces, by its name (DOORS) */
export const doorKey = (name: string): string => `door:${name}`;

/** The id areaPlaces keeps a map's placement (content.read's) by: a facility's door, doorKey of the name its
 *  `MapIconFacilityAnchor` gives (where the map screen shows its icon); a line's placement, its id (one `wanted`); else
 *  null */
export function placeId(p: { id: string; actor: string; params?: unknown }, wanted: ReadonlySet<string>): string | null {
  const door = p.actor === "MapIconFacilityAnchor"
    ? (p.params as { MapIconFacilityIsOpen?: unknown } | null | undefined)?.MapIconFacilityIsOpen : null;
  return typeof door === "string" ? doorKey(door) : wanted.has(p.id) ? p.id : null;
}

/** The ids a line's place on the map is read by: its placements, then its facility's door (DOORS) */
export const placesOf = (l: Line): readonly string[] => (DOORS[l.id] ? [...l.placements, doorKey(DOORS[l.id])] : l.placements);

/** The maps of an area (`of`, mapAreaOf's) its places are read from, in the order a line's place is taken from them:
 *  `here`, the map Link is in, when it is one of them; then his age's (`adult`) and its `_Alternative` (a state of it
 *  the game changed), the area's own name (a dungeon's), the other age's and its `_Alternative` */
export function areaMaps(of: string, adult: boolean, here: string | null = null): string[] {
  const age = (a: string): string[] => [`${of}_${a}`, `${of}_${a}_Alternative`];
  const all = adult ? [...age("Adult"), of, ...age("Child")] : [...age("Child"), of, ...age("Adult")];
  return here && all.includes(here) ? [here, ...all.filter((m) => m !== here)] : all;
}

/** Where a line is in an area's maps (`places`: by id, each map's place of it): of its places (placesOf), the one in
 *  the first of `maps` (areaMaps') that has one, its first id's on a tie (a Gold Skulltula has two, one in the map);
 *  undefined when none is read. The same place shows its point and takes its mark, so the game draws the mark in the
 *  map Link is in */
export function placeIn<P extends { map: string }>(l: Line, places: ReadonlyMap<string, readonly P[]>,
  maps: readonly string[]): P | undefined {
  let best: P | undefined, at = Infinity;
  for (const id of placesOf(l))
    for (const p of places.get(id) ?? []) {
      const r = rank(maps, p.map);
      if (r < at) {
        best = p;
        at = r;
      }
    }
  return best;
}

/** The points of `lines` with a place (`at`, placeIn's) on the frame's picture; top to bottom, then left to right.
 *  With `spots` (poeSpots'), the Big Poes' lines show at no place of their own: each spawn shown shows for the next one */
export function mapPoints(c: Catalogue, lines: readonly number[],
  at: (l: Line) => readonly [number, number, number] | undefined, f: Frame,
  spots: { line: number; of: readonly number[]; from: readonly number[] } | null = null): MapPoint[] {
  const out: MapPoint[] = [];
  const put = (line: number, of: number, spot?: number): void => {
    const p = at(c.lines[of]);
    if (!p)
      return;
    const [x, y] = onFrame(f, p);
    if (x >= 0 && x <= 1 && y >= 0 && y <= 1)
      out.push(spot === undefined ? { line, x, y } : { line, x, y, spot });
  };
  for (const line of lines)
    if (!spots?.of.includes(line))
      put(line, line);
  for (const of of spots?.from ?? [])
    put(spots!.line, of, of);
  return out.sort((a, b) => a.y - b.y || a.x - b.x);
}

/** Which of an area's maps (`frames`, Link's age's first) to show: the one whose drawn part holds most of the points
 *  (`points(f)`, mapPoints' on it), the first on a tie. The adult market's picture draws only its east, so a line of
 *  the west (the Treasure Chest Game, a child's) shows on the child's map, drawn whole */
export function bestMap<F extends Frame & { drawn?: Drawn }>(frames: readonly F[], points: (f: F) => readonly { x: number; y: number }[]): number {
  let best = -1, at = 0;
  frames.forEach((f, i) => {
    const d = f.drawn ?? { left: 0, top: 0, right: 1, bottom: 1 };
    const n = points(f).filter((p) => p.x >= d.left && p.x <= d.right && p.y >= d.top && p.y <= d.bottom).length;
    if (n > best) {
      best = n;
      at = i;
    }
  });
  return at;
}

/** What the map tab uses of a dungeon's floor (content.read's mapFrame, from the game's dungeon maps file): the height
 *  it starts at (null: unknown), the placements the game's map screen shows on it, and its rooms */
export interface Level {
  y: number | null;
  places: readonly string[];
  rooms: readonly number[];
}

/** The floor (its rank in `floors`, top to bottom) a line's place is on, as the game's map screen shows it: the floor
 *  whose map shows one of its placements (`ids`), else the one floor of its place's room (`room`, its placement's
 *  DefaultDungeonRoomIndex); -1 when neither says (a room on several floors, or none): its point shows on the whole
 *  dungeon alone. Not by its height: in a few rooms the game's map shows a place on another floor than the one its
 *  height falls in */
export function floorOf(floors: readonly Level[], ids: readonly string[], room: number | undefined): number {
  const shown = floors.findIndex((f) => ids.some((id) => f.places.includes(id)));
  if (shown >= 0)
    return shown;
  const on = room === undefined ? [] : floors.flatMap((f, i) => (f.rooms.includes(room) ? [i] : []));
  return on.length === 1 ? on[0] : -1;
}

/** The floor (its rank in `floors`) Link is on at height `y`: the highest that starts at or under him; -1 when none
 *  does (no floor's height known, or he is under them all). The game keeps no floor of his a mod reads, and the map
 *  screen's file gives no room of his: near the height a floor starts at, he may show on the one above or below */
export function floorAt(floors: readonly Level[], y: number): number {
  let at = -1, top = -Infinity;
  floors.forEach((f, i) => {
    if (f.y !== null && f.y <= y && f.y > top) {
      at = i;
      top = f.y;
    }
  });
  return at;
}

/** The view a map opens on (0: the whole of it; i: its floor i - 1): the whole when the game has its picture or the
 *  map has no floors, else the floor Link is on (`linkFloor`; -1: not in it, or not known), else the first floor the
 *  game has a picture of; the whole stays one choice away, for the points whose floor is not known */
export function firstView(picture: string | null, floors: readonly { back: string | null; main: string | null }[],
  linkFloor: number): number {
  if (picture || !floors.length)
    return 0;
  return (linkFloor >= 0 ? linkFloor : floors.findIndex((f) => f.main || f.back)) + 1;
}

/** Where points at `at` (pixels) are drawn in a box `w` x `h`: each kept half its `size` inside the box (a point in the
 *  picture's see-through edge lies past it), and those at one spot fanned out inside it (spread) */
export function pointsIn(at: readonly (readonly [number, number])[], w: number, h: number, size: number): [number, number][] {
  const inside = ([x, y]: readonly [number, number]): [number, number] =>
    [Math.max(size / 2, Math.min(w - size / 2, x)), Math.max(size / 2, Math.min(h - size / 2, y))];
  return spread(at.map(inside), size, [w, h]);
}

/** Where points are drawn (`at`, pixels), points nearer each other than half their `size` (a game and its reward at
 *  one door) set round their middle, `size` * 0.75 apart: two side by side, more on a circle from its top, so each
 *  shows and can be chosen. With `box` (its width and height), each fan is moved whole to lie half its `size` inside it
 *  (its middle moved, not its points one by one: at a corner, those would fall on each other again) */
export function spread(at: readonly (readonly [number, number])[], size: number,
  box?: readonly [number, number]): [number, number][] {
  const out = at.map(([x, y]): [number, number] => [x, y]), placed = new Set<number>();
  for (let i = 0; i < at.length; i++) {
    if (placed.has(i))
      continue;
    const group = [i];
    for (let j = i + 1; j < at.length; j++)
      if (!placed.has(j) && Math.hypot(at[j][0] - at[i][0], at[j][1] - at[i][1]) < size / 2)
        group.push(j);
    if (group.length < 2)
      continue;
    const n = group.length, gap = size * 0.75, radius = gap / (2 * Math.sin(Math.PI / n));
    const first = n === 2 ? Math.PI : -Math.PI / 2;
    const fan = group.map((_k, m): [number, number] =>
      [radius * Math.cos(first + (2 * Math.PI * m) / n), radius * Math.sin(first + (2 * Math.PI * m) / n)]);
    // (its middle on one axis, nearest where it is with the fan half its size inside the box; centred in one too small)
    const fit = (c: number, axis: 0 | 1): number => {
      if (!box)
        return c;
      const d = fan.map((f) => f[axis]);
      const lo = size / 2 - Math.min(...d), hi = box[axis] - size / 2 - Math.max(...d);
      return lo > hi ? (lo + hi) / 2 : Math.max(lo, Math.min(hi, c));
    };
    const cx = fit(group.reduce((t, k) => t + at[k][0], 0) / n, 0);
    const cy = fit(group.reduce((t, k) => t + at[k][1], 0) / n, 1);
    group.forEach((k, m) => {
      placed.add(k);
      out[k] = [cx + fan[m][0], cy + fan[m][1]];
    });
  }
  return out;
}

/** A direction of the world (`dx`, `dz`) on the frame's picture drawn `w` x `h`: its angle, radians from the picture's
 *  right towards its bottom (the picture may lie either way over the world) */
export function headingOn(f: Frame, w: number, h: number, dx: number, dz: number): number {
  return Math.atan2((dz * h) / (f.bottom - f.top), (dx * w) / (f.right - f.left));
}

/** The least the window is (virtual px, its title bar in it) when the player resizes its system window, popped out:
 *  the header's figures and buttons on one line, the left column whole with the List and Map tabs beside it, and a few
 *  rows over the line shown in full and the controller bar */
export const WINDOW_LEAST = { width: 1240, height: 690 };

/** The room left round a map in its box (pixels): its points' icons fit at its edges */
export const MAP_MARGIN = 12;

/** The part of a map picture its map is drawn on (mapFrame's `drawn`), as fractions of the picture */
export interface Drawn { left: number; top: number; right: number; bottom: number }

/** The part of the picture to show: the map's `drawn` part, grown to hold every point (`at`, fractions of the picture)
 *  with `pad` round it: a place the game's map leaves off its drawn part (a chest at the far south of Hyrule Field)
 *  still shows, near the edge */
export function drawnWith(drawn: Drawn | undefined, at: readonly { x: number; y: number }[], pad = 0.03): Drawn {
  const d = drawn ?? { left: 0, top: 0, right: 1, bottom: 1 };
  const out = { ...d };
  for (const p of at) {
    out.left = Math.max(0, Math.min(out.left, p.x - pad));
    out.right = Math.min(1, Math.max(out.right, p.x + pad));
    out.top = Math.max(0, Math.min(out.top, p.y - pad));
    out.bottom = Math.min(1, Math.max(out.bottom, p.y + pad));
  }
  return out;
}

/** Where a picture of `aspect` (width / height) lies in a box w x h so that its part `drawn` fills the box, centred,
 *  its proportions kept, MAP_MARGIN round it: the whole picture's box, past the box where the map is not drawn */
export function fitted(w: number, h: number, aspect: number, drawn: Drawn = { left: 0, top: 0, right: 1, bottom: 1 }):
  { x: number; y: number; w: number; h: number } {
  const dw = drawn.right - drawn.left, dh = drawn.bottom - drawn.top, da = (aspect * dw) / dh;
  const fw = Math.max(0, Math.min(w - 2 * MAP_MARGIN, (h - 2 * MAP_MARGIN) * da)), fh = fw / da;
  const pw = fw / dw, ph = fh / dh;
  return { x: (w - fw) / 2 - drawn.left * pw, y: (h - fh) / 2 - drawn.top * ph, w: pw, h: ph };
}

/** The area Link is in: the map's name to its first "_"; inside Hyrule Field, the area of the nearest line (`near`,
 *  nearestArea's), else Lake Hylia or Lon Lon Ranch when the game's last saved place says so (the map holds both) */
export function areaOf(map: string | null, savedPlace: string | null, near: string | null = null): string {
  const area = (map ?? "").split("_")[0];
  if (area === "HyruleField" && near)
    return near;
  if (area === "HyruleField" && (savedPlace === "LakeHylia" || savedPlace === "LonLonRanch"))
    return savedPlace;
  return area;
}

/** What the list shows */
export const SHOWS = ["feasible", "left", "all"] as const;
export type Show = (typeof SHOWS)[number];

/** The current chapter: the first whose story is not done (the last when all is) */
export function current(c: Catalogue, states: State[]): number {
  for (let ch = 0; ch < c.chapters; ch++)
    if (c.lines.some((l, i) => l.chapter === ch && l.place === STORY && states[i] !== "done"))
      return ch;
  return Math.max(0, c.chapters - 1);
}

/** The story, as the atlas's first entry is keyed */
export const STORY = "Story";

/** An entry of the atlas's list of areas: the story first, then the areas in the story's order */
export interface Zone {
  key: string;
  done: number;
  /** Feasible now and not done */
  feasible: number;
  total: number;
}

/** The atlas's list: the story, then every area of the catalogue in the story's order (its lines whatever the choice
 *  of what is shown, so its counts and bars do not move with it) */
export function zones(c: Catalogue, states: State[]): Zone[] {
  const by = new Map<string, Zone>();
  c.lines.forEach((l, i) => {
    const key = l.place === STORY ? STORY : l.area;
    const z = by.get(key) ?? { key, done: 0, feasible: 0, total: 0 };
    by.set(key, z);
    z.total++;
    if (states[i] === "done")
      z.done++;
    else if (states[i] === "available")
      z.feasible++;
  });
  return [...by.values()].sort((a, b) => Number(b.key === STORY) - Number(a.key === STORY)
    || rank(c.areas, a.key) - rank(c.areas, b.key));
}

/** An area's lines in the order they show: what is feasible, then what is not yet, then what is done */
const ORDER: Record<State, number> = { available: 0, locked: 1, done: 2 };

/** One kind's lines in an area, as shown */
export interface Group {
  kind: string;
  /** Of the kind's lines in the area, whatever is shown */
  done: number;
  total: number;
  lines: number[];
}

/** An area's lines (STORY: the story's) as shown, kind by kind: what is feasible first, then what is not yet, then what
 *  is done; the rewards switched off left out. "left" is every line not done, from any chapter, except a line that needs a
 *  bean not yet planted (waitsForBean): the bean's own line shows instead. "all" is every line, as the launcher's All */
export function groups(c: Catalogue, states: State[], zone: string, show: Show, rewardsOff: ReadonlySet<string>): Group[] {
  const by = new Map<string, Group>();
  c.lines.forEach((l, i) => {
    if ((zone === STORY) !== (l.place === STORY) || (zone !== STORY && l.area !== zone))
      return;
    const kind = kindOf(c, l);
    const g = by.get(kind) ?? { kind, done: 0, total: 0, lines: [] };
    by.set(kind, g);
    const s = states[i];
    g.total++;
    g.done += s === "done" ? 1 : 0;
    // (whatever its chapter: what is feasible now is, so the area's count and its list agree, and what is left is all
    // that is not done, so it holds what is feasible)
    const shown = show === "all" || (show === "left" ? s !== "done" : s === "available");
    // (on Left, a line a bean must be planted for shows once it is: the bean's own line shows until then, and the line
    // behind it would send the player to a place they cannot yet reach, as the Gold Skulltula on the bean platform;
    // Feasible needs no wait, a feasible line has its bean planted)
    if (shown && !rewardsOff.has(l.reward) && !(show === "left" && waitsForBean(c, states, i)))
      g.lines.push(i);
  });
  for (const g of by.values())
    g.lines.sort((a, b) => ORDER[states[a]] - ORDER[states[b]] || c.lines[a].chapter - c.lines[b].chapter);
  return [...by.values()].filter((g) => g.lines.length).sort((a, b) => rank(c.kinds, a.kind) - rank(c.kinds, b.kind));
}

/** What the corner panel shows in `area` at its `page`: `feasible`, how many of the area's lines are feasible; `lines`,
 *  the pinned lines not done (by `pinned`'s order, `pinnedMax` at most, from any area), then a page of the rest (the
 *  pins past `pinnedMax`, then the area's feasible lines not pinned), `max` lines in all; `pages`, how many pages the
 *  rest takes (the page asked wraps round) */
export function cornerLines(c: Catalogue, states: State[], area: string, pinned: readonly string[], max: number,
  pinnedMax: number, page: number): { feasible: number; lines: number[]; pages: number } {
  const index = new Map(c.lines.map((l, i) => [l.id, i]));
  const all = pinned.map((id) => index.get(id)).filter((i): i is number => i !== undefined && states[i] !== "done");
  const pins = all.slice(0, pinnedMax);
  const here = c.lines.map((_, i) => i).filter((i) => c.lines[i].area === area && c.lines[i].place !== STORY
    && states[i] === "available");
  const rest = [...all.slice(pinnedMax), ...here.filter((i) => !all.includes(i))];
  const room = Math.max(1, max - pins.length);
  const pages = Math.max(1, Math.ceil(rest.length / room));
  const from = (page % pages) * room;
  return { feasible: here.length, lines: [...pins, ...rest.slice(from, from + room)], pages };
}

/** The story's next step: its first line not done, what is feasible first (-1 when all is done) */
export function nextStep(c: Catalogue, states: State[]): number {
  let best = -1;
  c.lines.forEach((l, i) => {
    if (l.place !== STORY || states[i] === "done")
      return;
    if (best < 0 || (states[i] === "available" && states[best] !== "available")
      || (states[i] === states[best] && l.chapter < c.lines[best].chapter))
      best = i;
  });
  return best;
}

/** Done and all of one kind, over the whole catalogue (the header's Skulltulas, and its hearts: Pieces of Heart and Heart Containers) */
export function kindCount(c: Catalogue, states: State[], kind: string): { done: number; total: number } {
  let done = 0, total = 0;
  c.lines.forEach((l, i) => {
    if (l.kind === kind) {
      total++;
      done += states[i] === "done" ? 1 : 0;
    }
  });
  return { done, total };
}

// ---- the texts ----

const capital = (s: string): string => s ? s[0].toUpperCase() + s.slice(1) : s;

/** The catalogue's texts in one language, each read once: `of` is longshot/progress's text (a test's table in the
 *  tests), its keys a line's id for its name, `<id>.reward`, `.needs`, `.detail`, `chapter.<n>`, `place.<key>`,
 *  `kind.<kind>` and `reward.<reward>` */
export class Texts {
  private readonly kept = new Map<string, string>();

  constructor(private readonly of: (key: string) => string | null) {}

  /** The text of `key` ("" when the catalogue has none) */
  get(key: string): string {
    let t = this.kept.get(key);
    if (t === undefined) {
      t = this.of(key) ?? "";
      this.kept.set(key, t);
    }
    return t;
  }

  name(l: Line): string {
    return this.get(l.id) || l.id;
  }

  chapter(n: number): string {
    return this.get(`chapter.${n}`);
  }

  place(key: string): string {
    return this.get(`place.${key}`) || key;
  }

  kind(key: string): string {
    return this.get(`kind.${key}`) || key;
  }

  reward(key: string): string {
    return this.get(`reward.${key}`) || key;
  }

  /** Reward, needs, detail, as the catalogue writes them: each shows on its own, so each starts with a capital */
  parts(l: Line): [string, string, string] {
    return [capital(this.get(`${l.id}.reward`)), capital(this.get(`${l.id}.needs`)), capital(this.get(`${l.id}.detail`))];
  }
}

/** A line's name under its area's (the corner panel, the pause menu's page): the area's name and its separator at its
 *  start are not said again ("Lost Woods, bridge" under Lost Woods: "Bridge"); as it is when nothing follows them */
export function withoutPlace(name: string, places: string[]): string {
  for (const p of places) {
    if (!p || !name.toLowerCase().startsWith(p.toLowerCase())) continue;
    const rest = name.slice(p.length).replace(/^\s*[,:\-–·：，、]\s*/, "");
    if (rest && rest.length < name.length - p.length) return capital(rest);
  }
  return name;
}

/** What a value cell says, and how it reads */
export interface Cell {
  tone: "plain" | "missing" | "done";
  text: string;
}

/** The reward when the line's name does not say it already */
export function reward(c: Catalogue, tx: Texts, l: Line): string {
  const r = tx.parts(l)[0];
  if (c.rewardInName.has(l.kind))
    return "";
  return !r || tx.name(l).toLowerCase().includes(r.toLowerCase()) ? "" : r;
}

/** The value cell's one thing to know, by what the line is: done; not feasible yet, what it needs or that it comes
 *  later in the story; a chest's, a side quest's, a minigame's or the story's reward; for the rest, what it needs, else
 *  how to do it. As the catalogue writes it (Texts.parts): the cell cuts it with "…" where it has no more room, and the
 *  line chosen shows it in full below the list */
export function cell(c: Catalogue, tx: Texts, l: Line, s: State, words: { done: string; later: string }): Cell {
  if (s === "done")
    return { tone: "done", text: words.done };
  const [, needs, detail] = tx.parts(l);
  if (s === "locked")
    return { tone: "missing", text: needs || words.later };
  const r = reward(c, tx, l);
  if (r && (rank(c.kinds, l.kind) <= rank(c.kinds, "minigame") || l.kind === "chest"))
    return { tone: "plain", text: r };
  return { tone: "plain", text: needs || detail };
}
