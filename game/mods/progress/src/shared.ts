// What the window, the corner panel and the marks share: the catalogue, its texts and each line's state, from
// longshot/progress (the game reads the save's values and works the states out, once for every mod: Progress keeps
// no catalogue of its own), the map's placements for the marks and Link's area, and the areas' names as the game gives
// them.

import { ArgumentError } from "longshot";
import { flags, mapLoaded, state } from "longshot/game";
import { state as playerState } from "longshot/player";
import { read } from "longshot/content";
import { lang } from "longshot/i18n";
import { mount } from "longshot/ui";
import type { Mounted, UiElement } from "longshot/ui";
import { after, now } from "longshot/time";
import { catalogue as progressCatalogue, changed, details, lists, states, text } from "longshot/progress";
import log from "longshot/log";
import { registry } from "longshot/mods";
import { save } from "longshot/storage";
import { PlacementReads, STORY, Texts, areaMaps, areaOf, catalogueOf, mapAreaOf, nearestArea, placeId, poesCaught }
  from "./view.ts";
import type { Catalogue, State } from "./view.ts";

let catalogue: Catalogue | null = null;
let broken = "";
let loading: Promise<Catalogue | null> | null = null;

/** The catalogue, asked of the game at the first call (its placements are resolved from the player's game then, on
 *  a thread of the game's: not as the mod starts, but when the window or a companion first needs it), and the areas'
 *  names in the menu's language (again in another); null when it cannot be read (`brokenWhy` says why) */
export function load(): Promise<Catalogue | null> {
  if (!loading) {
    let asked: Promise<Awaited<ReturnType<typeof progressCatalogue>>>;
    try {
      asked = progressCatalogue();
    } catch (e) {
      asked = Promise.reject(e);
    }
    // (the lines' tests tell which bean each line waits on; without them, every line shows)
    const tests = Promise.resolve().then(() => details()).then((ds) => ds.map((d) => d.test), () => [] as string[]);
    // (a Heart Container is the heart line with a reward of its own: a Piece of Heart's name says what it gives)
    loading = Promise.all([asked, tests])
      .then(([lines, ts]) => catalogueOf(lines, lists(), (l) => !!text(`${l.id}.reward`, { language: "en" }), ts))
      .catch((e: unknown) => {
        broken = (e as Error)?.message ?? String(e);
        return null;
      });
  }
  const language = lang();
  return loading.then((c) => c && readNames(c, language).then(() => (catalogue = c)));
}

/** The catalogue once it and the areas' names in the menu's language are read (load), else null */
export function catalogueNow(): Catalogue | null {
  return namesLang === lang() ? catalogue : null;
}

export function brokenWhy(): string {
  return broken;
}

/** The catalogue's texts in the menu's language, made again when it changes */
let texts: Texts | null = null;
let textsLang = "";
export function textsNow(): Texts {
  const language = lang();
  if (!texts || language !== textsLang) {
    textsLang = language;
    texts = new Texts((key) => text(key, { language }));
  }
  return texts;
}

/** states() as read last: the same array while no line's state changed */
let kept: State[] | null = null;

/** Every line's state now, or null with no save loaded (or the catalogue's placements still being resolved): the
 *  game's last read, at most 3 s old (longshot/progress's states(), which starts a read a second at most), the same
 *  array as long as no line's state changed */
export function statesNow(): State[] | null {
  const now = states();
  if (!now || !kept || now.length !== kept.length || now.some((s, i) => s !== kept?.[i]))
    kept = now;
  return kept;
}

/** Who wants the lines' changes now (the window open, the corner panel or the labels in play): while one does,
 *  Progress listens to longshot/progress's `changed`, so the game reads the save's values once a second; with none,
 *  nothing is read */
const followers = new Set<string>();
let listening: { off(): void } | null = null;

export function follow(who: string, on: boolean): void {
  if (on)
    followers.add(who);
  else
    followers.delete(who);
  if (followers.size && !listening)
    // (the frame after: the event's own frame keeps its cost)
    listening = changed.on(() => after(0, () => {
      for (const fn of onChangeFns)
        fn();
    }));
  else if (!followers.size && listening) {
    listening.off();
    listening = null;
  }
}

const onChangeFns = new Set<() => void>();

/** `fn` runs when a read of the game moved a line's state: the window and the companions show it then */
export function onChange(fn: () => void): { off(): void } {
  onChangeFns.add(fn);
  return { off: () => void onChangeFns.delete(fn) };
}

// ---- the window (main.tsx draws it) ----

