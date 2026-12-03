// What the menu shows, worked out from the settings' declarations and rows (longshot/settings-host) and the menu's own
// layout (layout.ts), apart from the drawing: the menu's tabs, pages, headings and lines in order, the values of a row,
// a row's help, a page's rows and sections, the questions asked first. Pure, so the drawing (main.tsx) and the tests
// read the same rules (docs/dev/reference/settings-declarations.md).

import type { SettingsHostDecl, SettingsHostRow } from "longshot/settings-host";
import { OWN, PAGES, TABS } from "./layout.ts";
import type { Panel } from "./layout.ts";

/** The `mod` of a declaration the menu makes itself (a tab, a page, a heading, a link, one of its own lines). */
export const MENU_OWN = "@menu";

/** The links that show only while a row is shown and on (layout.ts `shownWith`), by the link's key. */
const SHOWN_WITH: ReadonlyMap<string, string> = new Map([...TABS, ...PAGES].flatMap((p) =>
  p.entries.flatMap((e) => ("link" in e && e.shownWith ? [[e.link, e.shownWith] as const] : []))));

/** The rows a link shows with (SHOWN_WITH's): a page's layout changes with their value, not only with what is shown. */
export const SHOWN_WITH_ROWS: ReadonlySet<string> = new Set(SHOWN_WITH.values());

/** The flags of a declaration of the menu's own: none (one object for all of them). */
const OWN_FLAGS: SettingsHostDecl["flags"] = Object.freeze({ restart: false, presetExempt: false, stopsAtEnds: false,
  wraps: false, commitOnRelease: false, hints: false, game: false });
const NONE: readonly never[] = Object.freeze([]);

/** A declaration of the menu's own: a tab, a page, a heading, a link or a line, its label in the menu's language. */
function own(kind: "tab" | "page" | "heading" | "link" | "line", key: string, page: string, section: string,
  label: string, opens = "", help = "", at?: { after?: string; before?: string; order?: number }): SettingsHostDecl {
  return { key, page, section, kind, label, help, lo: 0, hi: 0, step: 1, default: 0, choices: NONE, opens,
    verb: "", confirm: "", unit: null, displayScale: null, mod: MENU_OWN, after: at?.after ?? null,
    before: at?.before ?? null, order: at?.order ?? 0, notPickable: NONE, shownOrder: NONE, flags: OWN_FLAGS };
}

/** The lines of one tab or page: its headings in the layout's order (a section each, after the page's untitled top),
 *  and each row whose declaration's place is this page with the layout's links and own lines, each where its place
 *  says: after or before a row or link of the page (the anchor's section is its own), else at its section's end (a
 *  section the page has not: the page's end); several at one anchor or section end by their order, lower first, then
 *  as declared. An anchor not on the page, or one that comes back round to the line, is no anchor. A key declared
 *  twice is its last declaration's. */
