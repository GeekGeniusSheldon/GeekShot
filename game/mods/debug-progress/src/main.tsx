// The Progress and Collectibles pages, a system mod (system/debug-progress), drawn with longshot/ui in two slots of the Insert
// menu (system/menu's "debug_progress" and "debug_collectibles": the Cheats page's links open them, while the Debug tools are on).
//
// Progress: a link to each part of the story and each side quest, its state (done, part done, not done) as its value;
// its page has the whole part's switch (Not done, Part done, Done) and each of its chapters' step (the quest log's
// words), its chests, then its flags in a section for each place the game sets them at (a room, a cutscene, a talk:
// from the game's logic files and event flows), the boss's last. The flags no part lists have a page for each area.
// Progress's search (over its list): a part, a chest or a flag by its words, its game name or where it is, anywhere in
// the pages (the overworld's chests too); each found as a row to tick, under where it is, a part as a link to its page.
// A part's page and another flags' page search their own rows, each under its section; each page keeps its query.
// Collectibles: how many Gold Skulltulas, pieces of heart and chests are done, each a filter (picked, the areas show
// that kind alone), then each area with them, a row each; its search finds them by name or area (unnamed ones too).
// A chest's or a collectible's row ticked gives what it holds (an item, an amount, a token, a piece of heart, a dungeon's
// key), unticked takes it back; so does a whole part. "Give and take items too", at the top of both pages, turned off
// leaves only the flags to change; it is on again when the game starts.
//
// What the pages list is made by the game from the player's own files, once per game version and language, and kept
// in its cache (longshot/progress-host's catalog: made the first time a page shows with the Debug tools on, so a
// player who never opens them never pays for it). The pages never poll: while one shows (progressHost.watch), they read
// the state, the catalog and the values again when the game says they moved (progressHost's `changed`), and at once
// after a change of their own. A change is made at Link's next update with what it gives, or none of it (the page says
// why).
// TSX, compiled by the game as it loads it.

import { memo, mount, useMemo, useState, useSyncExternalStore } from "longshot/ui";
import type { UiNode } from "longshot/ui";
import { Button, Checkbox, Checklist, Column, Field, Link, Note, Row, SearchField, Section, TextInput } from "longshot/ui/kit";
import type { ChecklistItem } from "longshot/ui/kit";
import { event } from "longshot/mods";
import * as progress from "longshot/progress-host";
import type { ProgressHostArea, ProgressHostCatalog, ProgressHostValues } from "longshot/progress-host";
import { t } from "longshot/i18n";
import log from "longshot/log";
import { after, every } from "longshot/time";
import {
  COLLECTIBLE_KINDS, SLOTS, areaCount, areaRows, collectibleShows, collectiblesIndex, foundRows, groupTitle, hubSections,
  hubs, keyOf, nameOf, needsUses, pageScope, partSections, scoped, search, searchIndexer, sectionCount, sectionRows,
  stateText, steppedCount, storyRows, totals, typedCount, watcher, wholePick,
} from "./view.ts";
import type { CollectibleKind, Findable, Hub, PageSection } from "./view.ts";

/** The menu whose slots the pages fill. */
const MENU = "system/menu";

type State = ReturnType<typeof progress.state>;
interface Now {
  readonly state: State;
  readonly catalog: ProgressHostCatalog | null;
  readonly values: ProgressHostValues | null;
}

let now: Now = { state: progress.state(), catalog: null, values: null };
const heard = new Set<() => void>();
const subscribe = (f: () => void) => {
  heard.add(f);
  return () => {
    heard.delete(f);
  };
};
const snapshot = () => now;

function sameList<T>(a: readonly T[] | undefined, b: readonly T[] | undefined): boolean {
  return a === b || (a !== undefined && b !== undefined && a.length === b.length && a.every((x, i) => x === b[i]));
}

function sameState(a: State, b: State): boolean {
  return a.ready === b.ready && a.reading === b.reading && a.why === b.why && a.play === b.play && a.tools === b.tools;
}

