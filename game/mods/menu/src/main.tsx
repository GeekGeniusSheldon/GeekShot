// The Insert menu, a system mod (system/menu): its tabs, pages and headings are its own (layout.ts), each row goes
// where its declaration's place says (view.ts laidOut); each row is drawn as the game declares it
// (longshot/settings-host), with longshot/ui, as one settings page that the Insert menu hosts as its body
// (docs/dev/reference/settings-declarations.md). The game gives every text in the menu's language and says when
// something shown changed (`changed`, `rowsChanged`): the menu reads with useHost and draws. A row with a question (`confirm`) asks it first in the page's stead; an input of a binding another control
// uses asks first too (Rebind or Cancel). The game's own questions (Restart Needed, the Output resolution preview's
// Keep changes? and its countdown) and the Microphone level line are drawn from its status. The Mods tab's body is a
// slot the Mods tab system mod (system/mods-tab) fills. Back presses the page's "@back" (or "@no") control, else the
// menu goes back itself; "@close:" controls close the menu.
// TSX, compiled by the game as it loads it.

import { Box, Choice, Keybind, Scroll, Slider, Slot, Tabs, Text, TextInput, Window, memo, mount, styles, useHost,
  useReducer, useRef } from "longshot/ui";
import type { Mounted, StyleRef, UiNode } from "longshot/ui";
import type { Event } from "longshot";
import { Button, Column, Field, Progress, Row, Section, Toggle } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import type { SettingsHostDecl, SettingsHostRow, SettingsHostStatus, SettingsHostUpscaler } from "longshot/settings-host";
import { t } from "longshot/i18n";
import log from "longshot/log";
import { BIND, CHOICES, MODS_SLOT, MODS_TAB, RECORDING_ROWS, SHOWN_WITH_ROWS, START, askingOf, bindValue, helpOf, laidOut,
  listOf, micTexts, pageKeys, pageLines, questionOf, rowState, swapOf, valuesOf } from "./view.ts";
import type { Asking, View } from "./view.ts";
import { TABS } from "./layout.ts";
import { CREDITS, MARKS } from "./credits.ts";

const st = styles({
  /** The page: the hosted body whole, its Tabs filling it. */
  page: { flexDirection: "column", size: { width: "100%", height: "100%" } },
  /** (as tall as the room left, and no taller: what scrolls inside it scrolls) */
  fill: { flexGrow: 1, flexDirection: "column", size: { width: "100%" }, minSize: { height: 0 } },
  /** A panel's rows, down. */
  rows: {
    flexDirection: "column", gap: "$space.2",
    padding: { left: "$space.4", right: "$space.4", top: "$space.2", bottom: "$space.4" },
  },
  /** A binding's label beside its inputs: its whole text first (up to half the row), the inputs the rest. */
  bindLabel: { flexGrow: 1, flexShrink: 0, maxSize: { width: "50%" } },
  /** A binding's Choice or Keybind: gives way to its label. */
  bindInput: { flexShrink: 1, minSize: { width: 0 } },
  /** A row's input beside a button, in its Field's control: the room the button leaves (so the pair ends where the other
   *  rows' controls do, and starts where theirs do). */
  grow: { flexGrow: 1, minSize: { width: 0 } },
  muted: { color: "$muted" },
  danger: { color: "$danger" },
  meter: { size: { width: 540, height: 12 } },
});

/** A change refused: said once a kind in the log (the row then shows the game's answer). */
const told = new Set<string>();
function settle(what: string, p: Promise<boolean>) {
  p.catch((e: unknown) => {
    if (!told.has(what)) {
      told.add(what);
      log.warn(`${what}: ${e instanceof Error ? e.message : String(e)}`);
    }
  });
}

/** A binding's Toggle cell's help, by its key (English, the strings' keys): Sprint's says what its toggle does. */
const TOGGLE_HELP: Readonly<Record<string, string>> = {
  bind_sprint: "Toggle for Sprint: On, a press of its key or button starts Sprint and the next ends it; Off, Link "
    + "sprints only while you hold it. A toggled sprint ends when Link stops, attacks, targets with ZL, uses an item, "
    + "talks, swims or climbs; a roll keeps it, and opening Insert, pausing or losing focus does not end it. On by default.",
};

