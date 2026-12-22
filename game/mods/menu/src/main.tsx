// The Insert menu, a system mod (system/menu): its tabs, pages and headings are its own (layout.ts), each row goes
// where its declaration's place says (view.ts laidOut); each row is drawn as the game declares it
// (longshot/settings-host), with longshot/ui, as one settings page that the Insert menu hosts as its body
// (docs/dev/reference/settings-declarations.md). The game pushes what changed (`changed`, `rowsChanged`) into the
// settings store (longshot/settings-host/store), and the menu draws from it with its hooks: a page's declarations read
// and laid out once a generation (useDecls), a row's line drawn again only when its row changes (useRow, rows.tsx). A row
// with a question (`confirm`) asks it first in the page's stead; an input of a binding another control uses asks first
// too (Rebind or Cancel). The game's own questions (Restart Needed, the Output resolution preview's Keep changes? and
// its countdown) and the Microphone level line are drawn from its status (questions.tsx, rows.tsx). The Mods tab's body
// is a slot the Mods tab system mod (system/mods-tab) fills; a search's result there is told to it as the menu's event
// `goto` (mods.ts's ModsPlace). Back presses the page's "@back" (or "@no") control, else
// the menu goes back itself; "@close:" controls close the menu. About: about.tsx.
// TSX, compiled by the game as it loads it.

import {
  Box, ChoiceBase, Scroll, Slot, memo, mount, styles, useEffect, useFrame, useMemo, useReducer, useRef, useState,
  useSyncExternalStore,
} from "longshot/ui";
import type { UiNode } from "longshot/ui";
import { Link, Note, Page, PageBody, Pages, SubPage, Tabs } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import { event } from "longshot/mods";
import type { SettingsHostDecl, SettingsHostRow } from "longshot/settings-host";
import { showing, useDecls, warm, useMenu, useRows, useStatus, useStatusOf } from "longshot/settings-host/store";
import { t } from "longshot/i18n";
import log from "longshot/log";
import { bindingOf, fitKey, MODS_SLOT, MODS_TAB, SHOWN_WITH_ROWS, SLOT_FILLERS, START, isChecklist, pageKeys, pageModOf,
  pickOf, slotOf, sourceOf, tabShown } from "./view.ts";
import type { Power, View } from "./view.ts";
import type { ModsPlace } from "./mods.ts";
import { TABS } from "./layout.ts";
import { checkMods, lay, modRuns, modsNow, modsSubscribe, st } from "./shared.ts";
import type { Act, Go } from "./shared.ts";
import { BindingPage, ChecklistRows, POWER_KEYS, PageRows, PickRows } from "./rows.tsx";
import { Asked, PowerQuestion, gameQuestion, usePowerSave } from "./questions.tsx";
import { ABOUT, AboutPage } from "./about.tsx";
import { TabSearch, searchQuery, setSearch, useSearching } from "./search.tsx";

function step(v: View, a: Act): View {
  switch (a.kind) {
    case "tab": return { tab: a.tab, page: null, asking: null, again: (v.again ?? 0) + (a.tab === v.tab ? 1 : 0) };
    case "open": return { ...v, page: { id: a.id, label: a.label, parent: v.page }, asking: null, target: undefined };
    case "back": return { ...v, page: v.page?.parent ?? null, target: undefined };
    case "ask": return { ...v, asking: a.asking };
    case "answered": return { ...v, asking: null };
    case "power": return { ...v, asking: null, power: a.power };
    // (what is typed is search.tsx's: the same view, unless a search's result or a question was in it)
    case "search": return v.target || v.asking ? { ...v, target: undefined, asking: null } : v;
    // (the Mods tab's control is system/mods-tab's to focus)
    case "goto": return { tab: a.tab, page: a.page, asking: null, again: v.again, target: a.mods ? undefined : a.target };
  }
}

/** The menu's event `goto`, heard by system/mods-tab (`system/menu:goto`). */
const modsGoto = event<ModsPlace>("goto");