/** The Progress window: mounted with the focus when it opens (the game gets no input until it closes), unmounted when
 *  it closes */
let win: Mounted | null = null;

/** Whether the Progress window is open (the corner panel stays off under it): a root the game let go of by itself, or
 *  whose mount threw, is not, and its key opens it again */
export const windowOpen = (): boolean => win?.isMounted === true;

export function openWindow(el: UiElement): void {
  win = mount(el, { open: true, focus: true });
}

export function closeWindow(): void {
  win?.unmount();
  win = null;
}

// ---- the map's placements, and the area Link is in ----

/** The catalogue's placements' positions in the map Link is in, its reads asked again when refused (PlacementReads) */
const placements = new PlacementReads(
  (map) => read.placements(map),
  now,
  (map, e) => log.warn(`progress: the placements of ${map} cannot be read (${(e as Error)?.message ?? e}): no labels`
    + ` there, tried again every ${PlacementReads.RETRY_MS / 1000} s`),
  // (Link's area in the field comes from them: whoever follows the states reads it again)
  () => {
    for (const fn of onChangeFns)
      fn();
  });

/** The positions of the catalogue's placements in the map Link is in, by id: empty until the map's are read */
export function positionsNow(c: Catalogue): ReadonlyMap<string, [number, number, number]> {
  return placements.of(c, state().map ?? null);
}

/** Whether Link's area can be told now: anywhere but inside Hyrule Field, where it is the nearest line's, once the
 *  map's placements are read (before, the save's place, written when it last saved, would name the area he came
 *  from). The corner panel and the pause menu's page wait for it */
export function areaKnown(c: Catalogue): boolean {
  const map = state().map ?? null;
  if (areaOf(map, null) !== "HyruleField")
    return true;
  positionsNow(c);
  return placements.readOf(map);
}

/** Link's last place seen, and the map it is in: the pause menu stops his update a quarter second in (player.state()
 *  has none then), and its page still names his area by it. Gone with the map or the save */
let seen: { map: string; at: [number, number, number] } | null = null;

/** Link's place kept, while he is there (game.paused's start: the pause menu's page names his area by it) */
export function seeLink(): void {
  const map = state().map, me = playerState()?.position;
  if (map && me)
    seen = { map, at: [me.x, me.y, me.z] };
}

/** Link's last place seen in the map he is in now (null: none seen there) */
export function linkSeenNow(): [number, number, number] | null {
  seeLink();
  return seen && seen.map === (state().map ?? null) ? seen.at : null;
}

/** The area Link is in now (inside Hyrule Field, the area of the line nearest him, or of his last place seen in this
 *  map while the pause menu stops his update; the field when the map's placements are read and name no area by him:
 *  none of the catalogue's, or no place of his known) */
export function hereNow(c: Catalogue): string {
  const g = state(), map = g.map ?? null;
  const at = linkSeenNow();
  const near = at ? nearestArea(c, positionsNow(c), at) : null;
  return areaOf(map, g.savedPlace ?? null, near ?? (areaKnown(c) ? "HyruleField" : null));
}

// (a read of the map before that ends after the load is not taken for this one's; Link's place was the last map's)
mapLoaded.on(() => {
  placements.reset();
  seen = null;
});

// ---- the areas' names, the game's own ----

/** The areas' names as the game names them on its map screen (content.read), in namesLang: read once a language, all
 *  of them before the catalogue shows in it (catalogueNow), so no view is drawn before they are there */
let names = new Map<string, string>();
let namesLang = "";
/** The language whose names are asked last, and that read */
let namesAsked = "";
let namesRead: Promise<void> = Promise.resolve();

function readNames(c: Catalogue, language: string): Promise<void> {
  if (language !== namesAsked) {
    namesAsked = language;
    const got = new Map<string, string>();
    namesRead = Promise.all(c.places.map((k) => readName(k, language).then((n) => void (n && got.set(k, n)), () => {})))
      .then(() => {
        if (namesAsked === language) {
          names = got;
          namesLang = language;
        }
      });
  }
  return namesRead;
}

function readName(key: string, language: string): Promise<string | null> {
  // (an area is a map's name to its first "_", which mapName takes; Lake Hylia and Lon Lon Ranch are no maps of their
  // own, inside Hyrule Field: their label in the place names' file, as the save's caption names them)
  // (a call refuses at once what it cannot take, a language the game has no archive of among them: no name then)
  const safely = (f: () => Promise<string | null>): Promise<string | null> => {
    try {
      return f();
    } catch (e) {
      return e instanceof ArgumentError ? Promise.resolve(null) : Promise.reject(e);
    }
  };
  const label = (): Promise<string | null> => safely(() => read.text("LocationMsg/Location.msbt", key, { language }));
  return safely(() => read.mapName(key, { language })).then((n) => n ?? label(), () => label());
}