/** What the player does to the view: a tab or page shown, Back, a question asked or answered. */
type Go = (a: Act) => void;
type Act = { kind: "tab"; tab: number } | { kind: "open"; id: string; label: string } | { kind: "back" }
  | { kind: "ask"; asking: Asking } | { kind: "answered" };

function step(v: View, a: Act): View {
  switch (a.kind) {
    case "tab": return { tab: a.tab, page: null, asking: null };
    case "open": return { ...v, page: { id: a.id, label: a.label }, asking: null };
    case "back": return { ...v, page: null, came: v.page?.id ?? null };
    case "ask": return { ...v, asking: a.asking };
    case "answered": return { ...v, asking: null };
  }
}

/** The page shown's id: the page a link opened, else the tab's. */
function shownPage(view: View): string {
  return view.page?.id ?? TABS[Math.min(view.tab, TABS.length - 1)]?.key ?? "";
}

/** The pages' declarations laid out, by page, as read at `laidGeneration`: a page switched to again reads nothing until
 *  the declarations' generation moves on (a mod started or stopped, the menu's language changed). */
const laidPages = new Map<string, SettingsHostDecl[]>();
let laidGeneration = -1;

/** A page's declarations (the rows whose place is that page), laid out with the menu's tabs and pages: read once a
 *  generation. */
function declsOf(page: string, generation: number): { decls: SettingsHostDecl[]; kept: boolean } {
  if (generation !== laidGeneration) {
    laidPages.clear();
    laidGeneration = generation;
  }
  const had = laidPages.get(page);
  if (had)
    return { decls: had, kept: true };
  const decls = laidOut(host.decls([], [page]).decls, (english) => t(english), page);
  laidPages.set(page, decls);
  return { decls, kept: false };
}

/** The menu's tabs and pages alone, while it is closed. */
const TABS_ONLY = laidOut([], (english) => english, null);

type Rows = Readonly<Record<string, SettingsHostRow | null>>;
const NO_ROWS: Rows = {};

/** The rows rowsChanged said moved since the page's rows were last read, gathered until that read. */
const moved = new Set<string>();
/** Each row's line's listeners (rowEvent's), told when rowsChanged says the row moved: that line alone reads it again. */
const rowListeners = new Map<string, Set<() => void>>();
host.rowsChanged.on((e) => {
  for (const k of e.keys as readonly string[]) {
    moved.add(k);
    rowListeners.get(k)?.forEach((fn) => fn());
  }
});

/** A row's own event for useHost (one object a key, so its line never subscribes again): fired as rowsChanged says it
 *  moved. A steady frame of a page whose one row changed draws that row's line, not the page. */
const rowEvents = new Map<string, Event<void>>();
function rowEvent(key: string): Event<void> {
  let e = rowEvents.get(key);
  if (!e) {
    e = {
      on(fn: () => void) {
        let set = rowListeners.get(key);
        if (!set)
          rowListeners.set(key, set = new Set());
        const listener = () => fn();
        set.add(listener);
        return { off: () => { set.delete(listener); } };
      },
    } as unknown as Event<void>;
    rowEvents.set(key, e);
  }
  return e;
}

/** The page's rows last read: its keys (the list itself, the laid page's) and their rows; none while the menu is closed. */
let lastRows: { keys: readonly string[] | null; rows: Rows } = { keys: null, rows: NO_ROWS };

const hasOwn = (o: object, k: string) => Object.prototype.hasOwnProperty.call(o, k);

/** The rows of `keys`. Read whole for another list of keys; for the same list again after a rowsChanged, only the rows
 *  it said moved are read and the others kept: the game watched and compared them, so they are what a whole read would
 *  give (the first key read with them, as a whole read's tells the renderer the page shown). A steady frame of a page
 *  whose one row changed reads that row, not the page's every row. */
function rowsOf(keys: readonly string[]): Rows {
  let rows: Rows;
  if (lastRows.keys === keys && !moved.size) {
    return lastRows.rows;   // (read already this frame, by a line or the page: nothing moved since)
  } else if (!keys.length) {
    rows = NO_ROWS;
  } else if (lastRows.keys === keys && moved.size) {
    const first = keys[0] as string;
    const some = [first, ...[...moved].filter((k) => k !== first && hasOwn(lastRows.rows, k))];
    const got = host.rows(some);
    const out: Record<string, SettingsHostRow | null> = { ...lastRows.rows };
    some.forEach((k, i) => { out[k] = got[i] ?? null; });
    rows = out;
  } else {
    const got = host.rows(keys);
    rows = Object.fromEntries(keys.map((k, i) => [k, got[i] ?? null]));
  }
  moved.clear();
  lastRows = { keys, rows };
  return rows;
}