// (a slot whose filler opens pages of its own in it (layout.ts `filler`): the title of the one it shows, by slot, as
//  its event `slotPage` says; the header's Back asks it to go up one, as the menu's event `slotBack`)
const slotTitles = new Map<string, string>();
const slotHeard = new Set<() => void>();
const slotBack = event<{ slot: string }>("slotBack");
// (the slot page on screen, null none: the menu shut, another page, a search's results over it. A filler's page is
//  mounted from its mod's start, whether or not its slot is drawn, so what it does only while it is seen goes by this)
const slotShown = event<{ slot: string | null }>("slotShown");
let slotNow: string | null = null;
function tellSlot(slot: string | null) {
  if (slot === slotNow)
    return;
  slotNow = slot;
  slotShown.emit({ slot });
}
// (a menu started again shows none yet)
slotShown.emit({ slot: null });
for (const [slot, filler] of SLOT_FILLERS) {
  event<{ slot: string; title: string | null }>(`${filler}:slotPage`).on((e) => {
    // (a filler started again says so with its page's title: told what is on screen, as it missed it)
    if (slotNow !== null)
      slotShown.emit({ slot: slotNow });
    if (e.slot !== slot || (slotTitles.get(slot) ?? null) === (e.title || null))
      return;
    if (e.title)
      slotTitles.set(slot, e.title);
    else
      slotTitles.delete(slot);
    for (const f of slotHeard)
      f();
  });
}
// (a filler stopped or switched off: its pages' titles go with it, so that the header's Back leaves its page rather than
//  ask a mod that is not there to go up one)
modsSubscribe(() => {
  let gone = false;
  for (const [slot, filler] of SLOT_FILLERS)
    gone = (!modRuns(filler) && slotTitles.delete(slot)) || gone;
  if (gone)
    for (const f of slotHeard)
      f();
});
const slotSubscribe = (f: () => void) => {
  slotHeard.add(f);
  return () => {
    slotHeard.delete(f);
  };
};

/** The page whose declarations a page shows (a binding's own page: the Bindings page's). */
const readOf = (page: string) => (bindingOf(page) !== null ? "controls_page" : sourceOf(pickOf(page)?.page ?? page));

/** What of the rows the page's layout depends on, one character a key: whether it is read and shown, and for a row a
 *  link shows with, whether it is on. A row's value changing elsewhere leaves it the same, so the page is not laid out
 *  again; only that row's line is drawn. */
function layoutOf(keys: readonly string[]) {
  return (rows: readonly (SettingsHostRow | null)[]): string => {
    let out = "";
    rows.forEach((r, i) => {
      out += !r ? "-" : !r.shown ? "0" : SHOWN_WITH_ROWS.has(keys[i] ?? "") && r.value === 0 ? "1" : "2";
    });
    return out;
  };
}

const own = styles({
  gone: { display: "none" },
  banner: { position: "absolute", size: { width: 0, height: 0 } },
  /** A tab's rows under its search, apart as a page's own are; the search's results hide them. */
  rows: { flexDirection: "column", gap: "$space.1", flexShrink: 0 },
  /** The search at the top of the Mods tab's scroll, where a page's rows have theirs. */
  modsSearch: {
    flexDirection: "column", gap: "$space.1", flexShrink: 0,
    padding: { left: "$space.4", right: "$space.4", top: "$space.2" },
  },
  /** A page with the search at its top: less room over it than a page's first row has. */
  searched: { padding: { top: "$space.2" } },
});

/** The banner's power menu: its word Exit, then Save, Restart and Quit; its declaration read when picked. Save saves at
 *  once; Restart and Quit ask first, with or without a save (questions.tsx PowerQuestion). */
function PowerMenu({ go, submit }: { go: Go; submit: (p: Power) => void }) {
  // (drawn again at a new generation: the menu's language changed, its word and its list's with it)
  useMenu();
  const pick = (i: number) => {
    const key = POWER_KEYS[i];
    if (!key)
      return;
    const d = host.decls([key], []).decls[0];
    if (!d)
      return;
    if (key === "restart" || key === "quit")
      go({ kind: "power", power: { then: key, question: d.confirm, run: null } });
    else
      submit({ then: null, question: "", run: null });
  };
  const options = [t("Save"), t("Restart"), t("Quit")];
  return (
    <ChoiceBase banner name="power" style={own.banner} focusKey="@power" label={t("Exit")}
      options={options} value={-1} onChange={pick} />
  );
}

/** A slot page's declarations: none. */
const NO_DECLS: readonly SettingsHostDecl[] = [];

/** The search a page has at its top: whether it is the page shown, and whether results show in its rows' place. */
interface TabSearchProps {
  readonly on: boolean;
  readonly searching: boolean;
}

/** The search of a page kept drawn but not shown. */
const UNSHOWN: TabSearchProps = { on: false, searching: false };

/** A tab's page, or one a link opened (`title`): its declarations read and laid out once a generation while the menu is
 *  open (the page drawn before stays, whole, until they are), then its rows; `end` once it has them. `shown`: it is the
 *  page on screen, which the renderer is told (its rows kept: one row's read when it was told another). A page a system
 *  mod draws (layout.ts `slot`) has no declarations: its slot is its rows. */
