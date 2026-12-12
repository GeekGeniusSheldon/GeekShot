// The Progress window's rules, apart from its drawing (main.tsx): the list the window shows, from the catalogue and the
// lines' states that longshot/progress gives (the game works the states out, once for every mod), and each line's
// texts. Pure, so the tests run it alone.
//
// The list is the launcher's Progress page's: the story's next steps first, then area by area (the area Link is in
// first, then those with something feasible, then the story's order), each area's lines by kind, what is done or
// feasible first. What it shows is one choice of three (Show: what is feasible now, what is left, or all of the game
// with what is done); the first two stop at the current chapter. Each line's value cell says the one thing to know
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
  /** The kinds of lines, in the order an area shows them */
  kinds: string[];
  /** The kinds whose lines say what they give by their kind or name (a Piece of Heart, a token) */
  rewardInName: ReadonlySet<string>;
  /** The kinds of reward the window filters by; the last takes what no other fits */
  rewards: string[];
}

/** The catalogue as the window keeps it, from longshot/progress's catalogue() (its lines, as they are) and lists() */
export function catalogueOf(lines: readonly Line[], ls: ReturnType<typeof lists>): Catalogue {
  return {
    lines,
    chapters: ls.chapters.length,
    places: ls.places.map((p) => p.key),
    areas: ls.areas.map((a) => a.key),
    kinds: ls.kinds.map((k) => k.key),
    rewardInName: new Set(ls.kinds.filter((k) => k.rewardInName).map((k) => k.key)),
    rewards: ls.rewards.map((r) => r.key),
  };
}

/** A line's state now, as longshot/progress's states() says it: "available", not done and feasible now (one of its
 *  paths has every requirement met) */
export type State = "done" | "available" | "locked";

/** Each kind's built-in icon (longshot/ui's Icon names) */
export const KIND_ICONS: Record<string, IconName> = {
  story: "flag", quest: "flag", minigame: "clock", trade: "rupee", chest: "key", heart: "heart", fairy: "plus",
  bean: "dot", poe: "eye", skulltula: "star",
};

/** The lines worth a mark in the world now: feasible, not done, with a placement in `positions` (by its id); at most
 *  `max`, the nearest to `from` first when it is known, and none farther than `reach` metres from it */
export function marks(c: Catalogue, states: State[], positions: ReadonlyMap<string, [number, number, number]>,
  from: [number, number, number] | null, max: number, reach = Infinity): { line: number; at: [number, number, number] }[] {
  // (each one's distance worked out once, not at every comparison of the sort; none farther than reach from `from`)
  const out: { line: number; at: [number, number, number]; d: number }[] = [];
  const far = from ? reach * reach : Infinity;
  for (let i = 0; i < c.lines.length; i++) {
    if (states[i] !== "available")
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

  /** A map loaded: what was read or refused before goes, its next read asked at once */
  reset(): void {
    this.map = "";
    this.positions = new Map();
    this.retryAt = 0;
    this.refused = 0;
  }
}

/** Of the lines of Hyrule Field's areas placed in `positions` (the map's), the area of the one nearest `at`: the game
 *  keeps no place of Link's to read inside the field (its own place volumes only show a banner, the ranch's at its
 *  gate), so its lines tell the lake, the ranch and the field apart */
export function nearestArea(c: Catalogue, positions: ReadonlyMap<string, [number, number, number]>,
  at: [number, number, number]): string | null {
  let best = Infinity, area: string | null = null;
  for (const l of c.lines) {
    if (!IN_FIELD.has(l.place))
      continue;
    for (const id of l.placements) {
      const p = positions.get(id);
      if (!p)
        continue;
      const d = (p[0] - at[0]) ** 2 + (p[1] - at[1]) ** 2 + (p[2] - at[2]) ** 2;
      if (d < best) {
        best = d;
        area = l.place;
      }
    }
  }
  return area;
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
 *  is done; the rewards switched off left out. "feasible" and "left" stop at the current chapter */
export function groups(c: Catalogue, states: State[], zone: string, show: Show, rewardsOff: ReadonlySet<string>): Group[] {
  const cur = current(c, states);
  const by = new Map<string, Group>();
  c.lines.forEach((l, i) => {
    if ((zone === STORY) !== (l.place === STORY) || (zone !== STORY && l.area !== zone))
      return;
    const g = by.get(l.kind) ?? { kind: l.kind, done: 0, total: 0, lines: [] };
    by.set(l.kind, g);
    const s = states[i];
    g.total++;
    g.done += s === "done" ? 1 : 0;
    // (what is feasible now is, whatever its chapter, so the area's count and its list agree; what is left stops at the
    // current chapter)
    const shown = show === "all" || (show === "left" ? s !== "done" && l.chapter <= cur : s === "available");
    if (shown && !rewardsOff.has(l.reward))
      g.lines.push(i);
  });
  for (const g of by.values())
    g.lines.sort((a, b) => ORDER[states[a]] - ORDER[states[b]] || c.lines[a].chapter - c.lines[b].chapter);
  return [...by.values()].filter((g) => g.lines.length).sort((a, b) => rank(c.kinds, a.kind) - rank(c.kinds, b.kind));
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