/** The state, the catalog (once it is ready) and the values read; the pages told when any moved. */
function read() {
  let { catalog, values } = now;
  const state = progress.state();
  if (!catalog && state.ready)
    catalog = progress.catalog();
  if (catalog)
    values = progress.values();
  const moved = !sameState(state, now.state) || catalog !== now.catalog
    || !sameList(values?.flags, now.values?.flags) || !sameList(values?.groups, now.values?.groups)
    || values?.waiting !== now.values?.waiting || values?.refused !== now.values?.refused
    || values?.missed !== now.values?.missed;
  if (!moved)
    return;
  now = { state, catalog, values };
  dotsWhile(!catalog && state.reading);
  for (const f of heard)
    f();
}

// (while the game reads its files for the catalog, a dot more every DOTS_S under the page's line, so a slow first
//  read (seconds, once per game version) does not look hung. It ticks only then: nothing runs once the catalog is made)
const DOTS_S = 0.4;
let dots = 0;
let ticking: { off(): void } | null = null;
const dotsHeard = new Set<() => void>();
function dotsWhile(reading: boolean) {
  if (reading && !ticking) {
    ticking = every(DOTS_S, () => {
      dots = (dots + 1) % 4;
      for (const f of dotsHeard)
        f();
    });
  } else if (!reading && ticking) {
    ticking.off();
    ticking = null;
    dots = 0;
  }
}
const dotsSubscribe = (f: () => void) => {
  dotsHeard.add(f);
  return () => {
    dotsHeard.delete(f);
  };
};

/** Whether a change gives and takes back what it stands for too ("Give and take items too"); on at each start. */
let giving = true;
const givingHeard = new Set<() => void>();
const givingSubscribe = (f: () => void) => {
  givingHeard.add(f);
  return () => {
    givingHeard.delete(f);
  };
};
const useGiving = () => useSyncExternalStore(givingSubscribe, () => giving);
function setGiving(on: boolean) {
  giving = on;
  for (const f of givingHeard)
    f();
}

/** A row changed by the player: a whole part done or not done, or one flag. */
function change(key: string, value: number) {
  const k = keyOf(key);
  if (!k || !now.catalog)
    return;
  try {
    if ("group" in k) {
      const done = wholePick(now.values?.groups[k.group] ?? -1, value);
      if (done === null)
        return;
      const made = progress.group(k.group, done, giving);
      log.info(`progress: ${now.catalog.groups[k.group]?.key} ${done ? "done" : "not done"}: ${made < 0 ? "no save is played" : `${made} changes`}`);
    } else if (!progress.set(k.flag, value, giving)) {
      log.info(`progress: flag ${nameOf(now.catalog, k.flag) || k.flag} not set now`);
    }
  } catch (e) {
    log.warn(`progress: ${String(e)}`);
  }
  read();
}

// (read again whenever the game says something moved: the catalog made, a save loaded or left, the Debug tools turned
//  on or off, a value changed while the menu is open)
progress.changed.on(() => read());
// (and once now: a script started again (a reload, a restart after faults) is not told what the game told the one
//  before it, so it reads what is there already: a catalog made, a save played)
read();

/** The dots under the reading line: one more each tick, then none again (drawn alone: a tick draws nothing else). */
function Dots(): UiNode {
  const n = useSyncExternalStore(dotsSubscribe, () => dots);
  return <Note tone="muted">{".".repeat(n) || "\u00a0"}</Note>;
}

