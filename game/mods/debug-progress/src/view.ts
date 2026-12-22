// The Progress and Collectibles pages' rows, from the catalog and the values (longshot/progress-host): pure, so the tests
// check them with a catalog of their own. A row's key says what it changes: "g:<group>" a whole part of the story or
// a side quest, "f:<flag>" one flag (a switch, a count, a chapter's step, a chest's or a collectible's flag).

import type { ChecklistItem } from "longshot/ui/kit";
import type {
  ProgressHostArea, ProgressHostCatalog, ProgressHostGroup, ProgressHostUse, ProgressHostValues,
} from "longshot/progress-host";

/** A text in the player's language (longshot/i18n's t). */
export type Tr = (text: string) => string;

/** A group's states, by the values' number: 0 not done, 1 part done, 2 done. */
export const STATES = ["Not done", "Part done", "Done"] as const;

/** The slots of system/menu the pages fill. */
export const SLOTS = { progress: "debug_progress", collectibles: "debug_collectibles" } as const;

/** A row's key: a whole group's, or a flag's. */
export const groupKey = (g: number) => `g:${g}`;
export const flagKey = (f: number) => `f:${f}`;

/** What a row's key changes. */
export function keyOf(key: string): { group: number } | { flag: number } | null {
  const n = Number(key.slice(2));
  if (!Number.isInteger(n) || n < 0)
    return null;
  return key.startsWith("g:") ? { group: n } : key.startsWith("f:") ? { flag: n } : null;
}

/** Flag `f`'s name in the game ("" a placement's flag's). */
export const nameOf = (cat: ProgressHostCatalog, f: number) => cat.flags.name[f] ?? "";

/** Flag `f`'s home: where the game uses it most, its index in `places`; undefined none. */
function homeOf(cat: ProgressHostCatalog, f: number): number | undefined {
  const h = cat.flags.home[f] ?? -1;
  return h >= 0 ? h : undefined;
}

/** The chapters by their flag, made once for a catalog (every row asks). */
let chaptersMade: { cat: ProgressHostCatalog; by: Map<number, number> } | null = null;

/** The chapter flag `f` is, its index in `chapters`; undefined none. */
function chapterOf(cat: ProgressHostCatalog, f: number): number | undefined {
  if (chaptersMade?.cat !== cat)
    chaptersMade = { cat, by: new Map(cat.chapters.map((ch, i) => [ch.flag, i] as const)) };
  return chaptersMade.by.get(f);
}

/** The prizes by their flag, made once for a catalog. */
let prizesMade: { cat: ProgressHostCatalog; by: Map<number, ProgressHostCatalog["prizes"][number]> } | null = null;

function prizeOf(cat: ProgressHostCatalog, f: number) {
  if (prizesMade?.cat !== cat)
    prizesMade = { cat, by: new Map((cat.prizes ?? []).map((p) => [p.flag, p] as const)) };
  return prizesMade.by.get(f);
}

/** The items flag `f`'s prize gives, by their names in the player's language ("" not a prize): its row's help and the
 *  search say them. */
export function prizeNames(cat: ProgressHostCatalog, f: number): string {
  return prizeOf(cat, f)?.items.map((i) => cat.items[i] ?? readable(i.replace(/^Item_/, ""))).join(" / ") ?? "";
}

/** What ticking flag `f`'s row gives, as its help says it, when it is a prize no chest gives ("" none, or the pages give
 *  nothing: `gifts` off): an item by its name in the player's language, or an upgrade's next size. */
export function prizeHelp(cat: ProgressHostCatalog, f: number, tr: Tr, gifts = true): string {
  const p = prizeOf(cat, f);
  if (!p || !gifts)
    return "";
  const names = prizeNames(cat, f);
  return p.upgrade
    ? `${tr("Ticked gives the next size up, unticked takes the biggest back (while the Debug tools are on):")} ${names}.`
    : `${tr("Ticked gives its prize, unticked takes it back (while the Debug tools are on):")} ${names}.`;
}

/** Adds `x` to `key`'s list in `by` (in place: a list copied for each flag made the walks of the catalog's thousands of
 *  flags quadratic, past the script's time in one frame). */
function addTo<K>(by: Map<K, number[]>, key: K, x: number) {
  const list = by.get(key);
  if (list)
    list.push(x);
  else
    by.set(key, [x]);
}

/** A flag's game name in words: its parts (by `_` and `.`) apart, each split where a capital starts a word
 *  (`ForestTemple_IsInBattle`: "Forest Temple · Is In Battle"). */
export function readable(name: string): string {
  const parts = name.split(/[._]+/).filter((p) => p.length > 0)
    .map((p) => p.replace(/([a-z0-9])([A-Z])/g, "$1 $2").replace(/([A-Z]+)([A-Z][a-z])/g, "$1 $2"));
  return parts.length ? parts.join(" · ") : name;
}

/** A group's title: the game's own name of it in the player's language (a dungeon's), else its label translated. */
export const groupTitle = (g: ProgressHostGroup, tr: Tr) => g.name || tr(g.label);

/** A group's state as its title's value. */
export function stateText(state: number | undefined, tr: Tr): string {
  return state !== undefined && state >= 0 && state < STATES.length ? tr(STATES[state]!) : "";
}

/** The whole part done (true) or not done (false) for a pick of its row: Done or Not done as picked; Part done, which is
 *  never set, the other way from where it is (so stepping by one from either end reaches the other). The state it has
 *  already picked, the list opened and left as it was: null, no change. */
export function wholePick(state: number, picked: number): boolean | null {
  if (picked === state)
    return null;
  if (picked === 2)
    return true;
  if (picked === 0)
    return false;
  return state !== 2;
}