/** A row of the page shown, as last read (the rows rowsChanged said moved read first, with the page's other moved ones in
 *  one read); undefined for a key that is not the page's. */
function rowOf(key: string): SettingsHostRow | null | undefined {
  if (moved.size && lastRows.keys)
    rowsOf(lastRows.keys);
  return hasOwn(lastRows.rows, key) ? lastRows.rows[key] : undefined;
}

/** What of the rows the page's layout depends on, one character a key: whether it is read and shown, and for a row a
 *  link shows with, whether it is on. A row's value changing elsewhere leaves it the same, so the page is not laid out
 *  again; only that row's line is drawn. */
function layoutOf(keys: readonly string[], rows: Rows): string {
  let out = "";
  for (const k of keys) {
    const r = rows[k];
    out += !r ? "-" : !r.shown ? "0" : SHOWN_WITH_ROWS.has(k) && r.value === 0 ? "1" : "2";
  }
  return out;
}

/** No rows, the menu closed: the next open reads its page whole (another read, the tune bar's, may have taken a change
 *  rowsChanged would have said). */
function closedRows(): Rows {
  lastRows = { keys: null, rows: NO_ROWS };
  return NO_ROWS;
}

interface RowProps {
  readonly d: SettingsHostDecl;
  readonly s: SettingsHostRow;
  readonly go: Go;
  /** A link's: the page Back left, its link focused again (autoFocus). */
  readonly came?: string | null;
  /** Its Field's style. */
  readonly style?: StyleRef;
  /** A button after its input, in the Field's control. */
  readonly after?: UiNode;
}

/** The texts of a row's values: its own choices, else the game's. */
function textsOf(d: SettingsHostDecl, values: readonly number[]): string[] {
  const theirs = values.some((_, i) => d.choices[i] === undefined) ? host.texts(d.key, values) : [];
  return values.map((v, i) => d.choices[i] ?? theirs[i] ?? String(v));
}

/** A press of the row: asked first when it has a question. */
function press(d: SettingsHostDecl, go: Go) {
  if (d.confirm)
    go({ kind: "ask", asking: askingOf(d, { kind: "press" }, t) });
  else
    settle(d.key, host.press(d.key));
}

const set = (d: SettingsHostDecl, v: number) => settle(d.key, host.set(d.key, v));

/** An input with a button after it, the pair filling its Field's control (the input the room the button leaves); the
 *  input alone when there is none. */
function Beside({ after, children }: { after?: UiNode; children?: UiNode }) {
  return after ? <Row>{children}{after}</Row> : <>{children}</>;
}

function ChoiceRow({ d, s, style, after }: RowProps) {
  const values = valuesOf(d, CHOICES, s.value);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  if (!values) {
    // (more values than a Choice holds: a plain slider)
    return (
      <Field label={d.label} style={style}>
        <Slider label={d.label} focusKey={d.key} help={help} disabled={disabled} value={s.value} min={d.lo} max={d.hi}
          step={Math.max(d.step, 1)}
          onChange={(v) => set(d, Math.round(v))} />
      </Field>
    );
  }
  const index = Math.max(values.indexOf(s.value), 0);
  return (
    <Field label={d.label} style={style}>
      <Beside after={after}>
        <Choice style={after ? st.grow : undefined} label={d.label} focusKey={d.key} help={help} disabled={disabled}
          options={textsOf(d, values)} value={index} onReset={() => set(d, d.default)}
          onChange={(i) => { const v = values[i]; if (v !== undefined) set(d, v); }} />
      </Beside>
    </Field>
  );
}

/** A control's inputs on a line: its name, its gamepad's two as choices of the renderer's inputs, its two keys as
 *  Keybinds, its toggle, and Reset (its defaults back, asked first), off while they are its defaults. */