/** What a page says while it has nothing to list, or no save to change. */
function Lines({ n }: { n: Now }): UiNode {
  const lines: string[] = [];
  let reading = false;
  if (!n.catalog) {
    if (n.state.why)
      lines.push(n.state.why);
    else if (!n.state.tools)
      lines.push(t("Turn on the Debug tools to use this page."));
    else {
      lines.push(t("Reading the game's files for this page (once per game version)."));
      reading = true;
    }
  } else if (!n.state.play) {
    lines.push(t("Load a save to see and change its progress."));
  } else {
    // (an edit is made at Link's next update, with what it gives, or none of it: said here while one waits, and why
    //  the last was not made until the next is asked)
    if (n.values?.refused)
      lines.push(`${t("Not made, none of it:")} ${n.values.refused}`);
    if (n.values?.missed)
      lines.push(t("Made, but the game did not take {n} of its changes.").replace("{n}", String(n.values.missed)));
    if ((n.values?.waiting ?? 0) > 0)
      lines.push(t("Changes asked: made as soon as the game runs."));
  }
  return <>{lines.map((l) => <Note key={l} tone="muted">{l}</Note>)}{reading ? <Dots /> : null}</>;
}

/** The switch at the top of both pages: whether a change gives and takes items too. */
function Giving(): UiNode {
  return (
    <Checkbox label={t("Give and take items too")} focusKey="@giving" value={useGiving()} onChange={setGiving}
      help={t("On: a tick, or a whole part, also gives what it stands for (an item, a key, a piece of heart, a Gold Skulltula's token) with what comes with it (the Bow's quiver and arrows, the Goron's Bracelet that Bombs need), and takes it all back when undone. Off: only the flag changes, and what Link has stays as it is. On again each time the game starts.")} />
  );
}

/** A count's row: its number to type (Enter sets it) between a step back and a step on. Any number the save can hold, set
 *  as typed: a slider would cut one past its end. */
const CountRow = memo(function CountRow({ item }: { item: ChecklistItem & { kind: "count" } }): UiNode {
  const { key, label, help, disabled, value } = item;
  const step = (by: number) => change(key, steppedCount(value, by));
  return (
    <Field label={label}>
      <Row>
        <Button label={`${label}: ${t("one less")}`} focusKey={`${key}:less`} variant="secondary" help={help} disabled={disabled}
          onPress={() => step(-1)}>{"-"}</Button>
        <TextInput label={label} focusKey={key} help={[t("Type a number and press Enter."), help].filter((x) => x).join(" ")}
          disabled={disabled} value={String(value)} maxLength={11}
          onSubmit={(text) => {
            const n = typedCount(text);
            if (n !== null)
              change(key, n);
          }} />
        <Button label={`${label}: ${t("one more")}`} focusKey={`${key}:more`} variant="secondary" help={help} disabled={disabled}
          onPress={() => step(1)}>{"+"}</Button>
      </Row>
    </Field>
  );
}, ({ item: a }, { item: b }) => a.key === b.key && a.label === b.label && a.value === b.value && a.help === b.help
  && a.disabled === b.disabled);

/** Rows in their order: the kit's checklist, but for the counts, each a row of its own. */
function Rows({ items }: { items: readonly ChecklistItem[] }): UiNode {
  const out: UiNode[] = [];
  let run: ChecklistItem[] = [];
  const flush = () => {
    if (run.length)
      out.push(<Checklist key={`@run:${run[0]!.key}`} sections={[{ items: run }]} onChange={change} />);
    run = [];
  };
  for (const item of items) {
    if (item.kind !== "count") {
      run.push(item);
      continue;
    }
    flush();
    out.push(<CountRow key={item.key} item={item} />);
  }
  flush();
  return <>{out}</>;
}

type Of = { cat: ProgressHostCatalog; values: ProgressHostValues | null };

// (each part of a page is drawn again only when its own values change: longshot/ui renders a little of a page each
//  frame (its slice of the script's time), so a tick that drew both pages whole again showed a second late, and what was
//  pressed after it, a section shut, waited behind it)

/** The values of `flags` as one text: what a part of a page is compared by. */
function valuesOf(values: ProgressHostValues | null, flags: readonly number[]): string {
  if (!values)
    return "";
  let out = "";
  for (const f of flags)
    out += `${values.flags[f] ?? "-"},`;
  return out;
}

