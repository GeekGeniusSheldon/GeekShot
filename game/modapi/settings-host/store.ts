// longshot/settings-host/store: the settings the game declares and their rows, kept for the mod that shows them, and
// hooks that draw from them (docs/modding/ui.md, "Settings store"). TypeScript Longshot ships, compiled by the game at
// its first import as longshot/ui/kit is; one store per mod (each mod compiles its own copy).
//
// The game pushes what changed, so nothing here polls: `rowsChanged` gives each row a mod read (`rows`) again when it
// changes, worded as `rows` would give it, and `changed` gives the declarations' generation, whether the menu is open
// and the status. A new generation forgets the declarations and the rows (the game forgets what the mod watched): what
// is shown is read again: a page's rows in one `rows` call as its declarations are read, a row shown off any page
// by itself.

import * as host from "longshot/settings-host";
import type { SettingsHostDecl, SettingsHostRow, SettingsHostStatus } from "longshot/settings-host";
import { frame } from "longshot/game";
import { share, useMemo, useRef, useSyncExternalStore } from "longshot/ui";

type Row = SettingsHostRow | null;
type Listener = () => void;
/** A page's declarations as the mod lays them out (its tabs, headings), from the game's for that page. */
export type Lay = (decls: SettingsHostDecl[], page: string) => SettingsHostDecl[];
/** The keys of a laid-out page whose rows the game answers (read with the page, in one `rows` call). */
export type KeysOf = (laid: readonly SettingsHostDecl[], page: string) => string[];

/** The menu's state as the store last heard it. */
export interface MenuState {
  readonly generation: number;
  readonly menuOpen: boolean;
}

// ---- the store ----

const rows = new Map<string, Row>();
/** The keys read or pushed in this generation: the others' rows are kept (drawn until read again) but read anew. */
const fresh = new Set<string>();
const rowListeners = new Map<string, Set<Listener>>();
/** Told when the generation, the menu's state, the status or a page's declarations change. */
const everyone = new Set<Listener>();
let menu: MenuState | null = null;
let status: SettingsHostStatus | null = null;

/** A page's declarations, for one generation: read (`laid` set), then its rows read (`ready`), a frame each; `before`
 *  those of the generation before (what did not change keeps its objects, so its lines are not drawn again). */
interface Page {
  readonly page: string;
  readonly lay: Lay | null;
  readonly keysOf: KeysOf;
  before: SettingsHostDecl[] | null;
  laid: SettingsHostDecl[] | null;
  ready: boolean;
}
/** By page, then by layout function (null: the game's declarations as they are). */
const pages = new Map<string, Map<Lay | null, Page>>();
/** The pages wanted and not ready yet, the one shown first: one step a frame (the first's declarations, then its
 *  rows), so no frame holds both reads and a drawing. */
const loading: Page[] = [];
/** The pages `warm` asked to have laid out before they are wanted: one a frame while the menu is closed and nothing is
 *  loading (their declarations only: a page's rows are read as it is shown), again after a new generation. */
const warming: Page[] = [];
let ticking: { off(): void } | null = null;

const tellAll = () => everyone.forEach((fn) => fn());

/** Call each listener in `listeners` not already called in this notification batch (`seen`). */
function notify(listeners: Iterable<Listener>, seen: Set<Listener>) {
  for (const fn of listeners) {
    if (!seen.has(fn)) {
      seen.add(fn);
      fn();
    }
  }
}

function menuNow(): MenuState {
  if (!menu) {
    const s = host.state();
    menu = { generation: s.generation, menuOpen: s.menuOpen };
  }
  return menu;
}

/** The key whose read last told the game the page shown (`rows` tells it by its first key); null: none since the menu
 *  opened, the generation moved on or `showing([])` said no page is shown. */
let told: string | null = null;
/** The first key of the page shown, as `showing` last said (null: none). */
let shown: string | null = null;

host.changed.on((e) => {
  const was = menuNow();
  const moved = e.generation !== was.generation;
  if (moved || !e.menuOpen)
    told = null;
  if (!e.menuOpen)
    shown = null;
  if (moved) {
    fresh.clear();
    for (const byLay of pages.values())
      for (const p of byLay.values())
        Object.assign(p, { before: p.laid ?? p.before, laid: null, ready: false });
    loading.length = 0;
  }
  if (e.generation !== was.generation || e.menuOpen !== was.menuOpen)
    menu = { generation: e.generation, menuOpen: e.menuOpen };
  status = e.status;
  if (moved) {
    const seen = new Set<Listener>();
    notify(everyone, seen);   // (first: the page shown wants its declarations again, so its lines wait for them, not read one by one)
    rowListeners.forEach((set) => notify(set, seen));
  } else {
    tellAll();
  }
  tick();
});

