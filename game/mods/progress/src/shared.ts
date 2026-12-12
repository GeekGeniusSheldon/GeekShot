// What the window, the corner panel and the marks share: the catalogue, its texts and each line's state, from
// longshot/progress (the game reads the save's values and works the states out, once for every mod: Progress keeps
// no catalogue of its own), the map's placements for the marks and Link's area, and the areas' names as the game gives
// them.

import { ArgumentError } from "longshot";
import { mapLoaded, state } from "longshot/game";
import { state as playerState } from "longshot/player";
import { read } from "longshot/content";
import { lang } from "longshot/i18n";
import { mount } from "longshot/ui";
import type { Mounted, UiElement } from "longshot/ui";
import { after, now } from "longshot/time";
import { catalogue as progressCatalogue, changed, lists, states, text } from "longshot/progress";
import log from "longshot/log";
import { PlacementReads, STORY, Texts, areaOf, catalogueOf, nearestArea } from "./view";
import type { Catalogue, State } from "./view";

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
    loading = asked.then((lines) => catalogueOf(lines, lists())).catch((e: unknown) => {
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

/** The area Link is in now (inside Hyrule Field, the area of the line nearest him) */
export function hereNow(c: Catalogue): string {
  const g = state(), me = playerState()?.position;
  const near = me ? nearestArea(c, positionsNow(c), [me.x, me.y, me.z]) : null;
  return areaOf(g.map ?? null, g.savedPlace ?? null, near);
}

// (a read of the map before that ends after the load is not taken for this one's)
mapLoaded.on(() => placements.reset());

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

/** An area's name: the game's own, else the catalogue's (the story's, always) */
export const placeName = (key: string): string => (key === STORY ? undefined : names.get(key)) ?? textsNow().place(key);