function panelLines(panel: Panel, onPage: readonly SettingsHostDecl[], tr: (english: string) => string):
  SettingsHostDecl[] {
  const headings: SettingsHostDecl[] = [];
  const lines: SettingsHostDecl[] = [];
  let section = "";
  for (const e of panel.entries) {
    if ("heading" in e) {
      section = e.heading;
      headings.push(own("heading", e.heading, panel.key, e.heading, tr(e.label)));
    } else if ("link" in e) {
      lines.push(own("link", e.link, panel.key, section, tr(e.label), e.opens, e.help ? tr(e.help) : "", e));
    } else {
      const o = OWN[e.own];
      lines.push(own("line", e.own, panel.key, section, tr(o.label), "", "help" in o ? tr(o.help) : "", e));
    }
  }
  const last = new Map<string, number>();
  onPage.forEach((d, i) => last.set(d.key, i));
  lines.push(...onPage.filter((d, i) => d.mod !== MENU_OWN && last.get(d.key) === i));
  const byKey = new Map(lines.map((d) => [d.key, d]));
  // (the anchor a line keeps: one on the page that does not lead back to it; a walk longer than the page's lines is
  //  in a loop that does not take the line in, and keeps it)
  const anchorOf = (d: SettingsHostDecl): string | null => {
    const a = d.after ?? d.before;
    if (!a || !byKey.has(a))
      return null;
    let k: string | null | undefined = a;
    for (let steps = 0; k && steps <= lines.length; steps++) {
      if (k === d.key)
        return null;
      const n: SettingsHostDecl | undefined = byKey.get(k);
      k = n ? (n.after ?? n.before) : null;
    }
    return a;
  };
  const sections = new Set(headings.map((h) => h.key));
  const tops = new Map<string, SettingsHostDecl[]>();
  const afters = new Map<string, SettingsHostDecl[]>();
  const befores = new Map<string, SettingsHostDecl[]>();
  const add = (m: Map<string, SettingsHostDecl[]>, k: string, d: SettingsHostDecl) => {
    const l = m.get(k);
    if (l)
      l.push(d);
    else
      m.set(k, [d]);
  };
  const endSection = headings.at(-1)?.key ?? "";
  for (const d of lines) {
    const a = anchorOf(d);
    if (a)
      add(d.after === a ? afters : befores, a, d);
    else
      add(tops, sections.has(d.section) || d.section === "" ? d.section : endSection, d);
  }
  // (each group in its order, then as declared: `lines` is in declaration order and sort is stable)
  for (const m of [tops, afters, befores])
    for (const l of m.values())
      l.sort((a, b) => a.order - b.order);
  const out: SettingsHostDecl[] = [];
  const put = (d: SettingsHostDecl, inSection: string) => {
    for (const b of befores.get(d.key) ?? [])
      put(b, inSection);
    out.push(d.section === inSection ? d : { ...d, section: inSection });
    for (const a of afters.get(d.key) ?? [])
      put(a, inSection);
  };
  for (const d of tops.get("") ?? [])
    put(d, "");
  for (const h of headings) {
    out.push(h);
    for (const d of tops.get(h.key) ?? [])
      put(d, h.key);
  }
  return out;
}

/** The menu as it lays it out: its tabs and pages first, then each one's lines in order (`panelLines`), from the
 *  settings' declarations (`decls`, keyed by .ini key, each on the page its place names) and the menu's own layout
 *  (layout.ts). `tr` puts the layout's English in the menu's language. */
export function laidOut(decls: readonly SettingsHostDecl[], tr: (english: string) => string, only?: string | null):
  SettingsHostDecl[] {
  const byPage = new Map<string, SettingsHostDecl[]>();
  for (const d of decls) {
    const list = byPage.get(d.page);
    if (list)
      list.push(d);
    else
      byPage.set(d.page, [d]);
  }
  return [
    ...TABS.map((p) => own("tab", p.key, "", "", tr(p.label))),
    ...PAGES.map((p) => own("page", p.key, "", "", tr(p.label))),
    ...[...TABS, ...PAGES].filter((p) => only === undefined || p.key === only)
      .flatMap((p) => panelLines(p, byPage.get(p.key) ?? [], tr)),
  ];
}

/** The Microphone level line's two texts, as the renderer's meter said them (keys in English and their values, for
 *  t): the levels, then what the test hears (`""` none). `state`'s bits: 1 testing, 2 the microphone open, 4 the default
 *  as a fallback, 8 samples heard, 16 clipping. */
export function micTexts(state: number, levels: readonly [number, number]): {
  readonly label: { key: string; vars: number[] }; readonly status: { key: string; vars: never[] }[];
} {
  if (!(state & 1))
    return { label: { key: "Test stopped", vars: [] }, status: [{ key: "Test stopped", vars: [] }] };
  const pc = (v: number) => Math.trunc(Math.min(Math.max(v, 0), 1000) / 10);
  const base = !(state & 2) ? "Microphone unavailable" : !(state & 8) ? "Waiting for samples" : state & 16 ? "Clipping" : "";
  const status: { key: string; vars: never[] }[] = base ? [{ key: base, vars: [] }] : [];
  if (state & 4)
    status.push({ key: base ? " (Default fallback)" : "Default fallback", vars: [] });
  return { label: { key: "Testing: %d%% -> %d%%", vars: [pc(levels[0]), pc(levels[1])] }, status };
}