// ---- the map tab: an area's map and its lines' places; the marks set on the spot ----

/** An area's map on the map screen: the map's name and its frame (content.read.mapFrame) */
export interface AreaMap {
  map: string;
  frame: NonNullable<Awaited<ReturnType<typeof read.mapFrame>>>;
}

/** Each area's maps by Link's age, read once a run (when a read failed, asked again at the next ask) */
const maps = new Map<string, Promise<AreaMap[]>>();

/** The map screen's maps of an area (a catalogue's area key), each the game has: Link's age's (`<area>_Child`,
 *  `<area>_Adult`), the area's own name's (a dungeon's), the other age's; for the lake and the ranch, whose places are
 *  in Hyrule Field's maps (mapAreaOf), their own pictures first (the game's map screen has them, framed in the field's
 *  coordinates), then the field's. The map tab shows the one that draws most of its points (bestMap) */
export function areaMapChoices(area: string): Promise<AreaMap[]> {
  const adult = state().age === "adult", of = mapAreaOf(area), key = `${area}/${adult}`;
  let got = maps.get(key);
  if (!got) {
    const own = (a: string): string[] => (adult ? [`${a}_Adult`, a, `${a}_Child`] : [`${a}_Child`, a, `${a}_Adult`]);
    const names = of === area ? own(area) : [...own(area), ...own(of)];
    // (one read failed, refused at once or later, keeps the others: the area's own map stays when a fallback's fails;
    //  with none left, the first failure. Any failed: the next ask reads them all again)
    let failed: unknown = null;
    got = (async (): Promise<AreaMap[]> => {
      const out: AreaMap[] = [];
      for (const map of names) {
        let frame: AreaMap["frame"] | null = null;
        try {
          frame = await read.mapFrame(map);
        } catch (e) {
          failed ??= e;
        }
        if (frame)
          out.push({ map, frame });
      }
      if (!out.length && failed)
        throw failed;
      return out;
    })();
    // (a read with a failure is not kept, in either cache: the map tab, reopened, asks again and reads all again)
    got.then((m) => {
      if (failed)
        maps.delete(key);
      else
        mapsRead.set(key, m);
    }, () => maps.delete(key));
    maps.set(key, got);
  }
  return got;
}

/** The maps read so far, by the same key: what the map tab shows at once, with no frame of "…" */
const mapsRead = new Map<string, AreaMap[]>();

/** An area's maps if they were read already (undefined: not yet) */
export function areaMapChoicesNow(area: string): AreaMap[] | undefined {
  return mapsRead.get(`${area}/${state().age === "adult"}`);
}

/** Where a placement lies, the map it is in, its room in a dungeon (its DefaultDungeonRoomIndex) and a Hyrule Field
 *  Big Poe's spot (its PoeBig_FenceID, poesCaught's) */
export interface Place {
  at: [number, number, number];
  map: string;
  room?: number;
  fence?: number;
}

/** The Hyrule Field Big Poes' spots caught in the save being played (poesCaught), null when the game's arrays cannot be
 *  read (before its flags are made, a build that has none of them) */
export function poesCaughtNow(): Set<number> | null {
  try {
    return poesCaught(flags.getArray("PoeBigInfoData.FenceId"), flags.getArray("PoeBigInfoData.IsCompleted"),
      flags.enumArray("PoeBigInfoData.BottleType") as (string | null)[] | null);
  } catch {
    return null;
  }
}

/** Each area's places of the catalogue's lines, by placement id, each map's, read once a run */
const places = new Map<string, Promise<ReadonlyMap<string, readonly Place[]>>>();

/** The places read so far, by area */
const placesRead = new Map<string, ReadonlyMap<string, readonly Place[]>>();

/** An area's places if they were read already (undefined: not yet) */
export function areaPlacesNow(area: string): ReadonlyMap<string, readonly Place[]> | undefined {
  return placesRead.get(mapAreaOf(area));
}

/** The catalogue's placements in an area's maps (view.ts's areaMaps: both ages', their `_Alternative`s and its own
 *  name's: a line placed in any shows), and its facilities' doors, by doorKey (view.ts's DOORS): by id, each map's
 *  place of it (placeIn takes the one of the map Link is in, else of his age's); a read refused (the content queue
 *  full) rejects, and is asked again at the next ask */