function BindingRow({ d, s, go }: RowProps) {
  const b = host.binding(d.key);
  if (!b)
    return null;
  const disabled = s.fixed || s.locked !== "";
  const bind = (slot: number, input: number | string | null) => {
    const question = host.bindQuestion(d.key, slot, input);
    if (question) {
      go({ kind: "ask", asking: swapOf(d, question, slot, input, t) });
    } else
      settle(d.key, host.bind(d.key, slot, input, false));
  };
  const onText = b.toggle === null ? "" : host.texts(d.key, [bindValue(BIND.toggle, 1)])[0] ?? "";
  const names = b.inputs.map((x) => x.name);
  return (
    <Row>
      <Text style={st.bindLabel}>{d.label}</Text>
      {b.pad ? BIND.pad.map((slot, k) => (
        <Choice key={`pad${slot}`} style={st.bindInput} label={d.label} focusKey={`${d.key}:pad${slot}`} disabled={disabled} options={names}
          value={Math.max(names.indexOf(b.pad?.[k] ?? ""), 0)}
          onChange={(i) => { const x = b.inputs[i]; if (x) bind(slot, x.code); }} />
      )) : null}
      {BIND.keys.map((slot, k) => (
        <Keybind key={`key${slot}`} style={st.bindInput} label={d.label} focusKey={`${d.key}:key${slot}`} disabled={disabled}
          value={b.keys[k] ?? ""} onChange={(name) => bind(slot, name === "" ? null : name)} />
      ))}
      {b.toggle !== null ? (
        <Toggle label={d.label} focusKey={`${d.key}:toggle`} disabled={disabled} value={b.toggle === onText}
          help={TOGGLE_HELP[d.key] ? t(TOGGLE_HELP[d.key]) : undefined}
          onChange={(on) => bind(BIND.toggle, on ? 1 : 0)} />
      ) : null}
      <Button label={d.label} focusKey={`${d.key}:reset`} disabled={b.isDefault} onPress={() => press(d, go)}>
        {d.verb || "Reset"}
      </Button>
    </Row>
  );
}

function SettingLineOf(props: RowProps): UiNode {
  const { d, s, go } = props;
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  switch (d.kind) {
    case "toggle":
      return <Toggle label={d.label} focusKey={d.key} help={help} disabled={disabled} value={s.value !== 0}
        onReset={() => set(d, d.default)}
        onChange={(on) => {
          if (on && d.confirm)
            go({ kind: "ask", asking: askingOf(d, { kind: "set", value: 1 }, t) });
          else
            set(d, on ? 1 : 0);
        }} />;
    case "choice":
      if (d.verb) {
        // (a choice a press acts on: the button beside it)
        return (
          <ChoiceRow {...props} after={
            <Button label={d.label} focusKey={`${d.key}:press`} onPress={() => press(d, go)}>{d.verb}</Button>} />
        );
      }
      return <ChoiceRow {...props} />;
    case "slider": {
      const unit = d.unit;   // (the renderer's: its values' texts the number and it, or null: texts of their own)
      // (texts of its own (Native, Auto): a Slider showing them, when it has few enough values; else its numbers)
      const values = unit === null ? valuesOf(d, CHOICES) : null;
      if (unit === null && !values)
        return <ChoiceRow {...props} />;
      return (
        <Field label={d.label}>
          <Row>
            <Slider style={st.grow} label={d.label} focusKey={d.key} help={help} disabled={disabled} value={s.value}
              min={d.lo} max={d.hi} step={Math.max(d.step, 1)} unit={unit ? unit : undefined}
              displayScale={d.displayScale ?? undefined} options={values ? textsOf(d, values) : undefined}
              commitOnRelease={d.flags.commitOnRelease || undefined}
              onReset={() => set(d, d.default)}
              onChange={(v) => set(d, Math.round(v))} />
            {/* (Tune: the menu closes ("@close:"), and this row alone stays over the live game) */}
            <Button label={d.label} focusKey={`@close:${d.key}`} disabled={disabled}
              help={t("Tune it over the game: the menu closes, this row stays at the screen's bottom.")}
              onPress={() => tune(d)}>{t("Tune")}</Button>
          </Row>
        </Field>
      );
    }
    case "button":
    case "link":
      return (
        <Button label={d.label} focusKey={d.key} help={help || undefined} disabled={s.locked !== ""}
          autoFocus={d.kind === "link" && !!props.came && d.opens === props.came}
          onPress={() => (d.kind === "link" ? go({ kind: "open", id: d.opens, label: d.label }) : press(d, go))}>
          <Text>{d.kind === "link" ? `${d.label} >` : d.label}</Text>
          {d.kind === "button" && s.text ? <Text style={st.muted}>{s.text}</Text> : null}
        </Button>
      );
    case "text":
      return (
        <Field label={d.label}>
          <TextInput label={d.label} focusKey={d.key} help={help} disabled={disabled} value={s.text} placeholder={t("None")}
            onSubmit={(t) => settle(d.key, host.putText(d.key, t))} />
        </Field>
      );
    case "line":   // (a line with a range is a meter: its text, then its level as the kit's bar, lo to hi; the Microphone level's)
      return d.hi > d.lo ? (
        <Column gap="$space.1">
          <Text>{s.text || d.label}</Text>
          <Progress value={Math.max(0, s.value - d.lo)} max={d.hi - d.lo} style={st.meter} />
        </Column>
      ) : <Text>{d.label}</Text>;
    case "binding":
      return <BindingRow {...props} />;
    default:
      return null;
  }
}
/** The Microphone level line: the test's levels and what it hears, in the menu's words, and the adjusted level's bar. */
function MicLine({ d, status }: { d: SettingsHostDecl; status: SettingsHostStatus }) {
  const m = micTexts(status.mic.state, status.mic.levels);
  const said = (x: { key: string; vars: readonly (number | string)[] }) => t(x.key, [...x.vars]);
  const what = m.status.map(said).join("");
  return (
    <Column gap="$space.1">
      <Text>{`${d.label}: ${said(m.label)}`}</Text>
      <Progress value={Math.min(Math.max(status.mic.levels[1], 0), 1000)} max={1000} style={st.meter} />
      {what ? <Text style={st.muted}>{what}</Text> : null}
    </Column>
  );
}

