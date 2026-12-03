// The menu's search, the first thing in each page (its scroll: it scrolls away with the rows): the settings whose name (or key, or help) the query finds, on any tab or page, in the menu's
// language, each a link to where it is. The tabs' and pages' declarations are the store's (those already read as they
// are), the matching the kit's searchItems, the index view.ts's searchPart and searchIndex. So that no frame costs the
// script much, the work is a step a frame: a letter draws the field, the matching and the drawing of the results each
// come after; one page at a time is asked of the store and made searchable, in the frames where nothing was typed, the
// results listed from the pages made so far. What is typed is a store of its own here, not the menu's state.

import { memo, styles, useFrame, useMemo, useRef, useState, useSyncExternalStore } from "longshot/ui";
import { Link, Note, SearchField, SubPage, searchItems } from "longshot/ui/kit";
import { keptRow, useDecls } from "longshot/settings-host/store";
import type { SettingsHostDecl } from "longshot/settings-host";
import { t } from "longshot/i18n";
import { SEARCHED, pageKeys, searchIndex, searchPart } from "./view.ts";
import type { Found, Place, SearchPart } from "./view.ts";
import { lay } from "./shared.ts";
import { POWER_KEYS } from "./rows.tsx";
import type { Go } from "./shared.ts";

/** The most results listed: more, and the query is narrowed. */
const MOST = 20;

/** The frames the query must have stayed the same before the next page is made searchable. */
const STILL = 3;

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
    <Link label={r.label} value={path} help={r.help || undefined} focusKey={`@result:${r.id}`}
      autoFocus={first || undefined}
      onPress={() => { const at = placeOf(r); go({ kind: "goto", tab: at.tab, page: at.page, target: r.focus }); }} />
  );
});

/** A page's part of the index, of those declarations. */
interface Made {
  readonly of: SettingsHostDecl[];
  readonly part: SearchPart;
}

/** What the results draw: the first MOST found and where each is, how many more, whether every page is searched. */
interface Shown {
  readonly rows: readonly { readonly r: Found; readonly path: string }[];
  readonly more: number;
  readonly done: boolean;
  readonly placeOf: ((f: Found) => Place) | null;
}

const NONE_SHOWN: Shown = { rows: [], more: 0, done: false, placeOf: null };

const sameShown = (a: Shown, b: Shown) => a.more === b.more && a.done === b.done && a.rows.length === b.rows.length
  && a.rows.every((x, i) => x.r === b.rows[i]!.r && x.path === b.rows[i]!.path);

/** Searches SEARCHED's pages for what is typed and hands onShow what to draw, a step a frame: a new index of the pages
 *  made, the query matched against it, the results drawn; then, once the query stayed the same for STILL, the next page:
 *  asked of the store, its part read off its declarations, its texts folded and matched (a new index only for a page the
 *  query finds something on, and at the last). A component of its own, drawing nothing: a letter typed does not run
 *  it. */
function FinderOf({ onShow }: { onShow: (shown: Shown) => void }) {
  const [asked, setAsked] = useState(1);
  // (SEARCHED never changes: a hook for each, in the same order every time; null: not asked for yet)
  const read: (SettingsHostDecl[] | undefined)[] =
    SEARCHED.map((page, i) => useDecls(i < asked ? page : null, lay, pageKeys, false));
  const state = useRef({ made: [] as Made[], next: null as Made | null, query: "", still: 0,
    /** The pages in the index, how many; whether a new one is due, and the query to be matched again. */
    listed: 0, due: false, match: false, index: searchIndex([], t),
    /** What to draw at the next frame, and what was last drawn. */
    out: null as Shown | null, drawn: NONE_SHOWN });
  useFrame(() => {
    const at = state.current;
    if (at.query !== typed.query) {
      // (this frame draws the letter in the field: matched from the next)
      at.query = typed.query;
      at.still = 0;
      at.match = true;
      at.due ||= at.listed < at.made.length;   // (pages made that found nothing before: the new query may)
      return;
    }
    at.still++;
    // (a page read again, at a new generation: made again from there)
    const stale = at.made.findIndex((m, i) => read[i] !== undefined && read[i] !== m.of);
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
      at.listed = at.made.length;
      at.index = searchIndex(at.made.map((m) => m.part), (english) => t(english));
    } else if (at.match) {
      at.match = false;
      const { items, placeOf } = at.index;
      const found = searchItems(at.query, items);
      const out = { rows: found.slice(0, MOST).map((r) => ({ r, path: placeOf(r).path })),
        more: Math.max(found.length - MOST, 0), done: at.listed === SEARCHED.length, placeOf };
      at.out = sameShown(out, at.drawn) ? null : out;
    } else if (at.still < STILL) {
      return;
    } else if (at.next) {
      // (matched here: the texts folded and kept with them, not all at once as they are searched)
      const found = searchItems(at.query, at.next.part.entries).length > 0;
      at.made.push(at.next);
      at.next = null;
      at.due = found || at.made.length === SEARCHED.length;
    } else {
      const i = at.made.length;
      const decls = read[i];
      if (decls)
        at.next = { of: decls, part: searchPart(SEARCHED[i]!, decls, keptRow, POWER_KEYS) };
      else if (i < SEARCHED.length && asked <= i)
        setAsked(i + 1);
    }
  });
  return null;
}
const Finder = memo(FinderOf);

const own = styles({ field: { size: { width: "100%" } } });

/** The search field at the top of a page and, while something is typed, its results under it in the same scroll: the
 *  field stays the same control as they come, so it keeps the focus. `on`: it is the page shown (the pages kept drawn
 *  keep theirs, empty, under a key a test and the menu's focus tell apart). */
function TabSearchOf({ on, go }: { on: boolean; go: Go }) {
  const { query, submitted } = useSyncExternalStore(subscribe, () => (on ? typed : NOTHING));
  const name = t("Search settings");
  return (
    <>
      <SearchField style={own.field} focusKey={on ? "@search" : "@search.off"} value={query} label={name}
        placeholder={name}
        help={t("Finds a setting on any tab by its name or its help. Press Enter to type, or the keyboard button beside it with a controller.")}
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
        : <Note tone="muted">{shown.done ? t("No setting matches.") : t("Searching…")}</Note>}
      {shown.more ? <Note tone="muted">{t("%d more: type more to narrow them.", [shown.more])}</Note> : null}
    </SubPage>
  );
}
const SearchResults = memo(SearchResultsOf);
