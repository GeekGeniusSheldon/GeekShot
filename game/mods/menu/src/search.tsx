// The menu's search, the first thing in each page (its scroll: it scrolls away with the rows): the settings whose name
// (or key, options, help or hints) the query finds, on any tab or page, in the menu's language, and what the Mods tab holds (mods.ts:
// mods, their settings, cheats, keybinds, commands), each a link to where it is. The tabs' and pages' declarations are
// the store's (those already read as they are), the Mods tab's data longshot/mods-host's, the matching the kit's
// searchItems, the index view.ts's searchPart, modsPart and searchIndex. So that no frame costs the script much, the
// work is a step a frame: a letter draws the field, the matching and the drawing of the results each come after; the
// Mods tab is read, then made searchable a few entries at a time, then one page at a time is asked of the store and
// made searchable, in the frames where nothing was typed, the results listed from what is made so far. What is typed
// is a store of its own here, not the menu's state.

import { memo, styles, useEvent, useFrame, useMemo, useRef, useState, useSyncExternalStore } from "longshot/ui";
import { Link, Note, SearchField, SubPage, searchItems, searchRanks } from "longshot/ui/kit";
import { keptRow, useDecls } from "longshot/settings-host/store";
import type { SettingsHostDecl } from "longshot/settings-host";
import { t } from "longshot/i18n";
import * as mods from "longshot/mods-host";
import type { ModsHostTab } from "longshot/mods-host";
import { modEntries, settingEntries } from "./mods.ts";
import type { ModsEntry } from "./mods.ts";
import { SEARCHED, fitHelp, fitKey, fitLabel, modsPart, pageKeys, searchIndex, searchPart } from "./view.ts";
import type { Found, Place, SearchPart } from "./view.ts";
import { lay, modRuns, modsNow } from "./shared.ts";
import { POWER_KEYS } from "./rows.tsx";
import type { Go } from "./shared.ts";

/** The most results listed: more, and the query is narrowed. */
const MOST = 20;

/** The frames the query must have stayed the same before the next page is made searchable. */
const STILL = 3;

/** The most of the Mods tab's entries made searchable in one frame. */
const CHUNK = 40;

/** What is typed into the search ("": no search), and whether Enter was pressed on it. */
interface Typed {
  readonly query: string;
  readonly submitted: boolean;
}

const NOTHING: Typed = { query: "", submitted: false };
let typed = NOTHING;
const heard = new Set<() => void>();
function subscribe(fn: () => void) {
  heard.add(fn);
  return () => { heard.delete(fn); };
}

export function setSearch(query: string, submitted = false) {
  if (query === typed.query && submitted === typed.submitted)
    return;
  typed = { query, submitted };
  heard.forEach((fn) => fn());
}

/** What is typed now. */
export const searchQuery = () => typed.query;

/** Whether results show in the rows' place; drawn again only as that changes. */
export const useSearching = () => useSyncExternalStore(subscribe, () => typed.query.trim() !== "");

/** The keyboard's rows for a menu language whose letters are Cyrillic, then the Latin ones; undefined: the Latin
 *  ones alone (the kit's). */
export function keyboardLayouts(sample: string): readonly (readonly string[])[] | undefined {
  return /[Ѐ-ӿ]/.test(sample)
    ? [["1234567890", "йцукенгшщзхъ", "фывапролджэ", "ячсмитьбю"], ["1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"]]
    : undefined;
}

/** A result's link: drawn again only when it is another's or moved, so a letter typed draws only what it changed. */
const Result = memo(function Result({ r, path, first, placeOf, go }: { r: Found; path: string; first: boolean;
  placeOf: (f: Found) => Place; go: Go }) {
  return (
    <Link label={fitLabel(r.label)} value={path} help={fitHelp(r.tip, []) || undefined}
      focusKey={fitKey(`@result:${r.id}`)}
      autoFocus={first || undefined}
      onPress={() => {
        const at = placeOf(r);
        go({ kind: "goto", tab: at.tab, page: at.page, target: r.focus, mods: at.to });
      }} />
  );
});

/** A page's part of the index, of those declarations and of the mods that ran then (`modsNow`: a link to a page a mod
 *  draws is in it only while that mod runs). */
interface Made {
  readonly of: SettingsHostDecl[];
  readonly up: string;
  readonly part: SearchPart;
}

/** What the results draw: the first MOST found and where each is, how many more, whether everything is searched. */
interface Shown {
  readonly rows: readonly { readonly r: Found; readonly path: string }[];
  readonly more: number;
  readonly done: boolean;
  readonly placeOf: ((f: Found) => Place) | null;
}

const NONE_SHOWN: Shown = { rows: [], more: 0, done: false, placeOf: null };