/** The most UTF-8 bytes a pick's option may take (longshot/ui's options) and a row's label (its name). */
export const OPTION_BYTES = 128;
export const LABEL_BYTES = 256;

/** A text cut to at most `max` UTF-8 bytes, at a character, ending in "…" when cut (the quest log's sentences can be
 *  longer than a pick's option may be: the UI refuses the whole row then). */
export function fit(text: string, max: number): string {
  // (one pass: where the text stops fitting whole (`end`), and where a cut leaving room for the 3 bytes of "…" ends)
  let bytes = 0;
  let room = 0;
  let end = 0;
  for (const ch of text) {
    const c = ch.codePointAt(0)!;
    bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    if (bytes > max)
      return `${text.slice(0, room).trimEnd()}…`;
    end += ch.length;
    if (bytes <= max - 3)
      room = end;
  }
  return text;
}

/** The counts a flag can hold: 32 bits, signed. */
export const COUNT_MIN = -2147483648;
export const COUNT_MAX = 2147483647;

/** A count as typed: a whole number a flag can hold; null for anything else (nothing is changed then). */
export function typedCount(text: string): number | null {
  const s = text.trim();
  const n = Number(s);
  return /^[+-]?\d{1,10}$/.test(s) && n >= COUNT_MIN && n <= COUNT_MAX ? n + 0 : null;
}

/** A count one step on (or back), no further than a flag can hold. */
export const steppedCount = (n: number, by: number) => Math.max(COUNT_MIN, Math.min(COUNT_MAX, n + by));

/** A flag's row: a chapter's steps to pick from, a count, a switch, or the value alone of one of named values whose names
 *  are not known (it can't be set); not known (no save, or the save has no entry
 *  of it) it is shown off and cannot be changed. */
function flagRow(cat: ProgressHostCatalog, values: ProgressHostValues | null, f: number, label: string, tr: Tr,
  help?: string): ChecklistItem {
  label = fit(label, LABEL_BYTES);
  const v = values?.flags[f] ?? null;
  const unknown = v === null;
  const why = unknown ? tr("Not in this save yet: load a save, or visit its area first.") : undefined;
  const chapter = chapterOf(cat, f);
  if (chapter !== undefined) {
    const ch = cat.chapters[chapter]!;
    const step = Math.max(0, Math.min(ch.steps.length - 1, v ?? 0));
    const at = ch.steps[step];
    const option = (s: { done?: string; name: string }, i: number) => fit(`${i}. ${s.done || s.name}`, OPTION_BYTES);
    // (its help: the step it is at in full (an option may be cut), then what comes next)
    return { key: flagKey(f), kind: "level", label, value: step, disabled: unknown,
      levels: ch.steps.map(option), help: why ?? said(at?.done ?? "", at?.next ?? "") ?? help };
  }
  if (cat.flags.kind[f] === "i")
    return { key: flagKey(f), kind: "count", label, value: v ?? 0, min: COUNT_MIN, max: COUNT_MAX, disabled: unknown,
      help: why ?? help };
  if (cat.flags.kind[f] === "e")
    return { key: flagKey(f), kind: "text", label, text: unknown ? "-" : String(v), disabled: true, help: why ?? help };
  return { key: flagKey(f), kind: "check", label, value: v === 1, disabled: unknown, help: why ?? help };
}

/** Each chest's number among those of its area that give the same thing (0: the only one), made once for a catalog. */
let chestsMade: { cat: ProgressHostCatalog; no: number[] } | null = null;

function chestNumber(cat: ProgressHostCatalog, c: number): number {
  if (chestsMade?.cat !== cat) {
    const by = new Map<string, number[]>();
    cat.chests.forEach((x, i) => addTo(by, `${x.area}/${x.item}`, i));
    const no = cat.chests.map(() => 0);
    for (const same of by.values())
      if (same.length > 1)
        same.forEach((i, n) => { no[i] = n + 1; });
    chestsMade = { cat, no };
  }
  return chestsMade.no[c] ?? 0;
}

/** What a chest gives, in the player's language where the game names it; numbered where its area has several of it
 *  ("Chest: Small Key 2"): the same number on every page and in the search, its help saying where it stands. */
export function chestLabel(cat: ProgressHostCatalog, c: number, tr: Tr): string {
  const chest = cat.chests[c]!;
  const item = cat.items[chest.item] ?? (chest.item.replace(/^(TBox_|Item_)/, "").replace(/_/g, " ") || tr("Chest"));
  const n = chestNumber(cat, c);
  return `${tr("Chest")}: ${item}${n ? ` ${n}` : ""}`;
}

/** Where a chest or a collectible is, for its help: its map and its place there ("" the map not known). */
function whereHelp(p: { readonly map?: string; readonly at?: string } | undefined, tr: Tr): string {
  return p?.map ? `${tr("Where:")} ${readable(p.map)}${p.at ? ` (${p.at})` : ""}.` : "";
}

/** The placed collectibles by their flag, made once for a catalog. */
let placedMade: { cat: ProgressHostCatalog; by: Map<number, ProgressHostArea["placed"][number]> } | null = null;

function placedOf(cat: ProgressHostCatalog, f: number) {
  if (placedMade?.cat !== cat)
    placedMade = { cat, by: new Map(cat.areas.flatMap((a) => a.placed.map((p) => [p.flag, p] as const))) };
  return placedMade.by.get(f);
}

/** The parts of a help that say something, as one text; undefined none. */
const said = (...parts: readonly string[]) => parts.filter((x) => x).join(" ") || undefined;