/** Names in a sentence, already in the menu's language: "A", "A and B", "A, B and C" (the old question's "%s, %s"
 *  then "%s and %s", each looked up through `tr`). */
export function listOf(names: readonly string[], tr: (key: string, vars: string[]) => string = defaultJoin): string {
  let out = names[0] ?? "";
  for (let i = 1; i < names.length; i++)
    out = tr(i + 1 === names.length ? "%s and %s" : "%s, %s", [out, names[i] ?? ""]);
  return out;
}

/** "%s, %s" and "%s and %s" in English. */
function defaultJoin(key: string, vars: string[]): string {
  return key === "%s and %s" ? `${vars[0]} and ${vars[1]}` : `${vars[0]}, ${vars[1]}`;
}

/** The renderer's question as the menu asks it (status().question): its title, its sentence (a key and its values),
 *  the line under it, its two buttons' words (no first, then yes) and which is chosen first; null for none. `seconds`: the preview's left;
 *  `names`: the settings a restart applies, already in the menu's language. */
export function questionOf(question: string, seconds: number, names: string): {
  readonly title: string; readonly text: { key: string; vars: (number | string)[] }; readonly hint: string;
  readonly no: string; readonly yes: string; readonly yesDefault: boolean;
} | null {
  if (question === "keep")
    return { title: "Keep changes?", text: { key: "Restoring in %d seconds.", vars: [seconds] }, hint: "", no: "No",
      yes: "Yes", yesDefault: false };
  if (question === "restart")
    return { title: "Restart Needed", text: { key: "Restart to apply %s?", vars: [names] },
      hint: "Progress since your last save is lost.", no: "Later", yes: "Restart Now",
      yesDefault: true };
  return null;
}

/** The Mods tab's id among the renderer's tabs: its body is a slot the Mods tab mod (system/mods-tab) fills. */
export const MODS_TAB = "mods";

/** The tab shown: the one chosen (`chosen`, a tab's key), or the Mods tab while a mod's permission prompt waits
 *  (status().prompt), the tab that draws it; the renderer opens the menu for a prompt, and on another tab it was not
 *  there to answer. */
export function tabShown(chosen: string, prompt: boolean): string {
  return prompt ? MODS_TAB : chosen;
}
/** That slot's name. */
export const MODS_SLOT = "mods";
/** The most options a Choice takes (the UI channel's cap). */
export const CHOICES = 64;

/** A binding's slots and values (settings_host bind: host-sys bindings::slot). */
export const BIND = { pad: [0, 1], keys: [2, 3], toggle: 4 } as const;
/** The value that binds code to slot (null clears it), as the renderer's texts name an input. */
export const bindValue = (slot: number, code: number | null): number => (slot << 16) | (code ?? 0xffff);

/** The confirm dialog's words of the rows whose question has words of its own (its title, its yes; in English, for
 *  t): the Controls grid's Reset to defaults, and each binding's Reset. Any other row's are its label and its verb. */
export const DIALOG_WORDS: Readonly<Record<string, { readonly title: string; readonly yes: string }>> = {
  bindings_reset: { title: "Reset bindings?", yes: "Reset" },
};
/** The words of a binding's question when the input it takes is in use (in English, for t). */
export const SWAP_WORDS = { title: "Binding already in use", yes: "Rebind" } as const;

/** A row's confirm dialog's words, in English: its own (`DIALOG_WORDS`; a binding's Reset's), else null. */
export function dialogWords(d: SettingsHostDecl): { readonly title: string; readonly yes: string } | null {
  return DIALOG_WORDS[d.kind === "binding" ? "bindings_reset" : d.key] ?? null;
}