const sameShown = (a: Shown, b: Shown) => a.more === b.more && a.done === b.done && a.rows.length === b.rows.length
  && a.rows.every((x, i) => x.r === b.rows[i]!.r && x.path === b.rows[i]!.path);

/** Searches the Mods tab and SEARCHED's pages for what is typed and hands onShow what to draw, a step a frame: a new
 *  index of what is made, the query matched against it, the results drawn; then, once the query stayed the same for
 *  STILL, the next part: the Mods tab read (and again once it changes), CHUNK of its entries made, or the next page
 *  asked of the store and its part read off its declarations; a part's texts folded and matched (a new index only for
 *  one the query finds something in, and at the last). A component of its own, drawing nothing: a letter typed does not
 *  run it. */
function FinderOf({ onShow }: { onShow: (shown: Shown) => void }) {
  const [asked, setAsked] = useState(1);
  // (SEARCHED never changes: a hook for each, in the same order every time; null: not asked for yet)
  const read: (SettingsHostDecl[] | undefined)[] =
    SEARCHED.map((page, i) => useDecls(i < asked ? page : null, lay, pageKeys, false));
  const state = useRef({ made: [] as Made[], next: null as Made | null, query: "", still: 0,
    /** The Mods tab's parts in the index; those being made from a later read; its entries not made yet; whether it is
     *  to be read (again); whether it has been made whole. */
    mods: [] as SearchPart[], fresh: [] as SearchPart[], rest: null as Iterator<ModsEntry, void> | null,
    unread: true, modsMade: false,
    /** Whether parts made found nothing, so the index lacks them; whether a new index is due, and the query to be
     *  matched again; whether the index has everything. */
    behind: false, due: false, match: false, whole: false, index: searchIndex([], t),
    /** The tab last read (the mods' names for the settings the game finds), the settings declared on SEARCHED's
     *  pages (their rows are found there), and whether every page is in the index. */
    tab: null as ModsHostTab | null, skip: [] as string[], pages: false,
    /** What to draw at the next frame, and what was last drawn. */
    out: null as Shown | null, drawn: NONE_SHOWN });
  const changed = () => { state.current.unread = true; };
  useEvent(mods.stateChanged, changed);
  useEvent(mods.profileChanged, changed);
  useFrame(() => {
    const at = state.current;
    if (at.query !== typed.query) {
      // (this frame draws the letter in the field: matched from the next)
      at.query = typed.query;
      at.still = 0;
      at.match = true;
      at.due ||= at.behind;   // (parts made that found nothing before: the new query may)
      return;
    }
    at.still++;
    // (a page read again, at a new generation, or a mod some links show with started or stopped: made again from there)
    const up = modsNow();
    const stale = at.made.findIndex((m, i) => m.up !== up || (read[i] !== undefined && read[i] !== m.of));
    if (at.next && at.next.up !== up)
      at.next = null;
    if (stale >= 0) {
      at.made.length = stale;
      at.next = null;
      at.due = true;
    }
    if (at.out) {
      onShow(at.drawn = at.out);
      at.out = null;
    } else if (at.due) {
      at.due = false;
      at.match = true;
      at.behind = false;
      const pages = at.made.length === SEARCHED.length;
      at.whole = pages && at.modsMade;
      // (the settings first: results as good keep this order)
      at.index = searchIndex([...at.made.map((m) => m.part), ...at.mods], (english) => t(english), pages);
      at.skip = at.made.flatMap((m) => m.part.declared ?? []);
      at.pages = pages;
    } else if (at.match) {
      at.match = false;
      const { items, placeOf } = at.index;
      // (the mods' settings searched by the game, the first MOST of them: a row of the menu's is found there)
      // (the rows of the menu's and, until every page is searched, Longshot's own mods' are left out by the game, before
      //  it takes the first MOST: `more` counts only the others)
      const settings = at.query.trim() === "" || !at.tab ? { entries: [], more: 0 }
        : settingEntries(at.tab, at.query, MOST, at.skip, at.pages, t);
      const shown = modsPart(settings.entries).entries;
      // (a keybind setting the game found, its help with it, in the place of modEntries' entry for it)
      const again = new Set(shown.map((e) => e.id));
      const ranks = searchRanks(at.query, items.filter((e) => !again.has(e.id)));
      // (the game ranked each by its whole texts; a keybind is drawn under its mod's name, which only the menu sees)
      for (const e of shown) {
        const drawn = e.id.startsWith("@mods:keybind:") ? searchRanks(at.query, [e]).findIndex((l) => l.length) : -1;
        ranks[drawn < 0 ? e.mods!.rank! : drawn]!.push(e);
      }
      const found = ranks.flat();
      const out = { rows: found.slice(0, MOST).map((r) => ({ r, path: placeOf(r).path })),
        more: Math.max(found.length - MOST, 0) + settings.more, done: at.whole, placeOf };
      at.out = sameShown(out, at.drawn) ? null : out;
    } else if (at.still < STILL) {
      return;
    } else if (at.next) {
      // (matched here: the texts folded and kept with them, not all at once as they are searched)
      const found = searchItems(at.query, at.next.part.entries).length > 0;
      at.made.push(at.next);
      at.next = null;
      at.due = found || at.made.length === SEARCHED.length;
      at.behind ||= !at.due;
    } else if (at.rest) {
      const chunk: ModsEntry[] = [];
      let last = false;
      while (!last && chunk.length < CHUNK) {
        const e = at.rest.next();
        if (e.done)
          last = true;
        else
          chunk.push(e.value);
      }
      const part = modsPart(chunk);
      const found = searchItems(at.query, part.entries).length > 0;
      at.fresh.push(part);
      if (last) {
        // (a later read's parts take the earlier one's place whole)
        at.mods = at.fresh;
        at.rest = null;
        at.modsMade = true;
      }
      at.due = last || (found && at.mods === at.fresh);
      at.behind ||= !at.due && at.mods === at.fresh;
    } else if (at.unread && (!at.modsMade || at.made.length === SEARCHED.length)) {
      // (the tab asked of the game in a frame of its own; the first read's parts are listed as they are made. A later
      //  read waits for the pages, which a tab changing over and over would else keep from being searched)
      at.unread = false;
      at.fresh = [];
      if (!at.modsMade)
        at.mods = at.fresh;
      at.tab = mods.tab();
      at.rest = modEntries(at.tab, t);
    } else {
      const i = at.made.length;
      const decls = read[i];
      if (decls)
        at.next = { of: decls, up, part: searchPart(SEARCHED[i]!, decls, keptRow, POWER_KEYS, modRuns) };
      else if (i < SEARCHED.length && asked <= i)
        setAsked(i + 1);
    }
  });
  return null;
}
const Finder = memo(FinderOf);