/** The empty Play recording page's line: none yet, and a press records one (Record input's press). */
function NoRecordings({ d }: { d: SettingsHostDecl }) {
  return (
    <Button label={d.label} focusKey={d.key} help={d.help || undefined}
      onPress={() => settle("record_input", host.press("record_input"))}>
      <Text>{d.label}</Text>
      <Text style={st.muted}>{t("Record one")}</Text>
    </Button>
  );
}

/** A row's line: its row read by itself (rowOf), again only when rowsChanged says it moved; drawn again only then, or
 *  when its declaration changed. While its key is not the page's (the page switched, this line about to go), the row
 *  read before. */
function RowLineOf({ d, go, came }: { d: SettingsHostDecl; go: Go; came?: string | null }): UiNode {
  const before = useRef<{ v?: SettingsHostRow | null }>({});
  const row = kept(before.current, useHost(() => rowOf(d.key), rowEvent(d.key), [d.key]));
  const s = rowState(d, row ?? null);
  return s ? <SettingLine d={d} s={s} go={go} came={came} /> : null;
}
const RowLine = memo(RowLineOf);

/** A row's look, drawn again only when its declaration or its state changed (memo). */
const SettingLine = memo(SettingLineOf);

// ---- the tune bar: one slider's row in a strip at the screen's bottom, over the live game (the old menu's tune mode) ----

let tuneBar: Mounted | null = null;

/** A slider's row alone, in a docked window that leaves the game its input and its picture: changed while watching. */
function TuneBar({ d }: { d: SettingsHostDecl }) {
  const s = useHost(() => host.rows([d.key])[0] ?? null, host.rowsChanged, [d.key]);
  if (!s)
    return null;
  const values = d.unit === null ? valuesOf(d, CHOICES) : null;
  return (
    <Window title={d.label} dock="bottom" passInput>
      <Row align="center">
        <Text>{d.label}</Text>
        <Slider label={d.label} focusKey={d.key} help={helpOf(d, s)} value={s.value} min={d.lo} max={d.hi}
          step={Math.max(d.step, 1)} unit={d.unit || undefined} displayScale={d.displayScale ?? undefined}
          options={values ? textsOf(d, values) : undefined} commitOnRelease={d.flags.commitOnRelease || undefined}
          onChange={(v) => set(d, Math.round(v))} />
        <Button focusKey="@tune-done" onPress={() => { tuneBar?.unmount(); tuneBar = null; }}>{t("Done")}</Button>
      </Row>
    </Window>
  );
}

function tune(d: SettingsHostDecl) {
  tuneBar?.unmount();
  tuneBar = mount(<TuneBar d={d} />, { surface: "window", open: true });
}

/** A page's rows, its headings made sections; a section with no row shown is left out. Laid out again only when
 *  `layout` (layoutOf: what is shown) changed, its rows the ones last read; each line reads its own row (RowLine). */