/** A chest's row's help: what ticking it gives (while the pages give anything), and where it stands. */
const chestHelp = (cat: ProgressHostCatalog, c: number, tr: Tr, gifts: boolean) =>
  said(givesHelp(cat.chests[c]!.gives, tr, gifts), whereHelp(cat.chests[c], tr));

/** A part's story rows: the whole part (Not done, Part done, Done), then each of its chapters' step. */
export function storyRows(cat: ProgressHostCatalog, values: ProgressHostValues | null, g: number, tr: Tr, gifts = true):
  ChecklistItem[] {
  const group = cat.groups[g]!;
  const state = values?.groups[g] ?? -1;
  const items: ChecklistItem[] = [{
    // (no save played, or its state not known: the game's answer then is a state of -1, nothing to change)
    key: groupKey(g), kind: "level", label: tr("All of it"), value: Math.max(0, state), disabled: values === null || state < 0,
    levels: STATES.map((s) => tr(s)),
    help: gifts
      ? tr("Done: its chapters on to where it ends, its switches set, its chests that matter opened and what each gives given, and its rewards. Not done: back to before it, what they gave taken back.")
      : tr("Done: its chapters on to where it ends, its switches set and its chests that matter opened. Not done: back to before it. Nothing is given or taken."),
  }];
  for (const s of group.steps) {
    const ch = cat.chapters[s.chapter]!;
    items.push(flagRow(cat, values, ch.flag, ch.title || readable(nameOf(cat, ch.flag)), tr));
  }
  return items;
}

/** A section of a part's page or another page: its flags and chests, a row each, under a title of their own. */
export interface PageSection {
  readonly key: string;
  /** Its title, in English (the page translates it), or a place's name in words. */
  readonly title: string;
  readonly flags: readonly number[];
  readonly chests: readonly number[];
  /** The start of its flags' names their rows leave out (the part's area: "ForestTemple"). */
  readonly strip: string;
  /** Its title is a name to show as it is (a room's, an NPC's), not a text to translate. */
  readonly named?: boolean;
  /** Its rows: the areas seen (`visited`: each named as its area), or flags of several places (`mixed`: the talks,
   *  each row's help saying whose). */
  readonly rows?: "visited" | "mixed";
}

/** A name's parts, by `_` and `.`. */
const partsOf = (name: string) => name.split(/[._]+/).filter((p) => p.length > 0);

/** The first part most of the names begin with (a part's area: "ForestTemple"), when a third of them do; else "". */
export function prefixOf(names: readonly string[]): string {
  const n = new Map<string, number>();
  for (const name of names) {
    const first = partsOf(name)[0];
    if (first)
      n.set(first, (n.get(first) ?? 0) + 1);
  }
  let best = "";
  let most = 0;
  for (const [p, c] of n)
    if (c > most) {
      best = p;
      most = c;
    }
  return most * 3 >= names.length && most > 1 ? best : "";
}

/** A name with `strip` and its `_` or `.` taken off its start. */
export function stripped(name: string, strip: string): string {
  return strip && name.length > strip.length && name.startsWith(strip) && /[._]/.test(name[strip.length]!)
    ? name.slice(strip.length + 1) : name;
}

/** What a place is, from its file's name (the catalog's `places`): a room's, an area's or a grotto's logic, another
 *  logic, a cutscene's, a talk's or another event's flow, the boss's; its area (the name's first part: "ForestTemple"),
 *  its title and where it goes on a page. */
export interface Place {
  readonly key: string;
  readonly kind: "room" | "area" | "logic" | "grotto" | "cutscene" | "event" | "talk" | "boss";
  readonly area: string;
  /** Its title in words ("Room 12", "Room A", "Cutscene 0010", "Hylia · 003 · Adult"). */
  readonly title: string;
  /** Its order on a page: rooms by number (or letter), then areas, logic, grottos, cutscenes, events, talks; the
   *  boss's last. */
  readonly order: number;
}

const KIND_ORDER = { room: 0, area: 1, logic: 2, grotto: 3, cutscene: 4, event: 5, talk: 6, boss: 7 } as const;

/** Place `key` (`flow`: an event flow's, the catalog's `flows`). */
export function placeOf(key: string, tr: Tr = (x) => x, flow = false): Place {
  const of = (kind: Place["kind"], area: string, title: string, n = 0): Place =>
    ({ key, kind, area, title, order: KIND_ORDER[kind] * 10000 + n });
  let m = /^(.+?)_(?:Level|Map)_Room_(\d+|[A-Z])(?:_|$)/.exec(key);
  if (m) {
    const n = /\d/.test(m[2]!) ? Number(m[2]) : m[2]!.charCodeAt(0) - 64;
    return of(/Boss/.test(m[1]!) ? "boss" : "room", m[1]!, `${tr("Room")} ${/\d/.test(m[2]!) ? n : m[2]}`, n);
  }
  m = /^(.+?)_Level_(?:Area|Field)_(\d+)/.exec(key);
  if (m)
    return of("area", m[1]!, `${tr("Area")} ${Number(m[2])}`, Number(m[2]));
  m = /^(.+?)_(?:Level_)?Hole_(\d+)/.exec(key);
  if (m)
    return of("grotto", m[1]!, `${tr("Grotto")} ${Number(m[2])}`, Number(m[2]));
  m = /^DmF?_([A-Za-z]+?)_(.+)$/.exec(key);
  if (m)
    return of(/Boss/.test(m[2]!) ? "boss" : "cutscene", m[1]!, `${tr("Cutscene")} ${readable(m[2]!)}`);
  m = /^npc_(.+)$/i.exec(key);
  if (m)
    return of("talk", "", readable(m[1]!));
  const first = partsOf(key)[0] ?? key;
  if (flow)
    return of("event", first, readable(key));
  if (/^[A-Za-z]+Boss/.test(key))
    return of("boss", first, readable(stripped(key, first)) || "Boss");
  return of("logic", first, readable(stripped(key, first)) || readable(key));
}