// (more room under it than over it: it stands by the top, apart from the rows)
const own = styles({ field: { size: { width: "100%" }, margin: { bottom: "$space.5" } } });

/** The search field at the top of a page and, while something is typed, its results under it in the same scroll: the
 *  field stays the same control as they come, so it keeps the focus. `on`: it is the page shown (the pages kept drawn
 *  keep theirs, empty, under a key a test and the menu's focus tell apart). */
function TabSearchOf({ on, go }: { on: boolean; go: Go }) {
  const { query, submitted } = useSyncExternalStore(subscribe, () => (on ? typed : NOTHING));
  const name = t("Search settings and mods");
  return (
    <>
      <SearchField style={own.field} focusKey={on ? "@search" : "@search.off"} value={query} label={name}
        placeholder={name}
        help={t("Finds a setting or a mod, its settings, cheats, keys and commands, on any tab, by name or help. Press Enter to type, or the keyboard button beside it with a controller.")}
        keyboardLabel={t("On-screen keyboard")} spaceLabel={t("Space")} deleteLabel={t("Delete")}
        layouts={keyboardLayouts(name)} onChange={(text) => go({ kind: "search", query: text })}
        onSubmit={(text) => go({ kind: "search", query: text, submitted: true })} />
      {query.trim() !== "" ? <SearchResults submitted={submitted} go={go} /> : null}
    </>
  );
}
export const TabSearch = memo(TabSearchOf);

/** The results; `submitted` (Enter in the field): the first takes the focus. Back clears the search. */
function SearchResultsOf({ submitted, go }: { submitted: boolean; go: Go }) {
  const [shown, setShown] = useState(NONE_SHOWN);
  // (the same function for the results' life, so one unmoved is not drawn again)
  const where = useRef(shown.placeOf);
  where.current = shown.placeOf;
  const [place] = useState(() => (f: Found) => where.current!(f));
  return (
    <SubPage back={t("Back")} title={t("Search results")} onBack={() => go({ kind: "search", query: "" })}>
      <Finder onShow={setShown} />
      {shown.rows.map(({ r, path }, i) => (
        <Result key={r.id} r={r} path={path} first={submitted && i === 0} placeOf={place} go={go} />
      ))}
      {shown.rows.length ? null
        : <Note tone="muted">{shown.done ? t("Nothing matches.") : t("Searching…")}</Note>}
      {shown.more ? <Note tone="muted">{t("%d more: type more to narrow them.", [shown.more])}</Note> : null}
    </SubPage>
  );
}
const SearchResults = memo(SearchResultsOf);