function PageRowsOf({ decls, status, page, go, came }: { decls: readonly SettingsHostDecl[]; layout: string;
  status: SettingsHostStatus; page: string; go: Go; came?: string | null }) {
  const rows = lastRows.rows;
  const out: UiNode[] = [];
  let section: UiNode[] | null = null;
  let title = "";
  const flush = () => {
    if (section)
      out.push(<Section key={`@section:${out.length}`} title={title}>{section}</Section>);
    section = null;
  };
  // (the Play recording page's empty line: only while nothing else on it is shown)
  const recordings = RECORDING_ROWS.some((k) => rows[k]?.shown);
  const testing = (status.mic.state & 1) !== 0;
  for (const l of pageLines(decls, page, (k) => rows[k] ?? null)) {
    if ("heading" in l) {
      flush();
      section = [];
      title = l.heading.label;
      continue;
    }
    const key = l.row.key;
    if ((key === "no_recordings" && recordings) || (key === "microphone_level" && !testing))
      continue;   // (the meter only while the test runs)
    const line = key === "microphone_level" ? <MicLine key={key} d={l.row} status={status} />
      : key === "no_recordings" ? <NoRecordings key={key} d={l.row} />
      : <RowLine key={key} d={l.row} go={go} came={l.row.kind === "link" ? came : undefined} />;
    (section ?? out).push(line);
  }
  flush();
  return <>{out}</>;
}
const PageRows = memo(PageRowsOf);

/** The About page's id, a page of the menu mod's own (the Debug tab's last line opens it). */
const ABOUT = "@about";

/** About: the version is the banner's; the third-party parts Longshot ships, each with its licence, and the vendor's mark
 *  of the upscaler in use (NVIDIA DLSS, AMD FSR, Intel XeSS), only while it is. */
function AboutPage({ upscaler }: { upscaler: SettingsHostUpscaler | null }) {
  return (
    <>
      {MARKS.filter((m) => m.upscaler === upscaler).map((m) => (
        <Section key={m.upscaler} title={t("Upscaler")}>
          <Text>{m.line}</Text>
        </Section>
      ))}
      <Section title={t("Credits")}>
        <Text style={st.muted}>{t("Longshot is built with these, each under its own licence:")}</Text>
        {CREDITS.map((c) => (
          <Text key={c.folder}>{`${c.name}: ${c.licence}. ${c.url}`}</Text>
        ))}
      </Section>
    </>
  );
}

/** The page's root: the hosted body whole. */
function Page({ children }: { children?: UiNode }) {
  return <Box style={st.page}>{children}</Box>;
}

/** What scrolls in the page: its rows, down. */
function Body({ children }: { children?: UiNode }) {
  return <Scroll style={st.fill}><Box style={st.rows}>{children}</Box></Scroll>;
}

/** A question in the page's stead: its title, its text, a line under it, and its two buttons. */
function Question({ title, text, hint, children }: { title: string; text: string; hint?: string; children?: UiNode }) {
  return (
    <Page>
      <Body>
        <Section title={title}>
          <Text>{text}</Text>
          {hint ? <Text style={st.muted}>{hint}</Text> : null}
          <Row>{children}</Row>
        </Section>
      </Body>
    </Page>
  );
}

/** now, kept in `box`; or, while it is undefined (a read pending, or a row not read), what was kept before */
function kept<T>(box: { v?: T }, now: T | undefined): T {
  if (now !== undefined)
    box.v = now;
  return box.v as T;
}