/** A text as it is: the places' words for the walks that show none of them. */
const asIs: Tr = (x) => x;

/** Each of the catalog's places as [placeOf] reads it, made once for a catalog and a language (a page asks for one for
 *  each of its thousands of flags, and each is a few regular expressions). */
let placesMade: { cat: ProgressHostCatalog; tr: Tr; list: (Place | undefined)[] } | null = null;

/** Place `p` of the catalog (its index in `places`). */
export function placeAt(cat: ProgressHostCatalog, p: number, tr: Tr = asIs): Place {
  if (placesMade?.cat !== cat || placesMade.tr !== tr)
    placesMade = { cat, tr, list: [] };
  let place = placesMade.list[p];
  if (!place) {
    const flows = flowsOf(cat);
    place = placeOf(cat.places?.[p] ?? "", tr, flows.has(p));
    placesMade.list[p] = place;
  }
  return place;
}

/** The catalog's event flows' places, as a set, made once for a catalog. */
let flowsMade: { cat: ProgressHostCatalog; set: Set<number> } | null = null;
function flowsOf(cat: ProgressHostCatalog): Set<number> {
  if (flowsMade?.cat !== cat)
    flowsMade = { cat, set: new Set(cat.flows ?? []) };
  return flowsMade.set;
}

/** A place's title on a page whose flags' area is `strip`: its own title, its area's name after it when that is
 *  another's (a cutscene of Kokiri Forest's on the Great Deku Tree's page). */
function placeTitle(p: Place, strip: string): string {
  return p.area && p.area !== strip && p.kind !== "talk" && p.kind !== "event" ? `${p.title} (${readable(p.area)})` : p.title;
}

/** What sets a flag where it is used most (the catalog's `by`), in words; "" when nothing there sets it. */
export function setBy(by: string | undefined, tr: Tr): string {
  if (!by)
    return "";
  const actor = /\(([^)]*)\)$/.exec(by)?.[1];
  if (by.startsWith("ActorLogicTreasureBox"))
    return tr("Set when its chest is opened.");
  if (by.startsWith("Gimmick_TreasureBoxAppear"))
    return tr("Set when a chest appears.");
  if (by.startsWith("HoldActorObserverBySensorHitInfo"))
    return actor && actor !== "Player" ? tr("Set when {what} reaches a spot.").replace("{what}", readable(actor))
      : tr("Set when Link reaches a spot.");
  if (by.startsWith("HoldDungeonRoomQueryIsInCurrentRoom"))
    return tr("Set when Link enters the room.");
  if (by.startsWith("ActorLogicEventRequestActor"))
    return tr("Set by an event.");
  if (/Lock|Shutter|Door/.test(by))
    return tr("Set by a door or a lock.");
  if (by.startsWith("Gimmick_FocusOnGimmick"))
    return tr("Set by a switch.");
  if (by.startsWith("ActorLogicIce"))
    return tr("Set when the ice melts.");
  if (by.startsWith("Operate"))
    return tr("Set when its conditions are met.");
  if (by.includes("Delay"))
    return tr("Set after a delay.");
  if (by.includes("HavePlayedEvent"))
    return tr("Set after an event has played.");
  if (by.includes("GameDataGet"))
    return tr("Set when another flag is.");
  return tr("Set by {what}.").replace("{what}", readable(by.replace(/^ActorLogic|^Hold/, "")));
}

/** The flags that say an area was seen (its title card shown): `IsVisitLocation.<area>`. */
const VISITED = "IsVisitLocation.";

/** Flags in sections by their home (the place the game sets them at, else uses them at): the areas seen first, then
 *  `first` (a part's chests), its places in their order, its talks in one (`talksApart`: a section for each, as other
 *  places: the talks' page, whose one section held some 600 rows, past the script's time in one frame), the flags no
 *  file uses, the boss's last. */
export function placeSections(cat: ProgressHostCatalog, flags: readonly number[], strip: string, keyPrefix: string,
  tr: Tr, first: readonly PageSection[] = [], talksApart = false): PageSection[] {
  const by = new Map<number, number[]>();
  const visited: number[] = [];
  const talks: number[] = [];
  const none: number[] = [];
  for (const f of flags) {
    const home = homeOf(cat, f);
    if (nameOf(cat, f).startsWith(VISITED))
      visited.push(f);
    else if (home === undefined || cat.places?.[home] === undefined)
      none.push(f);
    else if (!talksApart && placeAt(cat, home, tr).kind === "talk")
      talks.push(f);
    else
      addTo(by, home, f);
  }
  const places = [...by.keys()].map((p) => [p, placeAt(cat, p, tr)] as const)
    .sort(([, a], [, b]) => a.order - b.order || a.key.localeCompare(b.key));
  const section = ([p, place]: readonly [number, Place]): PageSection => ({ key: `${keyPrefix}:${place.key}`,
    title: placeTitle(place, strip), flags: by.get(p)!, chests: [], strip, named: true });
  const of = (key: string, title: string, list: number[], rows?: PageSection["rows"]): PageSection[] =>
    list.length ? [{ key: `${keyPrefix}:${key}`, title, flags: list, chests: [], strip, rows }] : [];
  return [
    ...of("@visited", "Visited", visited, "visited"),
    ...first,
    ...places.filter(([, p]) => p.kind !== "boss").map(section),
    ...of("@talks", "Talks", talks, "mixed"),
    ...of("@none", "Elsewhere", none),
    ...places.filter(([, p]) => p.kind === "boss").map(section),
  ];
}