function SettingsPageOf({ page, tab, label, shown, open, go, end, target, search }: { page: string; tab: boolean;
  label: string; shown: boolean; open: boolean; go: Go; end: UiNode; target?: string;
  search: TabSearchProps | null }): UiNode {
  const read = readOf(page);
  const slot = slotOf(page);
  const got = useDecls(open && !slot ? read : null, lay, pageKeys, shown);
  const kept = useRef<readonly SettingsHostDecl[] | null>(null);
  if (got)
    kept.current = got;
  const decls = slot ? NO_DECLS : kept.current;
  const keys = useMemo(() => (decls ? pageKeys(decls, read) : []), [decls, read]);
  const select = useMemo(() => layoutOf(keys), [keys]);
  const layout = useRows(keys, select);
  useEffect(() => {
    if (open && shown && decls)
      showing(keys);
  }, [keys, open, shown]);
  const seen = open && shown && slot ? slot : null;
  useEffect(() => {
    if (seen === null)
      return;
    tellSlot(seen);
    // (unless the page shown next told its own already)
    return () => {
      if (slotNow === seen)
        tellSlot(null);
    };
  }, [seen]);
  const inner = useSyncExternalStore(slotSubscribe, () => (slot ? slotTitles.get(slot) ?? null : null));
  // (the mods the page's links show with, and the one its slot needs: running or not, as last looked at)
  const up = useSyncExternalStore(modsSubscribe, modsNow);
  const needs = pageModOf(page);
  if (!decls)
    return null;
  const pick = pickOf(page);
  const binding = bindingOf(page);
  const rows = page === ABOUT ? <About />
    : slot && needs !== undefined && !modRuns(needs)
      ? <Note tone="muted">{t("This page is drawn by a mod that is not running now: switch it on in the Mods tab.")}</Note>
    : slot ? <Slot name={slot} />
    : pick ? <PickRows decls={decls} button={pick.button} go={go} />
    : binding !== null ? <BindingPage decls={decls} binding={binding} go={go} />
    : isChecklist(page) ? <ChecklistRows decls={decls} page={page} target={target} />
    : <PageRows decls={decls} layout={layout} up={up} page={page} go={go} target={target} />;
  const about = page === "debug" ? (
    <Link label={t("About")} focusKey={ABOUT}
      help={t("The third-party parts Longshot is built with, and their licences.")}
      onPress={() => go({ kind: "open", id: ABOUT, label: t("About") })} />
  ) : null;
  return (
    <PageBody page={fitKey(page)} style={search ? own.searched : undefined}>
      {search ? <TabSearch on={search.on} go={go} /> : null}
      {/* (the page stays drawn under the results, hidden, so it is there at once when the search ends) */}
      <Box style={search?.searching ? own.gone : own.rows}>
        {tab ? rows : (
          <SubPage back={t("Back")}
            title={inner ?? decls.find((d) => d.kind === "page" && d.key === page)?.label ?? label}
            onBack={() => (inner && slot ? slotBack.emit({ slot }) : go({ kind: "back" }))}>{rows}</SubPage>
        )}
        {about}
      </Box>
      {end}
    </PageBody>
  );
}
const SettingsPage = memo(SettingsPageOf);

function About() {
  return <AboutPage upscaler={useStatusOf((s) => s.upscaler)} />;
}

/** The Mods tab's body: its search, then the slot system/mods-tab fills, its pages each at their own place in this
 *  Scroll. */
function ModsPage({ shown, open, again, end, go, search }: { shown: boolean; open: boolean; again: number; end: UiNode;
  go: Go; search: TabSearchProps | null }) {
  useEffect(() => {
    if (shown && open)
      showing([]);
  }, [shown, open]);
  return (
    <Scroll style={st.fill}>
      {search ? (
        <Box style={own.modsSearch}>
          <TabSearch on={search.on} go={go} />
        </Box>
      ) : null}
      <Box style={search?.searching ? own.gone : own.rows}><Slot name={MODS_SLOT} epoch={again} /></Box>
      {end}
    </Scroll>
  );
}

/** A tab's panel: its page, or the one a link of it opened (`sub`). The tab's own page stays drawn under a sub-page, so
 *  Back shows it at once. */
function PanelOf({ tab, sub, shown, open, again, go, onWhole, target, searching, on }: { tab: string;
  sub: View["page"]; shown: boolean; open: boolean; again: number; go: Go; onWhole: (tab: string) => void;
  target?: string; searching: boolean | null; on: boolean }) {
  // (the page before stays while the next is drawn: its label too)
  const labels = useRef(new Map<string, string>());
  if (sub)
    labels.current.set(sub.id, sub.label);
  const at = sub?.id ?? tab;
  // (each page has the search at its top, the one shown in use; null: none while a mod's permission prompt waits)
  const search = useMemo(() => (searching === null ? null : { on, searching }), [searching, on]);
  const searchOf = (key: string) => (search === null || key === at ? search : UNSHOWN);
  return (
    <Pages at={at} keep={[tab]} onWhole={(key) => { if (key === tab) onWhole(tab); }}
      page={(key, visible, end) => key === MODS_TAB
        ? <ModsPage shown={shown} open={open} again={again} end={end} go={go} search={searchOf(key)} />
        // (a search's row takes the focus once its page is on screen)
        : <SettingsPage page={key} tab={key === tab} label={labels.current.get(key) ?? ""}
            shown={shown && key === at && !search?.searching} search={searchOf(key)}
            open={open} go={go} end={end} target={visible && shown && key === at ? target : undefined} />} />
  );
}
const Panel = memo(PanelOf);