// (no `page` on these boxes: one with no Scroll of its own takes the menu's, whose page keeps its own place there, and
//  the two turned the Scroll to each other's place every frame: the scroll jumped, and the focus was not kept in view)
// (which page of Progress shows: its list, a part of the story or a side quest, or a family of the other flags. The
//  menu's header shows its title and its Back asks to go up (system/menu's slotBack), so Back leaves Progress only from
//  its list)
type At = { readonly part: number } | { readonly hub: string } | null;
let at: At = null;
const atHeard = new Set<() => void>();
const slotPage = event<{ slot: string; title: string | null }>("slotPage");

function titleOf(to: At): string | null {
  const cat = now.catalog;
  if (!to || !cat)
    return null;
  if ("part" in to)
    return cat.groups[to.part] ? groupTitle(cat.groups[to.part]!, t) : null;
  const hub = hubsOf(cat)?.find((h) => h.key === to.hub);
  return hub ? hub.named ? hub.title : t(hub.title) : null;
}

// (the other flags' pages, made once for a catalog, at the frame after the one that read it: a walk of every flag no
//  part lists and of their places, which beside the pages' first drawing ran past the script's 50 ms in one frame. Till
//  then Progress's list shows without them; the list is drawn again once they are made)
let hubsMade: { cat: ProgressHostCatalog; hubs: Hub[] } | null = null;
let hubsAsked: ProgressHostCatalog | null = null;
const hubsHeard = new Set<() => void>();
function hubsOf(cat: ProgressHostCatalog): Hub[] | null {
  if (hubsMade?.cat === cat)
    return hubsMade.hubs;
  if (hubsAsked !== cat) {
    hubsAsked = cat;
    after(0, () => {
      if (now.catalog !== cat)
        return;
      hubsMade = { cat, hubs: hubs(cat) };
      for (const f of hubsHeard)
        f();
    });
  }
  return null;
}
const hubsSubscribe = (f: () => void) => {
  hubsHeard.add(f);
  return () => {
    hubsHeard.delete(f);
  };
};

// (the page Back came from: its link in the list takes the focus, not the list's first control, so that a controller
//  goes on from where it was. The list drawn the first time has none)
let left: At = null;
const isLeft = (part: number | null, hub: string | null) =>
  (left !== null && ("part" in left ? left.part === part : left.hub === hub)) || undefined;

function go(to: At) {
  left = to ? null : at;
  at = to;
  slotPage.emit({ slot: SLOTS.progress, title: titleOf(at) });
  for (const f of atHeard)
    f();
}

event<{ slot: string }>("system/menu:slotBack").on((e) => {
  if (e.slot === SLOTS.progress)
    go(null);
});
// (while the menu shows one of the pages, the game looks for their changes: they are mounted from the mod's start, so
//  being drawn says nothing of being seen)
const seen = watcher([SLOTS.progress, SLOTS.collectibles], (on) => progress.watch(on));
event<{ slot: string | null }>("system/menu:slotShown").on((e) => seen(e.slot));
// (a script started again is at its list: the menu's header told so, and it tells which page shows)
slotPage.emit({ slot: SLOTS.progress, title: null });

const atSubscribe = (f: () => void) => {
  atHeard.add(f);
  return () => {
    atHeard.delete(f);
  };
};

// (a section's rows are made in a component of their own: a shut Section does not draw its children, so its rows cost
//  nothing until the player opens it. Made for every part at once, the first flush ran past the script's 5 ms. What
//  sets each flag and where else it is used is asked for here, once while it is open: the catalog leaves it out, as
//  an object for each of 3,000 flags made its one call cost some 15 ms)
function SectionRows({ cat, values, sec }: Of & { sec: PageSection }): UiNode {
  const uses = useMemo(() => {
    try {
      return needsUses(sec) ? progress.uses(sec.flags) : [];
    } catch (e) {
      // (the game has no catalog to ask: the rows say less)
      log.warn(`progress: ${String(e)}`);
      return [];
    }
  }, [cat, sec.key]);
  return <Rows items={sectionRows(cat, values, sec, t, uses, useGiving())} />;
}