/** A part's page, after its story: the areas seen, its chests, then its flags by the place the game sets them at (its
 *  rooms in order, its areas, its cutscenes and events, its talks), the boss's last. */
export function partSections(cat: ProgressHostCatalog, g: number, tr: Tr): PageSection[] {
  const group = cat.groups[g]!;
  const all = [...group.flags, ...group.shown];
  const strip = prefixOf(all.map((f) => nameOf(cat, f)));
  const key = `progress:${group.key}`;
  const chests = [...group.chests, ...group.opens];
  const first = chests.length ? [{ key: `${key}:@chests`, title: "Chests", flags: [], chests, strip }] : [];
  return placeSections(cat, all, strip, key, tr, first);
}

/** An area's name: the game's, in the player's language, by its folder; else its folder in words. */
function areaName(cat: ProgressHostCatalog, folder: string): string {
  return cat.areas.find((a) => a.folder === folder)?.name || readable(folder);
}

/** What a chest's row does besides its flag, for its help: what it gives when ticked ("" nothing, or the pages give
 *  nothing: `gifts` off). */
function givesHelp(gives: true | undefined, tr: Tr, gifts: boolean): string {
  return gives && gifts ? tr("Ticked gives what it holds, unticked takes it back (while the Debug tools are on).") : "";
}

/** Whether a section's rows say what sets each flag and where else it is used (progressHost's `uses`, asked for these
 *  rows alone: the catalog leaves it out): all but the areas seen. */
export const needsUses = (sec: PageSection) => sec.rows !== "visited" && sec.flags.length > 0;

/** A section's rows: its chests (what each gives), then its flags, each its name in words (without the start the
 *  section leaves out); its help what sets it and where else the game uses it (`uses`, one for each of its flags in
 *  their order), and its name in the game. */
export function sectionRows(cat: ProgressHostCatalog, values: ProgressHostValues | null, sec: PageSection, tr: Tr,
  uses: readonly ProgressHostUse[] = [], gifts = true): ChecklistItem[] {
  const place = (p: number) => placeAt(cat, p, tr);
  const rows: ChecklistItem[] = sec.chests.map((c) => {
    const chest = cat.chests[c]!;
    return flagRow(cat, values, chest.flag, chestLabel(cat, c, tr), tr,
      said(chest.matters ? tr("A chest the story needs: opened when the part is done.") : "",
        chestHelp(cat, c, tr, gifts) ?? ""));
  });
  for (const [i, f] of sec.flags.entries()) {
    const name = nameOf(cat, f);
    if (sec.rows === "visited") {
      rows.push(flagRow(cat, values, f, areaName(cat, name.slice(VISITED.length)), tr,
        `${tr("Set when its title card shows.")} ${name}`));
      continue;
    }
    const use = uses[i];
    const also = (use?.also ?? []).map(place).map((p) => p.area && p.kind !== "talk" && p.kind !== "event"
      ? `${readable(p.area)} ${p.title}` : p.title);
    const set = setBy(use?.by, tr);
    const home = homeOf(cat, f);
    const whose = sec.rows === "mixed" && home !== undefined ? `${tr("Talk:")} ${place(home).title}.` : "";
    const help = [prizeHelp(cat, f, tr, gifts), whose, set,
      also.length ? `${tr("Also used in:")} ${also.join(", ")}.` : "", name].filter((x) => x).join(" ");
    rows.push(flagRow(cat, values, f, readable(stripped(name, sec.strip)), tr, help));
  }
  return rows;
}

/** How many of a section's switches and chests are on, of how many (a count is on above 0, a chapter past its first
 *  step): its title's value. */
export function sectionCount(cat: ProgressHostCatalog, values: ProgressHostValues | null, sec: PageSection):
  [number, number] {
  const on = (f: number) => (values?.flags[f] ?? 0) > 0;
  let n = 0;
  for (const c of sec.chests)
    n += on(cat.chests[c]!.flag) ? 1 : 0;
  for (const f of sec.flags)
    n += on(f) ? 1 : 0;
  return [n, sec.chests.length + sec.flags.length];
}

/** A page of the catalog's other flags (no part's): an area's (by its home's area, or the area it says was seen), the
 *  NPCs' talks, the cutscenes every area shares, or the ones no file of the game uses. */
export interface Hub {
  readonly key: string;
  /** Its title: an area's name in the player's language where the game has one, else a text in English. */
  readonly title: string;
  /** The title is an area's name, shown as it is. */
  readonly named: boolean;
  readonly flags: readonly number[];
}

/** The other flags' pages: an area's each (one with fewer than four goes under "Other places"), then the talks, the
 *  shared cutscenes and the flags no file uses. */