function Menu() {
  const [view, dispatch] = useReducer(step, START);
  const go = useMemo(() => (a: Act) => {
    // (a tab chosen or a result gone to ends the search)
    if (a.kind === "search")
      setSearch(a.query, a.submitted);
    else if (a.kind === "tab" || a.kind === "goto")
      setSearch("");
    if (a.kind === "goto" && a.mods)
      modsGoto.emit(a.mods);
    dispatch(a);
  }, []);
  const searching = useSearching();
  const { menuOpen } = useMenu();
  // (the mods some links show with, looked at each frame the menu is open: one switched off or stopped takes them away)
  useFrame(() => {
    if (menuOpen)
      checkMods();
  });
  const status = useStatus();
  const save = usePowerSave(view.power, menuOpen, status, go);
  // (the Command palette shortcut pressed in play opened the menu: its palette, the Mods tab's Commands page)
  const paletteSeen = useRef(status.palette);
  useEffect(() => {
    if (status.palette > paletteSeen.current) {
      go({ kind: "goto", tab: TABS.findIndex((tab) => tab.key === MODS_TAB), page: null, target: "@command:0",
        mods: { page: { kind: "commands" }, focus: "@command:0" } });
    }
    paletteSeen.current = status.palette;
  }, [status.palette]);
  // (the tabs drawn whole so far, which stay drawn; the one chosen is shown once it is, the one before staying till
  //  then; the others are made ready one at a time after it, out of sight, so that they are there when they are chosen)
  const [whole, setWhole] = useState<readonly string[]>([]);
  const onWhole = useMemo(() => (tab: string) => setWhole((w) => (w.includes(tab) ? w : [...w, tab])), []);
  // (a mod's permission prompt waiting: the Mods tab, which draws it, whatever tab the player chose; theirs again after)
  const picked = TABS[Math.min(view.tab, TABS.length - 1)]!.key;
  const chosen = tabShown(picked, status.prompt);
  const last = useRef(chosen);
  if (whole.includes(chosen))
    last.current = chosen;
  const next = menuOpen && whole.includes(chosen) ? TABS.find((tab) => !whole.includes(tab.key))?.key : undefined;
  const question = gameQuestion(status);
  const power = menuOpen && !question ? view.power : null;
  const q = question
    ?? (power ? <PowerQuestion p={power} {...save} /> : null)
    ?? (view.asking ? <Asked a={view.asking} go={go} /> : null);
  // (the menu closed: the search and where it led are over)
  useEffect(() => {
    if (!menuOpen && (searchQuery() || view.target))
      go({ kind: "search", query: "" });
  }, [menuOpen]);
  // (a page a link opened is drawn in its tab's panel, the tab bar still shown: choosing that tab again (a click, or
  //  Confirm on its title) takes it back to the tab's top, as a browser's tab or a phone's tab bar does)
  return (
    <Page banner={!!power} hints={view.page && (view.page.id === "controls_page" || bindingOf(view.page.id) !== null)
      ? [{ action: "key", keyName: "Del", label: t("Reset") }] : undefined}>
      <Box style={q ? own.gone : st.fill}>
        <Tabs titles={TABS.map((tab) => t(tab.label))} selected={TABS.findIndex((tab) => tab.key === last.current)}
          style={st.fill} onChange={(i) => go({ kind: "tab", tab: i })}>
          {TABS.map(({ key }) => (
            <Box key={key} style={st.fill}>
              {key === chosen || key === next || whole.includes(key) ? (
                <Panel tab={key} sub={key === chosen && key === picked ? view.page : null}
                  shown={key === chosen && !q} open={menuOpen} again={view.again ?? 0} go={go}
                  onWhole={onWhole} target={key === chosen && whole.includes(key) ? view.target : undefined}
                  searching={status.prompt ? null : key === chosen && searching} on={key === chosen} />
              ) : null}
            </Box>
          ))}
        </Tabs>
        <PowerMenu go={go} submit={save.submit} />
      </Box>
      {q}
    </Page>
  );
}

const now = host.state();
if (!now.channel)
  log.info(`the menu waits for the renderer: ${now.why ?? ""}`);
// (the strings files read at the start, under its longer budget, not at the first open's first lookup)
t("Back");
// (the tabs' declarations laid out while the menu is closed, a tab a frame, so the first open draws its list at once)
warm(TABS.filter((tab) => tab.key !== MODS_TAB).map((tab) => readOf(tab.key)), lay, pageKeys);
mount(<Menu />, { surface: "settings" });