const storyFlags = (cat: ProgressHostCatalog, g: number) => cat.groups[g]!.steps.map((s) => cat.chapters[s.chapter]!.flag);
const StoryRows = memo(function StoryRows({ cat, values, g }: Of & { g: number }): UiNode {
  return <Rows items={storyRows(cat, values, g, t, useGiving())} />;
}, (x, y) => x.cat === y.cat && x.g === y.g && x.values?.groups[x.g] === y.values?.groups[y.g]
  && valuesOf(x.values, storyFlags(x.cat, x.g)) === valuesOf(y.values, storyFlags(y.cat, y.g)));

function AreaRows({ cat, values, a, picked }: Of & { a: ProgressHostArea; picked: ReadonlySet<CollectibleKind> }):
  UiNode {
  return <Rows items={areaRows(cat, values, a, t, picked, useGiving()).items} />;
}

const areaFlags = (cat: ProgressHostCatalog, a: ProgressHostArea) =>
  [...a.placed.map((p) => p.flag), ...a.chests.map((c) => cat.chests[c]!.flag)];

/** An area of Collectibles, shut until the player opens it, how many are done as its value. */
const AreaSection = memo(function AreaSection({ cat, values, a, picked, count }:
  Of & { a: ProgressHostArea; picked: ReadonlySet<CollectibleKind>; count: string }): UiNode {
  return (
    <Section id={`collectibles:${a.folder}`} title={a.name} value={count} shut>
      <AreaRows cat={cat} values={values} a={a} picked={picked} />
    </Section>
  );
}, (x, y) => x.cat === y.cat && x.a === y.a && x.picked === y.picked && x.count === y.count
  && valuesOf(x.values, areaFlags(x.cat, x.a)) === valuesOf(y.values, areaFlags(y.cat, y.a)));

const sectionFlags = (cat: ProgressHostCatalog, sec: PageSection) =>
  [...sec.flags, ...sec.chests.map((c) => cat.chests[c]!.flag)];

/** A section of a page, shut until the player opens it, how many are on as its value. */
const PageSectionOf = memo(function PageSectionOf({ cat, values, sec }: Of & { sec: PageSection }): UiNode {
  const [on, of] = sectionCount(cat, values, sec);
  return (
    <Section id={sec.key} title={sec.named ? sec.title : t(sec.title)} value={`${on} / ${of}`} shut>
      <SectionRows cat={cat} values={values} sec={sec} />
    </Section>
  );
}, (x, y) => x.cat === y.cat && x.sec.key === y.sec.key
  && valuesOf(x.values, sectionFlags(x.cat, x.sec)) === valuesOf(y.values, sectionFlags(y.cat, y.sec)));

/** A part's page: its story (the whole part, its chapters' steps), then its chests, then its flags by the place the
 *  game sets them at (its rooms in order, its cutscenes), the boss's last. */
function PartPage({ cat, values, g }: Of & { g: number }): UiNode {
  const group = cat.groups[g]!;
  const secs = useMemo(() => partSections(cat, g, t), [cat, g]);
  return (
    <Column>
      <Section id={`progress:${group.key}:story`} title={t("Story")} value={stateText(values?.groups[g], t)}>
        <StoryRows cat={cat} values={values} g={g} />
      </Section>
      {secs.map((sec) => <PageSectionOf key={sec.key} cat={cat} values={values} sec={sec} />)}
    </Column>
  );
}

function HubPage({ cat, values, hub }: Of & { hub: Hub }): UiNode {
  const secs = useMemo(() => hubSections(cat, hub, t), [cat, hub]);
  return (
    <Column>
      {secs.map((sec) => <PageSectionOf key={sec.key} cat={cat} values={values} sec={sec} />)}
    </Column>
  );
}