function Menu() {
  const [view, go] = useReducer(step, START);
  // (deps []: read again only once `changed` fires, not after each render)
  const { generation, menuOpen } = useHost(host.state, host.changed, [])!;
  const status = useHost(host.status, host.changed, [])!;
  const page = shownPage(view);
  const label = view.page?.label ?? "";
  // (read only while the menu is open. A page switched to: its declarations (laid out once a generation: declsOf) read
  //  at the next frame, and drawn from the one after; the page before drawn whole until then, from what was read with
  //  it)
  // (useHost is undefined in the render its deps changed: what was read before is drawn until the next frame's read)
  const laidBefore = useRef({}), drawnBefore = useRef({});
  const laid = kept(laidBefore.current, useHost(() => {
    const got = menuOpen ? declsOf(page, generation) : { decls: TABS_ONLY, kept: true };
    const keys = page === MODS_TAB || !menuOpen ? [] : pageKeys(got.decls, page);
    // (a page laid out before: its rows read now, the frame before its drawing; one read and laid out now has its rows
    //  read with its first drawing, the next frame, so no frame holds both reads)
    if (menuOpen && got.kept)
      rowsOf(keys);
    return { page, label, decls: got.decls, keys };
  }, [], [page, label, generation, menuOpen]));
  const keys = laid.keys;
  const drawn = kept(drawnBefore.current, useHost(() => ({ ...laid, layout: menuOpen ? layoutOf(keys, rowsOf(keys)) : (closedRows(), "") }), host.rowsChanged,
    [laid, keys, menuOpen]));
  const { decls, layout } = drawn;

  // (the game's question waiting (Restart Needed, Keep changes?): over everything; the restart's default is Restart Now)
  const q = questionOf(status.question, status.previewSeconds, listOf(status.restart, (k, v) => t(k, v)));
  if (q) {
    return (
      <Question title={t(q.title)} text={t(q.text.key, [...q.text.vars])} hint={q.hint ? t(q.hint) : undefined}>
        <Button focusKey="@no" autoFocus={!q.yesDefault} onPress={() => settle("@ask", host.answer(false))}>
          {t(q.no)}
        </Button>
        <Button focusKey="@yes" autoFocus={q.yesDefault} onPress={() => settle("@ask", host.answer(true))}>
          {t(q.yes)}
        </Button>
      </Question>
    );
  }
  if (view.asking) {
    const a = view.asking;
    const yes = () => {
      go({ kind: "answered" });
      switch (a.then.kind) {
        case "press": settle(a.key, host.press(a.key)); break;
        case "set": settle(a.key, host.set(a.key, a.then.value)); break;
        case "bind": settle(a.key, host.bind(a.key, a.then.slot, a.then.input, true)); break;
      }
    };
    return (
      <Question title={a.title} text={a.question}>
        <Button focusKey="@yes" autoFocus={a.yesDefault} onPress={yes}>
          <Text style={a.yesDefault ? undefined : st.danger}>{a.yes}</Text>
        </Button>
        <Button focusKey="@no" autoFocus={!a.yesDefault} onPress={() => go({ kind: "answered" })}>
          {t("Cancel")}
        </Button>
      </Question>
    );
  }
  const tabs = decls.filter((d) => d.kind === "tab");
  const shown = tabs.findIndex((tab) => tab.key === drawn.page);
  if (shown < 0) {
    const p = { id: drawn.page, label: drawn.label };
    const title = decls.find((d) => d.kind === "page" && d.key === p.id)?.label ?? p.label;
    return (
      <Page>
        <Body>
          <Button focusKey="@back" autoFocus onPress={() => go({ kind: "back" })}>{`< ${p.label}`}</Button>
          <Section title={title}>
            {p.id === ABOUT ? <AboutPage upscaler={status.upscaler} />
              : <PageRows decls={decls} layout={layout} status={status} page={p.id} go={go} />}
          </Section>
        </Body>
      </Page>
    );
  }
  // (a panel each tab, only the shown one drawn; the Mods tab's the slot system/mods-tab fills)
  return (
    <Page>
      <Tabs titles={tabs.map((tab) => tab.label)} selected={shown} style={st.fill}
        onChange={(i) => go({ kind: "tab", tab: i })}>
        {tabs.map((tab, i) => i !== shown ? <Box key={tab.key} /> : tab.key === MODS_TAB ? (
          <Scroll key={tab.key} style={st.fill}><Slot name={MODS_SLOT} /></Scroll>
        ) : (
          <Box key={tab.key} style={st.fill}>
            <Body>
              <PageRows decls={decls} layout={layout} status={status} page={tab.key} go={go} came={view.came ?? null} />
              {tab.key === "debug" ? (
                <Button focusKey={ABOUT} autoFocus={view.came === ABOUT}
                  help={t("The third-party parts Longshot is built with, and their licences.")}
                  onPress={() => go({ kind: "open", id: ABOUT, label: t("About") })}>
                  {`${t("About")} >`}
                </Button>
              ) : null}
            </Body>
          </Box>
        ))}
      </Tabs>
    </Page>
  );
}

const now = host.state();
if (!now.channel)
  log.info(`the menu waits for the renderer: ${now.why ?? ""}`);
// (the strings files read at the start, under its longer budget, not at the first open's first lookup)
t("Back");
mount(<Menu />, { surface: "settings" });