/** What a question's yes does. */
export type Then =
  | { readonly kind: "press" }
  | { readonly kind: "set"; readonly value: number }
  | { readonly kind: "bind"; readonly slot: number; readonly input: number | string | null };

/** A row's question before it acts. */
export interface Asking {
  readonly key: string;
  readonly title: string;
  readonly question: string;
  /** The yes button's text: the row's verb, or its label. */
  readonly yes: string;
  /** Yes is the answer chosen first (a binding's Swap); else Cancel is. */
  readonly yesDefault: boolean;
  readonly then: Then;
}

/** What is shown: a tab of the strip, a page a link opened (from that tab), a question in the page's stead. */
export interface View {
  readonly tab: number;
  /** The page a link opened, and the page that link was on (Back goes there; none: the tab). */
  readonly page: { readonly id: string; readonly label: string; readonly parent?: View["page"] } | null;
  readonly asking: Asking | null;
  /** How many times the tab was chosen again while shown (the Mods tab's slot's epoch: its filler back to its top). */
  readonly again?: number;
}

export const START: View = { tab: 0, page: null, asking: null };

/** The help shown while a row has the focus: its help, then the line about its value, then why it is locked. */
export function helpOf(d: SettingsHostDecl, s: SettingsHostRow): string {
  return [d.help, s.hint, s.locked].filter((t) => t !== "").join("\n\n");
}

/** A row's values from lo to hi in its steps, at most `most` (null past that). */
export function valuesOf(d: SettingsHostDecl, most: number, now?: number): number[] | null {
  const step = Math.max(d.step, 1);
  const out: number[] = [];
  for (let v = d.lo; v <= d.hi; v += step) {
    if (out.length === most)
      return null;
    if (v === now || !d.notPickable.includes(v))   // (a value shown only: while it is the value)
      out.push(v);
  }
  return out;
}

/** The limits whose "no limit" (their last value: Uncapped) is shown first; their values and ids stay as they are. */
export const NO_LIMIT_FIRST: ReadonlySet<string> = new Set(["frame_rate_cap"]);

/** The choices with a value shown last (its place among the declaration's): Menu theme's Classic. Their values and ids
 *  stay as they are. */
const SHOWN_LAST: ReadonlyMap<string, number> = new Map([["menu_theme", 1]]);

/** A choice's values in the order shown: its declaration's order (`shownOrder`, Render resolution's Auto then lowest to
 *  highest; a value it leaves out after the rest), a limit's "no limit" first (NO_LIMIT_FIRST), a value shown last
 *  (SHOWN_LAST), the rest as declared. `items` (the values' texts, say) follow `values`, one for one; the values keep
 *  their numbers, so the arrows step through the order shown and a pick sets the value it shows. */
export function shownOrder<T = number>(d: SettingsHostDecl, values: readonly number[],
  items: readonly T[] = values as unknown as readonly T[]): T[] {
  const order = d.shownOrder ?? [];
  if (order.length > 0) {
    const rank = (v: number) => { const at = order.indexOf(v); return at < 0 ? order.length : at; };
    return values.map((v, i) => ({ v, i })).sort((a, b) => rank(a.v) - rank(b.v) || a.i - b.i)
      .map(({ i }) => items[i]!);
  }
  return shownOrderOf(d, items);
}

function shownOrderOf<T>(d: SettingsHostDecl, values: readonly T[]): T[] {
  const last = SHOWN_LAST.get(d.key);
  if (last !== undefined && last < values.length)
    return [...values.slice(0, last), ...values.slice(last + 1), values[last]!];
  if (!NO_LIMIT_FIRST.has(d.key) || values.length < 2)
    return [...values];
  return [values[values.length - 1]!, ...values.slice(0, -1)];
}