/** How many of each of the other flags' pages' flags are on, as one text ("" while they are not made). */
function hubCounts(cat: ProgressHostCatalog, values: ProgressHostValues | null): string {
  const made = hubsMade?.cat === cat ? hubsMade.hubs : null;
  if (!made)
    return "";
  let out = "";
  for (const hub of made) {
    let on = 0;
    for (const f of hub.flags)
      on += (values?.flags[f] ?? 0) > 0 ? 1 : 0;
    out += `${on},`;
  }
  return out;
}

/** Progress's list: a link to each part of the story and each side quest (its state as its value), then to the other
 *  flags' pages, an area's each, the talks, the shared cutscenes (how many are on). */
const PartsList = memo(function PartsList({ cat, values }: Of & { made: boolean }): UiNode {
  const of = (side: boolean) => cat.groups.map((g, i) => (g.side === side ? i : -1)).filter((i) => i >= 0);
  const link = (g: number) => (
    <Link key={cat.groups[g]!.key} label={groupTitle(cat.groups[g]!, t)} value={stateText(values?.groups[g], t)}
      focusKey={`@part:${cat.groups[g]!.key}`} autoFocus={isLeft(g, null)} onPress={() => go({ part: g })} />
  );
  const others = hubsOf(cat) ?? [];
  return (
    <Column>
      <Section title={t("Story")} collapsible={false}>{of(false).map(link)}</Section>
      <Section title={t("Side quests")} collapsible={false}>{of(true).map(link)}</Section>
      {others.length ? (
        <Section title={t("Everything else")} collapsible={false}>
          {others.map((hub) => {
            const on = hub.flags.filter((f) => (values?.flags[f] ?? 0) > 0).length;
            return (
              <Link key={hub.key} label={hub.named ? hub.title : t(hub.title)} value={`${on} / ${hub.flags.length}`}
                focusKey={`@hub:${hub.key}`} autoFocus={isLeft(null, hub.key)} onPress={() => go({ hub: hub.key })} />
            );
          })}
        </Section>
      ) : null}
    </Column>
  );
}, (x, y) => x.cat === y.cat && x.made === y.made && sameList(x.values?.groups, y.values?.groups)
  && hubCounts(x.cat, x.values) === hubCounts(y.cat, y.values));

// (the search's index, made the first time a search is typed, SEARCH_STEP things a frame: some 3,500 labels at once
//  would cost more than a frame may. Till it is whole the search says so; it is made again for another catalog)
const SEARCH_STEP = 400;
let indexMade: { cat: ProgressHostCatalog; index: readonly Findable[] } | null = null;
let indexAsked: ProgressHostCatalog | null = null;
const indexHeard = new Set<() => void>();
function indexOf(cat: ProgressHostCatalog): readonly Findable[] | null {
  if (indexMade?.cat === cat)
    return indexMade.index;
  if (indexAsked !== cat) {
    indexAsked = cat;
    const made = searchIndexer(cat, hubsOf(cat) ?? [], t);
    const step = () => {
      if (now.catalog !== cat) {
        indexAsked = null;
        return;
      }
      if (!made.step(SEARCH_STEP)) {
        after(0, step);
        return;
      }
      indexMade = { cat, index: made.out };
      for (const f of indexHeard)
        f();
    };
    after(0, step);
  }
  return null;
}
const indexSubscribe = (f: () => void) => {
  indexHeard.add(f);
  return () => {
    indexHeard.delete(f);
  };
};

/** What `query` finds in Progress's index; `scope` (a part's or another page's, `pageScope`'s): only that page's rows,
 *  each under its section there. */