export function areaPlaces(c: Catalogue, area: string): Promise<ReadonlyMap<string, readonly Place[]>> {
  const of = mapAreaOf(area);
  let got = places.get(of);
  if (!got) {
    const wanted = new Set(c.lines.flatMap((l) => l.placements));
    // (one map after the other, each list let go once sifted: a field's are long; a name the game has no map of reads
    //  null, a read refused at once rejects as one refused later)
    got = (async () => {
      const found = new Map<string, Place[]>();
      for (const map of areaMaps(of, false))
        for (const p of (await read.placements(map)) ?? []) {
          const id = placeId(p, wanted);
          if (!id)
            continue;
          const params = p.params as { DefaultDungeonRoomIndex?: unknown; PoeBig_FenceID?: unknown } | null | undefined;
          const room = params?.DefaultDungeonRoomIndex, fence = params?.PoeBig_FenceID;
          const place: Place = typeof room === "number" ? { at: p.position, map, room } : { at: p.position, map };
          if (typeof fence === "number")
            place.fence = fence;
          found.set(id, [...(found.get(id) ?? []), place]);
        }
      return found;
    })();
    got.then((m) => placesRead.set(of, m), () => places.delete(of));
    places.set(of, got);
  }
  return got;
}

/** The lines marked on the spot (in Longshot's registry `markers`, which the game draws in the world), by id: each
 *  until it is done or a save is loaded. While one is, Progress follows the lines' states (a read a second), so a mark
 *  goes once done */
const marked = new Map<string, { remove(): void; p: Place | null }>();

export const isMarked = (id: string): boolean => marked.has(id);
/** The lines marked, in the order they were (the corner panel shows them first, pinned) */
export const markedIds = (): string[] => [...marked.keys()];
/** The marks on the spot (the lines pinned alone left out): each line's id and its place */
export const markedPlaces = (): [string, Place][] =>
  [...marked].flatMap(([id, m]) => (m.p ? [[id, m.p] as [string, Place]] : []));
export const markCount = (): number => marked.size;

/** Who shows the marks (the window's header): told once a mark is set or taken away */
const markWatchers = new Set<() => void>();
export function onMarks(fn: () => void): () => void {
  markWatchers.add(fn);
  return () => {
    markWatchers.delete(fn);
  };
}

function marksChanged(): void {
  follow("markers", marked.size > 0);
  for (const w of markWatchers)
    w();
}

/** The spawn a line shown at several on the map (a Big Poe: poeSpots) was marked at, by the line's id */
const markSpots = new Map<string, number>();
export const markedSpot = (id: string): number | undefined => markSpots.get(id);

/** Every mark on the spot taken away */
export function clearMarks(): void {
  for (const m of marked.values())
    m.remove();
  marked.clear();
  markSpots.clear();
  marksChanged();
}

/** A line marked on the spot at `p` (at its spawn `spot`, for a line shown at several), or its mark taken away when it
 *  has one. Its entry in Longshot's `markers` has no label: the game's world layer draws its ring, a minimap or a
 *  compass reads its point, and companions.tsx labels it in the world, in the look of its other labels. With no `p` (a
 *  line placed nowhere: a story step, a trade), it is pinned alone: the corner panel shows it first, the world draws
 *  nothing */
export function toggleMark(id: string, p: Place | null, spot?: number): void {
  const had = marked.get(id);
  markSpots.delete(id);
  if (had) {
    had.remove();
    marked.delete(id);
  } else {
    const ring = p ? registry("markers").add({ x: p.at[0], y: p.at[1], z: p.at[2], map: p.map, color: MARK_COLOR }) : null;
    marked.set(id, { remove: () => ring?.remove(), p });
    if (spot !== undefined)
      markSpots.set(id, spot);
  }
  marksChanged();
}

/** A mark's colour: the window's accent */
const MARK_COLOR = "#e9b949";

// (a save loaded, or the title screen: the marks were the last save's, its lines' states not this one's, and Link's
//  place)
save.loaded.on(() => {
  clearMarks();
  seen = null;
});

// (a line marked and since done: its mark goes, at the read that tells it)
onChange(() => {
  const c = catalogue, now = statesNow();
  if (!c || !now || !marked.size)
    return;
  c.lines.forEach((l, i) => {
    if (now[i] === "done" && marked.has(l.id))
      toggleMark(l.id, null);
  });
});

/** An area's name: the game's own, else the catalogue's (the story's, always) */
export const placeName = (key: string): string => (key === STORY ? undefined : names.get(key)) ?? textsNow().place(key);