host.rowsChanged.on((e) => {
  const entries = Object.entries(e.rows);
  for (const [key, row] of entries) {
    rows.set(key, row);
    fresh.add(key);
  }
  const seen = new Set<Listener>();
  for (const [key] of entries) {
    const set = rowListeners.get(key);
    if (set)
      notify(set, seen);
  }
});

/** The default keys of a page's rows: its declarations on that page that are rows. */
const rowKeys: KeysOf = (laid, page) => laid.filter((d) => d.page === page && d.kind !== "tab" && d.kind !== "page"
  && d.kind !== "heading" && d.kind !== "question").map((d) => d.key);

/** A page's declarations read and laid out (its rows not read). */
function layOut(p: Page) {
  const got = host.decls([], [p.page]).decls;
  const laid = p.lay ? p.lay(got, p.page) : got;
  p.laid = p.before ? share<SettingsHostDecl[] | null>(p.before, laid) : laid;
}

/** The page to warm now: none while the menu is open or a page wanted loads. */
function cold(): Page | undefined {
  return loading.length || menuNow().menuOpen ? undefined : warming.find((p) => !p.laid);
}

/** The frame's step on while there is a page to load or to warm. */
function tick() {
  if (loading.length || cold())
    ticking ??= frame.on(step);
}

function step() {
  const p = loading[0];
  if (!p) {
    const w = cold();
    if (w)
      layOut(w);
  } else {
    if (!p.laid) {
      layOut(p);
    } else {
      // (a page made ready while another is shown: the shown one's first row ahead, the page the renderer is told)
      const keys = p.keysOf(p.laid, p.page);
      read(p === wanted || shown === null || keys[0] === shown ? keys : [shown, ...keys]);
      p.ready = true;
      loading.shift();
      const seen = new Set<Listener>();
      notify(everyone, seen);
      for (const k of keys) {
        const set = rowListeners.get(k);
        if (set)
          notify(set, seen);
      }
      if (!loading.length) {
        // (a row a line shows off the pages read: read now; already-fresh rows on other tabs did not change)
        rowListeners.forEach((set, k) => {
          if (!fresh.has(k))
            notify(set, seen);
        });
      }
    }
  }
  if (!loading.length && !cold() && ticking) {
    ticking.off();
    ticking = null;
  }
}

/** The rows of `keys` read in one call, kept. */
function read(keys: readonly string[]) {
  if (!keys.length)
    return;
  const got = host.rows(keys);
  told = keys[0] ?? told;
  keys.forEach((k, i) => {
    rows.set(k, share<Row | undefined>(rows.get(k), got[i] ?? null) ?? null);
    fresh.add(k);
  });
}

/** A row as kept, read now when it is not, or not since the generation moved on (one `rows` call for it). */
export function row(key: string): Row {
  // (with the shown page's first row ahead of it: `rows` tells the renderer the page of its first key, which must stay
  //  the page shown, not the page of a row drawn elsewhere)
  if (!fresh.has(key))
    read(shown !== null && shown !== key ? [shown, key] : [key]);
  return rows.get(key) ?? null;
}

/** A row for a line: as kept while a page's declarations and rows are being read (its line drawn as before until its
 *  page's one read), and while the menu is closed (nothing is read then), else `row`. */
function lineRow(key: string): Row {
  return !fresh.has(key) && (loading.length > 0 || !menuNow().menuOpen) ? keptRow(key) : row(key);
}

/** The page shown is the one whose rows `keys` are: the game is told by a read of its first row (`rows` tells the
 *  renderer the page, which runs the microphone test while it is Audio), unless the last read told it already. No
 *  keys: no settings page is shown (the Mods tab), told by a read of no row. */
export function showing(keys: readonly string[]) {
  const first = keys[0];
  shown = first ?? null;
  if (first === undefined) {
    host.rows([]);   // (the game says it once: a page told before is no longer shown)
    told = null;
  } else if (first !== told) {
    read([first]);
  }
}

/** The page shown while it is read: `decls`' last asked with `shown`. */
let wanted: Page | null = null;

/** A page's declarations laid out by `lay`, when they are read for this generation; undefined until then (read over the
 *  next two frames, after the pages asked for before it, or first of all when `first`: the page shown; then everyone
 *  told). */
export function decls(page: string, lay?: Lay, keysOf?: KeysOf, first = true): SettingsHostDecl[] | undefined {
  const p = pageOf(page, lay, keysOf);
  if (first)
    wanted = p;
  if (!p.ready) {
    const at = loading.indexOf(p);
    if (at > 0 && first)
      loading.splice(at, 1);
    if (first && at !== 0)
      loading.unshift(p);
    else if (at < 0)
      loading.push(p);
    ticking ??= frame.on(step);
  }
  return p.ready ? p.laid ?? undefined : undefined;
}