function FoundList({ cat, values, query, scope }:
  Of & { query: string; scope?: ReadonlyMap<number, string> | null }): UiNode {
  const index = useSyncExternalStore(indexSubscribe, () => (indexMade?.cat === cat ? indexMade.index : null))
    ?? indexOf(cat);
  const within = useMemo(() => (index && scope ? scoped(cat, index, scope) : index), [cat, index, scope]);
  const hits = useMemo(() => (within ? search(within, query) : null), [within, query]);
  if (!hits)
    return <Note tone="muted">{t("Getting the search ready...")}</Note>;
  if (!hits.found.length)
    return <Note tone="muted">{t("Nothing found.")}</Note>;
  return <FoundRows cat={cat} values={values} found={hits.found} more={hits.more} />;
}

/** What `query` finds among Collectibles' rows, of the kinds `picked` (all while none is). */
function CollectiblesFound({ cat, values, query, picked }:
  Of & { query: string; picked: ReadonlySet<CollectibleKind> }): UiNode {
  const index = useMemo(() => collectiblesIndex(cat, t), [cat]);
  const within = useMemo(() => (picked.size ? index.filter((x) => collectibleShows(cat, picked, x)) : index),
    [cat, index, picked]);
  const hits = useMemo(() => search(within, query), [within, query]);
  if (!hits.found.length)
    return <Note tone="muted">{t("Nothing found.")}</Note>;
  return <FoundRows cat={cat} values={values} found={hits.found} more={hits.more} />;
}

/** A page's search field. */
function SearchBox({ value, onChange, help }: { value: string; onChange: (s: string) => void; help: string }): UiNode {
  const name = t("Search");
  return (
    <SearchField value={value} label={name} placeholder={name} onChange={onChange}
      help={`${help} ${t("Press Enter to type, or the keyboard button beside it with a controller.")}`}
      keyboardLabel={t("On-screen keyboard")} spaceLabel={t("Space")} deleteLabel={t("Delete")} />
  );
}

const foundFlags = (cat: ProgressHostCatalog, found: readonly Findable[]) =>
  found.map((x) => (x.chest !== undefined ? cat.chests[x.chest]!.flag : x.flag ?? -1));

/** What a search found: the parts as links, then the rows under where each is (drawn again when the query, the index or
 *  one of the found rows' values moves). */
const FoundRows = memo(function FoundRows({ cat, values, found, more }:
  Of & { found: readonly Findable[]; more: number }): UiNode {
  const { groups, sections } = foundRows(cat, values, found, t, useGiving());
  return (
    <Column>
      {groups.length ? (
        <Section title={t("Parts and side quests")} collapsible={false}>
          {groups.map((g) => (
            <Link key={cat.groups[g]!.key} label={groupTitle(cat.groups[g]!, t)} value={stateText(values?.groups[g], t)}
              focusKey={`@found:${cat.groups[g]!.key}`} onPress={() => go({ part: g })} />
          ))}
        </Section>
      ) : null}
      {sections.map((sec) => <Section key={sec.title} title={sec.title}><Rows items={sec.items} /></Section>)}
      {more ? <Note tone="muted">{t("And {n} more: add a word to find fewer.").replace("{n}", String(more))}</Note> : null}
    </Column>
  );
}, (x, y) => x.cat === y.cat && x.found === y.found && x.more === y.more
  && sameList(x.values?.groups, y.values?.groups)
  && valuesOf(x.values, foundFlags(x.cat, x.found)) === valuesOf(y.values, foundFlags(y.cat, y.found)));