export function hubs(cat: ProgressHostCatalog): Hub[] {
  const by = new Map<string, number[]>();
  const add = (k: string, f: number) => addTo(by, k, f);
  for (const f of cat.rest ?? []) {
    const name = nameOf(cat, f);
    if (name.startsWith(VISITED)) {
      add(name.slice(VISITED.length), f);
      continue;
    }
    const home = homeOf(cat, f);
    if (home === undefined) {
      add("@none", f);
      continue;
    }
    const p = placeAt(cat, home);
    add(p.kind === "talk" ? "@talks" : p.area && p.area !== "SY" ? p.area : "@shared", f);
  }
  const special: Record<string, string> = { "@talks": "Talks", "@shared": "Shared cutscenes and system",
    "@none": "Not used by the game's files", "@other": "Other places" };
  const areas: Hub[] = [];
  const other: number[] = [];
  for (const [k, flags] of by) {
    if (k.startsWith("@"))
      continue;
    if (flags.length < 4)
      other.push(...flags);
    else
      areas.push({ key: k, title: areaName(cat, k), named: true, flags });
  }
  areas.sort((a, b) => a.title.localeCompare(b.title));
  const tail = ["@other", "@talks", "@shared", "@none"].flatMap((k) => {
    const flags = k === "@other" ? other : by.get(k) ?? [];
    return flags.length ? [{ key: k, title: special[k]!, named: false, flags }] : [];
  });
  return [...areas, ...tail];
}

/** A hub's page: its flags by their places (an area's rooms and parts, its cutscenes; the talks' page, a section for
 *  each talk), the area's name left out of their rows; the flags no file uses by their names' first part. */
export function hubSections(cat: ProgressHostCatalog, hub: Hub, tr: Tr): PageSection[] {
  const key = `progress:hub:${hub.key}`;
  if (hub.key !== "@none")
    return placeSections(cat, hub.flags, hub.key.startsWith("@") ? "" : hub.key, key, tr, [], hub.key === "@talks");
  const by = new Map<string, number[]>();
  for (const f of hub.flags) {
    const first = partsOf(nameOf(cat, f))[0] ?? "";
    addTo(by, first, f);
  }
  return [...by].sort((a, b) => b[1].length - a[1].length).map(([first, flags]) => ({ key: `${key}:${first}`,
    title: readable(first), flags, chests: [], strip: flags.length > 1 ? first : "", named: true }));
}

/** What the Collectibles page counts and filters by. */
export type CollectibleKind = "skulltula" | "heart" | "chest";
export const COLLECTIBLE_KINDS: readonly CollectibleKind[] = ["skulltula", "heart", "chest"];

/** Whether kind `k` shows: every kind while none is picked, else the ones picked. */
const shows = (picked: ReadonlySet<CollectibleKind>, k: CollectibleKind) => picked.size === 0 || picked.has(k);

/** Whether chest `c` holds a piece of heart: it counts with the pieces of heart as well as with the chests. */
const holdsHeart = (cat: ProgressHostCatalog, c: number) => cat.chests[c]!.item.startsWith("Obj_Heart_Piece");

/** Whether chest `c`'s row shows: chests picked, or pieces of heart and it holds one. */
const chestShows = (cat: ProgressHostCatalog, picked: ReadonlySet<CollectibleKind>, c: number) =>
  shows(picked, "chest") || (picked.has("heart") && holdsHeart(cat, c));

/** How many of each kind there are and how many are done: Gold Skulltulas, pieces of heart (those lying in the world,
 *  the rewards' and the chests'), chests. */
export function totals(cat: ProgressHostCatalog, values: ProgressHostValues | null) {
  const out = { skulltula: [0, 0], heart: [0, 0], chest: [0, 0] };
  const done = (f: number) => (values?.flags[f] ?? 0) === 1;
  for (const a of cat.areas) {
    for (const p of a.placed) {
      out[p.kind][1]!++;
      if (done(p.flag))
        out[p.kind][0]!++;
    }
    for (const c of a.chests) {
      const d = done(cat.chests[c]!.flag) ? 1 : 0;
      out.chest[1]!++;
      out.chest[0]! += d;
      if (holdsHeart(cat, c)) {
        out.heart[1]!++;
        out.heart[0]! += d;
      }
    }
  }
  return out;
}

/** How many of an area's Gold Skulltulas, pieces of heart and chests (of the kinds picked: all while none is) are done,
 *  of how many: its title's value, counted without making its rows (they are made only while it is open). */
export function areaCount(cat: ProgressHostCatalog, values: ProgressHostValues | null, a: ProgressHostArea,
  picked: ReadonlySet<CollectibleKind> = new Set()): [number, number] {
  const done = (f: number) => (values?.flags[f] ?? 0) === 1;
  let n = 0;
  let of = 0;
  for (const p of a.placed)
    if (shows(picked, p.kind)) {
      n += done(p.flag) ? 1 : 0;
      of++;
    }
  for (const c of a.chests)
    if (chestShows(cat, picked, c)) {
      n += done(cat.chests[c]!.flag) ? 1 : 0;
      of++;
    }
  return [n, of];
}

/** What ticking a placed collectible's row does besides its flag. */
const GIVES = "Ticked gives it, unticked takes it back (while the Debug tools are on).";

/** A placed collectible's row's help: what ticking it gives (while the pages give anything), and where it is. */
const placedHelp = (cat: ProgressHostCatalog, f: number, tr: Tr, gifts: boolean) =>
  said(gifts ? tr(GIVES) : "", whereHelp(placedOf(cat, f), tr));

/** The labels of area `a`'s placed collectibles, in order: "Gold Skulltula 2", its game name when it has one, its map
 *  when the area has several. */
function placedLabels(cat: ProgressHostCatalog, a: ProgressHostArea, tr: Tr): string[] {
  const maps = new Set(a.placed.map((p) => p.map)).size > 1;
  const n = { skulltula: 0, heart: 0 };
  return a.placed.map((p) => {
    const what = p.kind === "skulltula" ? tr("Gold Skulltula") : tr("Piece of heart");
    const name = nameOf(cat, p.flag);
    return `${what} ${++n[p.kind]}${name ? `: ${readable(name)}` : maps ? ` (${p.map})` : ""}`;
  });
}