/** A page's entry, made the first time it is asked for. */
function pageOf(page: string, lay?: Lay, keysOf?: KeysOf): Page {
  let byLay = pages.get(page);
  if (!byLay)
    pages.set(page, byLay = new Map());
  let p = byLay.get(lay ?? null);
  if (!p) {
    p = { page, lay: lay ?? null, keysOf: keysOf ?? rowKeys, before: null, laid: null, ready: false };
    byLay.set(lay ?? null, p);
  }
  return p;
}

/** Pages to have laid out by `lay` before they are wanted (the menu's tabs, at its start): one a frame while the menu
 *  is closed, again after each new generation, so a page opened shows at once, its rows read the frame after, not two
 *  frames of reads after the menu is drawn. The same `lay` and `keysOf` as `decls` and `useDecls` are given. */
export function warm(list: readonly string[], lay?: Lay, keysOf?: KeysOf) {
  for (const page of list) {
    const p = pageOf(page, lay, keysOf);
    if (!warming.includes(p))
      warming.push(p);
  }
  tick();
}

/** The status the game last gave (read once at the first use, then pushed with `changed`). */
export function currentStatus(): SettingsHostStatus {
  return status ??= host.status();
}

function subscribeAll(fn: Listener) {
  everyone.add(fn);
  return () => { everyone.delete(fn); };
}

/** A key's subscribe function, one a key (useSyncExternalStore subscribes once). */
const subscribers = new Map<string, (fn: Listener) => () => void>();
function subscribeRow(key: string) {
  let s = subscribers.get(key);
  if (!s) {
    s = (fn: Listener) => {
      let set = rowListeners.get(key);
      if (!set)
        rowListeners.set(key, set = new Set());
      set.add(fn);
      return () => { set.delete(fn); };
    };
    subscribers.set(key, s);
  }
  return s;
}

// ---- the hooks ----

/** A row, drawn again only when that row changes. */
export function useRow(key: string): Row {
  return useSyncExternalStore(subscribeRow(key), () => lineRow(key));
}

/** A page's declarations laid out by `lay` (with `keysOf` the keys of its rows, read with it in one call): read once a
 *  generation a page, a frame for the declarations and the next for the rows; undefined until then. `page` null: none
 *  wanted (nothing read). `first` false: a page made ready while another is shown, read after those asked for before.
 *  Keep `lay` and `keysOf` the same functions from render to render. */
export function useDecls(page: string | null, lay?: Lay, keysOf?: KeysOf, first = true): SettingsHostDecl[] | undefined {
  return useSyncExternalStore(subscribeAll, () => (page === null ? undefined : decls(page, lay, keysOf, first)));
}

/** The menu's generation and whether it is open, drawn again when either changes. */
export function useMenu(): MenuState {
  return useSyncExternalStore(subscribeAll, menuNow);
}

/** The game's status (its question, the preview's seconds, the restart list, the microphone, the upscaler). */
export function useStatus(): SettingsHostStatus {
  return useSyncExternalStore(subscribeAll, currentStatus);
}

/** What `select` takes of the status, drawn again only when that changes (a number, a text, true or false). */
export function useStatusOf<T>(select: (status: SettingsHostStatus) => T): T {
  return useSyncExternalStore(subscribeAll, () => select(currentStatus()));
}

function shallowEqual(a: unknown, b: unknown): boolean {
  if (Object.is(a, b))
    return true;
  if (typeof a !== "object" || typeof b !== "object" || a === null || b === null)
    return false;
  const ka = Object.keys(a), kb = Object.keys(b);
  return ka.length === kb.length
    && ka.every((k) => Object.is((a as Record<string, unknown>)[k], (b as Record<string, unknown>)[k]));
}

/** A row as kept, even from a generation before (read now only when never read). */
export function keptRow(key: string): Row {
  return rows.has(key) ? rows.get(key) ?? null : row(key);
}

/** select(the rows of `keys`, as kept: a new generation's page keeps drawing the rows before until it is read again),
 *  drawn again only when its result changes (shallowly: an array or object of the same parts is the same). */
export function useRows<T>(keys: readonly string[], select: (rows: readonly Row[]) => T): T {
  const last = useRef<{ has: boolean; v: T }>({ has: false, v: undefined as T });
  const sel = useRef(select);
  sel.current = select;
  const subscribe = useMemo(() => (fn: Listener) => {
    const offs = keys.map((k) => subscribeRow(k)(fn));
    offs.push(subscribeAll(fn));
    return () => offs.forEach((off) => off());
  }, [keys]);
  const get = useMemo(() => () => {
    const v = sel.current(keys.map(keptRow));
    if (last.current.has && shallowEqual(last.current.v, v))
      return last.current.v;
    last.current = { has: true, v };
    return v;
  }, [keys]);
  return useSyncExternalStore(subscribe, get);
}