/** A row's question, its yes doing `then`; `tr` puts the menu's own words in its language. */
export function askingOf(d: SettingsHostDecl, then: Then, tr: (english: string) => string = (e) => e): Asking {
  // (the old dialog's words where the row has its own: "Reset bindings?")
  const words = dialogWords(d);
  return { key: d.key, title: words ? tr(words.title) : d.label, question: d.confirm,
    yes: words ? tr(words.yes) : d.verb || d.label, yesDefault: false, then };
}

/** A binding's question ("F7 is used by Jump."): Rebind, chosen first, binds it anyway; Cancel changes nothing. */
export function swapOf(d: SettingsHostDecl, question: string, slot: number, input: number | string | null,
  tr: (english: string) => string = (e) => e): Asking {
  return { key: d.key, title: tr(SWAP_WORDS.title), question, yes: tr(SWAP_WORDS.yes), yesDefault: true,
    then: { kind: "bind", slot, input } };
}

/** A row's state: the renderer's for a row it answers, and shown for one it has no state for (a button, a link, a
 *  line); null for a row with a value and no state. */
export function rowState(d: SettingsHostDecl, s: SettingsHostRow | null): SettingsHostRow | null {
  if (s)
    return s;
  if (d.kind === "button" || d.kind === "link" || d.kind === "line")
    return { value: 0, shown: true, fixed: false, text: "", hint: "", locked: "" };
  return null;
}

/** A page's lines in order: a section (its heading) once it has a row shown, then each row shown. */
export type Line = { readonly heading: SettingsHostDecl } | { readonly row: SettingsHostDecl; readonly state: SettingsHostRow };

export function pageLines(decls: readonly SettingsHostDecl[], page: string,
  stateOf: (key: string) => SettingsHostRow | null): Line[] {
  const out: Line[] = [];
  let pending: SettingsHostDecl | null = null;
  for (const d of decls) {
    if (d.page !== page)
      continue;
    if (d.kind === "heading") {
      pending = d;
      continue;
    }
    if (d.kind === "tab" || d.kind === "page")
      continue;
    const s = rowState(d, stateOf(d.key));
    if (!s || !s.shown)
      continue;
    const withKey = d.kind === "link" ? SHOWN_WITH.get(d.key) : undefined;
    if (withKey !== undefined) {
      const w = stateOf(withKey);
      if (!w || !w.shown || w.value === 0)
        continue;
    }
    if (pending) {
      out.push({ heading: pending });
      pending = null;
    }
    out.push({ row: d, state: s });
  }
  return out;
}

/** The keys of a page's rows (the ones the game answers a state for: not the menu's own lines and links). */
export function pageKeys(decls: readonly SettingsHostDecl[], page: string): string[] {
  return decls.filter((d) => d.page === page && d.mod !== MENU_OWN && d.kind !== "heading" && d.kind !== "tab"
    && d.kind !== "page" && d.kind !== "question").map((d) => d.key);
}

/** The Play recording page's rows that say there is something to play: while none is shown, its empty line is. */
export const RECORDING_ROWS = ["stop_playback", "last_recording", "recording_1"] as const;

/** The tabs, in order. */
export function tabsOf(decls: readonly SettingsHostDecl[]): SettingsHostDecl[] {
  return decls.filter((d) => d.kind === "tab");
}

/** The focus keys a row's inputs have, in order (a test's parity with the old menu). */
export function focusKeys(d: SettingsHostDecl, s: SettingsHostRow, padSlots: boolean, toggle: boolean): string[] {
  switch (d.kind) {
    case "toggle": case "slider": case "text": case "keybind": case "button": case "link":
      return [d.key];
    case "choice":
      return d.verb ? [d.key, `${d.key}:press`] : [d.key];
    case "binding":
      return [...(padSlots ? [`${d.key}:pad0`, `${d.key}:pad1`] : []), `${d.key}:key2`, `${d.key}:key3`,
        ...(toggle ? [`${d.key}:toggle`] : []), `${d.key}:reset`];
    default:
      void s;
      return [];
  }
}