/** An area's rows (of the kinds picked: all while none is): its Gold Skulltulas, its pieces of heart (each numbered; a
 *  reward's named by its switch, one lying there by its map where the area has several), its chests (one holding a
 *  piece of heart also with the pieces of heart); and how many of them are done, for its title's value. */
export function areaRows(cat: ProgressHostCatalog, values: ProgressHostValues | null, a: ProgressHostArea, tr: Tr,
  picked: ReadonlySet<CollectibleKind> = new Set(), gifts = true): { items: ChecklistItem[]; done: number } {
  const items: ChecklistItem[] = [];
  const labels = placedLabels(cat, a, tr);
  a.placed.forEach((p, i) => {
    if (shows(picked, p.kind))
      items.push(flagRow(cat, values, p.flag, labels[i]!, tr, placedHelp(cat, p.flag, tr, gifts)));
  });
  for (const c of a.chests)
    if (chestShows(cat, picked, c))
      items.push(flagRow(cat, values, cat.chests[c]!.flag, chestLabel(cat, c, tr), tr, chestHelp(cat, c, tr, gifts)));
  const done = items.filter((i) => i.kind === "check" && i.value).length;
  return { items, done };
}

/** What Progress's search finds: a part of the story or a side quest (`group`), a chest (`chest`), or a flag (`flag`);
 *  its label, where it is (the part, the area or the page that lists it) and the text a query is matched in. */
export interface Findable {
  readonly group?: number;
  readonly chest?: number;
  readonly flag?: number;
  /** A placed collectible's kind (Collectibles' search): its row says what ticking it gives. */
  readonly kind?: CollectibleKind;
  readonly label: string;
  readonly where: string;
  /** Its label and game name as the search compares them; `hay` adds its place. */
  readonly own: string;
  readonly hay: string;
}

/** A text as the search compares it: lower case, its words apart (`_`, `.`, `·` and the like as spaces). */
export const searchText = (s: string) => s.toLowerCase().replace(/[\s_.·:,()\-/]+/g, " ").trim();

function findable(x: Omit<Findable, "own" | "hay">, name = ""): Findable {
  const own = searchText(`${x.label} ${name}`);
  return { ...x, own, hay: `${own} ${searchText(x.where)}` };
}

/** Progress's search index, made `step(n)` things at a time (a slice a frame: the whole of it at once, some 3,500
 *  labels, would cost the script more than a frame may): its parts, then its chests, then its other named flags. `hubs`:
 *  the other flags' pages, so a flag no part lists says which page has it ([] while they are not made). */
export function searchIndexer(cat: ProgressHostCatalog, hubs: readonly Hub[], tr: Tr) {
  const out: Findable[] = [];
  const ownerOf = new Map<number, number>();
  const chestOf = new Map<number, number>();
  cat.groups.forEach((g, i) => {
    for (const f of [...g.flags, ...g.shown, ...g.steps.map((s) => cat.chapters[s.chapter]!.flag)])
      if (!ownerOf.has(f))
        ownerOf.set(f, i);
    for (const c of [...g.chests, ...g.opens])
      if (!chestOf.has(c))
        chestOf.set(c, i);
  });
  const hubOf = new Map<number, string>();
  const hubIndex = new Map<number, Hub>();
  for (const h of hubs)
    for (const f of h.flags) {
      hubOf.set(f, h.named ? h.title : tr(h.title));
      hubIndex.set(f, h);
    }
  // (the title of the section a flag's row is under on its page, a room's or a talk's: made a page at a time, as the
  // search first comes to one of its flags)
  const sectionOf = new Map<number, string>();
  const pagesDone = new Set<number | Hub>();
  const section = (f: number, owner: number | undefined): string => {
    const page = owner ?? hubIndex.get(f);
    if (page !== undefined && !pagesDone.has(page)) {
      pagesDone.add(page);
      const secs = typeof page === "number" ? partSections(cat, page, tr) : hubSections(cat, page, tr);
      for (const sec of secs)
        for (const g of sec.flags)
          if (!sectionOf.has(g))
            sectionOf.set(g, sec.named ? sec.title : tr(sec.title));
    }
    return sectionOf.get(f) ?? "";
  };
  const chestFlags = new Set(cat.chests.map((c) => c.flag));
  const placed = new Set(cat.areas.flatMap((a) => a.placed.map((p) => p.flag)));
  const groupsEnd = cat.groups.length;
  const chestsEnd = groupsEnd + cat.chests.length;
  const end = chestsEnd + cat.flags.name.length;
  let at = 0;
  const add = (x: Omit<Findable, "own" | "hay">, name = "") => out.push(findable(x, name));
  return {
    out,
    /** `n` more made: whether the index is whole. */
    step(n: number): boolean {
      for (const stop = Math.min(end, at + n); at < stop; at++) {
        if (at < groupsEnd) {
          const g = cat.groups[at]!;
          add({ group: at, label: groupTitle(g, tr), where: g.side ? tr("Side quests") : tr("Story") }, g.key);
        } else if (at < chestsEnd) {
          const c = at - groupsEnd;
          const owner = chestOf.get(c);
          add({ chest: c, label: chestLabel(cat, c, tr),
            where: owner !== undefined ? groupTitle(cat.groups[owner]!, tr) : areaName(cat, cat.chests[c]!.area) },
          cat.chests[c]!.item);
        } else {
          const f = at - chestsEnd;
          const name = nameOf(cat, f);
          if (!name || chestFlags.has(f) || name.startsWith("IsTreasureBoxOpen."))
            continue;
          const chapter = chapterOf(cat, f);
          const owner = ownerOf.get(f);
          const where = owner !== undefined ? groupTitle(cat.groups[owner]!, tr)
            : hubOf.get(f) ?? (placed.has(f) ? tr("Collectibles") : tr("Everything else"));
          // (found by its game name, its prize's items and its section's title too, as its row shows them)
          add({ flag: f, where, label: (chapter !== undefined && cat.chapters[chapter]!.title) || readable(name) },
            [name, prizeNames(cat, f), section(f, owner)].filter((x) => x).join(" "));
        }
      }
      return at >= end;
    },
  };
}