function ProgressPage(): UiNode {
  const n = useSyncExternalStore(subscribe, snapshot);
  const to = useSyncExternalStore(atSubscribe, () => at);
  // (drawn again once the other flags' pages are made)
  useSyncExternalStore(hubsSubscribe, () => hubsMade);
  // (each page keeps its own query: the list's searches everything, a part's or another page's its own rows)
  const [queries, setQueries] = useState<Readonly<Record<string, string>>>({});
  const cat = n.catalog;
  const part = cat && to && "part" in to && cat.groups[to.part] ? to.part : undefined;
  const hub = cat && to && "hub" in to ? hubsOf(cat)?.find((h) => h.key === to.hub) : undefined;
  const page = part !== undefined ? `part:${part}` : hub ? `hub:${hub.key}` : "";
  const query = queries[page] ?? "";
  const asked = query.trim() !== "";
  // (a page's rows by its sections, made only while it is searched)
  const scope = useMemo(() => {
    if (!cat || !asked)
      return null;
    if (part !== undefined)
      return pageScope(cat, partSections(cat, part, t), t, storyFlags(cat, part));
    return hub ? pageScope(cat, hubSections(cat, hub, t), t) : null;
  }, [cat, part, hub, asked]);
  if (!cat)
    return <Column><Lines n={n} /></Column>;
  const setQuery = (s: string) => setQueries((q) => ({ ...q, [page]: s }));
  return (
    <Column>
      <Lines n={n} />
      <Giving />
      <SearchBox value={query} onChange={setQuery} help={page
        ? t("Finds a row of this page by its words, its name in the game or its section.")
        : t("Finds a part, a chest or a flag anywhere in these pages, by its words, its name in the game or where it is.")} />
      {asked ? <FoundList cat={cat} values={n.values} query={query} scope={scope} />
        : part !== undefined ? <PartPage cat={cat} values={n.values} g={part} />
        : hub ? <HubPage cat={cat} values={n.values} hub={hub} />
        : <PartsList cat={cat} values={n.values} made={hubsMade?.cat === cat} />}
    </Column>
  );
}

function CollectiblesPage(): UiNode {
  const n = useSyncExternalStore(subscribe, snapshot);
  const [picked, setPicked] = useState<ReadonlySet<CollectibleKind>>(() => new Set());
  const [query, setQuery] = useState("");
  const cat = n.catalog;
  if (!cat)
    return <Column><Lines n={n} /></Column>;
  const sum = totals(cat, n.values);
  const count = ([done, of]: number[]) => `${done} / ${of}`;
  // (the counts are the filters: one picked shows its kind alone in every area, more show those; none picked, all)
  const pick = (k: CollectibleKind) => setPicked((p) => {
    const next = new Set(p);
    if (!next.delete(k))
      next.add(k);
    return next;
  });
  const names: Record<CollectibleKind, string> = { skulltula: t("Gold Skulltulas"),
    heart: t("Pieces of Heart"), chest: t("Chests") };
  const shown = cat.areas.map((a) => [a, areaCount(cat, n.values, a, picked)] as const).filter(([, c]) => c[1] > 0);
  return (
    <Column>
      <Lines n={n} />
      <Giving />
      <SearchBox value={query} onChange={setQuery}
        help={t("Finds a Gold Skulltula, a piece of heart or a chest by its words, its name in the game or its area (of the kinds picked below).")} />
      <Section title={t("Found")} collapsible={false}>
        {/* (wrapped: the three counts are wider than the menu's page short of an ultrawide screen) */}
        <Row wrap>
          {COLLECTIBLE_KINDS.map((k) => (
            <Button key={k} focusKey={`@filter:${k}`} variant={picked.has(k) ? "primary" : "secondary"}
              label={names[k]} help={t("Show this kind alone in the areas below; pick another to show it too.")}
              onPress={() => pick(k)}>
              {`${names[k]}  ${count(sum[k])}`}
            </Button>
          ))}
        </Row>
      </Section>
      {query.trim() !== "" ? <CollectiblesFound cat={cat} values={n.values} query={query} picked={picked} /> : (
        <Section title={t("Areas")} collapsible={false}>
          {shown.map(([a, c]) => (
            <AreaSection key={a.folder} cat={cat} values={n.values} a={a} picked={picked} count={count(c)} />
          ))}
        </Section>
      )}
    </Column>
  );
}

mount(<ProgressPage />, { surface: "slot", mod: MENU, name: SLOTS.progress });
mount(<CollectiblesPage />, { surface: "slot", mod: MENU, name: SLOTS.collectibles });