/** The most rows a search shows. */
export const SEARCH_MOST = 60;

/** What `query` finds in `index` (every word of it, in a thing's label, game name or place), those whose label has
 *  them all first; at most `most`. An empty query finds nothing. */
export function search(index: readonly Findable[], query: string, most = SEARCH_MOST): { found: Findable[]; more: number } {
  const words = searchText(query).split(" ").filter((w) => w.length > 0);
  if (!words.length)
    return { found: [], more: 0 };
  const best: Findable[] = [];
  const rest: Findable[] = [];
  for (const x of index) {
    if (!words.every((w) => x.hay.includes(w)))
      continue;
    const label = searchText(x.label);
    (words.every((w) => label.includes(w)) ? best : rest).push(x);
  }
  const all = best.concat(rest);
  return { found: all.slice(0, most), more: Math.max(all.length - most, 0) };
}

/** A search's rows: the parts and side quests it found (links, apart), then its chests and flags under where each is,
 *  in the order first found; each row as its page has it, ticked or not. */
export function foundRows(cat: ProgressHostCatalog, values: ProgressHostValues | null, found: readonly Findable[],
  tr: Tr, gifts = true): { groups: number[]; sections: { title: string; items: ChecklistItem[] }[] } {
  const groups: number[] = [];
  const by = new Map<string, ChecklistItem[]>();
  for (const x of found) {
    if (x.group !== undefined) {
      groups.push(x.group);
      continue;
    }
    let items = by.get(x.where);
    if (!items)
      by.set(x.where, items = []);
    if (x.chest !== undefined) {
      const chest = cat.chests[x.chest]!;
      items.push(flagRow(cat, values, chest.flag, x.label, tr, chestHelp(cat, x.chest, tr, gifts)));
    } else if (x.flag !== undefined) {
      items.push(flagRow(cat, values, x.flag, x.label, tr, x.kind ? placedHelp(cat, x.flag, tr, gifts)
        : said(prizeHelp(cat, x.flag, tr, gifts), nameOf(cat, x.flag))));
    }
  }
  return { groups, sections: [...by].map(([title, items]) => ({ title, items })) };
}

/** A page's own search: each flag and chest on it, by its flag, to the title of its section there (`story`: a part's
 *  chapters, under "Story"). */
export function pageScope(cat: ProgressHostCatalog, secs: readonly PageSection[], tr: Tr,
  story: readonly number[] = []): Map<number, string> {
  const by = new Map<number, string>();
  for (const f of story)
    by.set(f, tr("Story"));
  for (const s of secs) {
    const title = s.named ? s.title : tr(s.title);
    for (const f of s.flags)
      if (!by.has(f))
        by.set(f, title);
    for (const c of s.chests) {
      const f = cat.chests[c]!.flag;
      if (!by.has(f))
        by.set(f, title);
    }
  }
  return by;
}

/** What of `index` is on a page (`scope`, `pageScope`'s), each under its section there: its rows, no parts. */
export function scoped(cat: ProgressHostCatalog, index: readonly Findable[], scope: ReadonlyMap<number, string>):
  Findable[] {
  const out: Findable[] = [];
  for (const x of index) {
    const f = x.chest !== undefined ? cat.chests[x.chest]!.flag : x.flag;
    const where = f === undefined ? undefined : scope.get(f);
    if (where !== undefined)
      out.push({ ...x, where, hay: `${x.own} ${searchText(where)}` });
  }
  return out;
}

/** Collectibles' search index: each area's Gold Skulltulas, pieces of heart and chests, as its rows name them, under
 *  the area (an unnamed placement too, which Progress's index leaves out). */
export function collectiblesIndex(cat: ProgressHostCatalog, tr: Tr): Findable[] {
  const out: Findable[] = [];
  for (const a of cat.areas) {
    const labels = placedLabels(cat, a, tr);
    a.placed.forEach((p, i) =>
      out.push(findable({ flag: p.flag, kind: p.kind, label: labels[i]!, where: a.name }, nameOf(cat, p.flag))));
    for (const c of a.chests)
      out.push(findable({ chest: c, label: chestLabel(cat, c, tr), where: a.name }, cat.chests[c]!.item));
  }
  return out;
}

/** Whether a thing of Collectibles' index shows with the kinds `picked` (as its row in its area would). */
export const collectibleShows = (cat: ProgressHostCatalog, picked: ReadonlySet<CollectibleKind>, x: Findable) =>
  x.chest !== undefined ? chestShows(cat, picked, x.chest) : shows(picked, x.kind ?? "chest");

/** Told each slot page the menu shows (null none), says to `watch` when one of `slots` comes on screen and when none of
 *  them is any more: once each, so each true has its false. */
export function watcher(slots: readonly string[], watch: (on: boolean) => void): (slot: string | null) => void {
  let on = false;
  return (slot) => {
    const now = slot !== null && slots.includes(slot);
    if (now !== on)
      watch(on = now);
  };
}
