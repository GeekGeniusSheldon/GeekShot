// What the menu shows, worked out from the settings' declarations and rows (longshot/settings-host) and the menu's own
// layout (layout.ts), apart from the drawing: the menu's tabs, pages, headings and lines in order, the values of a row,
// a row's help, a page's rows and sections, the questions asked first. Pure, so the drawing (main.tsx) and the tests
// read the same rules (docs/dev/reference/settings-declarations.md).

import type { SettingsHostDecl, SettingsHostRow } from "longshot/settings-host";
import { OWN, PAGES, PICK_VALUES, TABS } from "./layout.ts";
import type { Panel } from "./layout.ts";
import type { ModsEntry, ModsPlace } from "./mods.ts";
import { UPSCALER, effectiveDrsMinTwelfth, hasTwelfth, snapTwelfth, twelfthsOf, upscalerSpec } from "./upscaler_spec.ts";

export { UPSCALER };

/** The `mod` of a declaration the menu makes itself (a tab, a page, a heading, a link, one of its own lines). */
export const MENU_OWN = "@menu";

/** The links that show only while a row is shown and on (layout.ts `shownWith`), by the link's key; `any`: shown whatever
 *  the row's value (`whateverValue`). */
const SHOWN_WITH: ReadonlyMap<string, { readonly key: string; readonly any: boolean }> = new Map([...TABS, ...PAGES].flatMap((p) =>
  p.entries.flatMap((e) => ("link" in e && e.shownWith
    ? [[e.link, { key: e.shownWith, any: e.whateverValue === true }] as const] : []))));

/** The links' entries of the layout, by key. */
const LINKS = new Map([...TABS, ...PAGES].flatMap((p) => p.entries.flatMap((e) => ("link" in e ? [[e.link, e] as const] : []))));

/** The mods links show only while they run (layout.ts `withMod`), each once. */
export const LINK_MODS: readonly string[] = [...new Set([...LINKS.values()].flatMap((e) => (e.withMod ? [e.withMod] : [])))];

/** The mod a page needs running (the `withMod` of the link that opens it), undefined none. */
export const pageModOf = (page: string): string | undefined =>
  [...LINKS.values()].find((e) => e.opens === page && e.withMod)?.withMod;

/** Any mod runs, as pageLines takes it when it is not told (the tests' pure calls). */
const ALL_RUN = (_id: string) => true;

/** The row whose value a line shows: a link's (layout.ts `value`) or a picking button's (PICK_VALUES); undefined none. */
export function valueKeyOf(d: SettingsHostDecl): string | undefined {
  if (d.kind === "link")
    return LINKS.get(d.key)?.value;
  return d.kind === "button" && d.picks ? PICK_VALUES[d.key] : undefined;
}

/** The page whose rows a link counts (layout.ts `count`); undefined none. */
export const countPageOf = (d: SettingsHostDecl): string | undefined =>
  (d.kind === "link" ? LINKS.get(d.key)?.count : undefined);

/** Whether a page's rows are drawn as a Checklist (layout.ts `checklist`). */
export const isChecklist = (page: string): boolean => PAGES.some((p) => p.key === page && p.checklist === true);
/** The slot a system mod fills on a page (layout.ts `slot`), undefined for a page of rows. */
export const slotOf = (page: string): string | undefined => PAGES.find((p) => p.key === page)?.slot;
/** The slots whose filler opens pages of its own in them (layout.ts `filler`): slot, filler. */
export const SLOT_FILLERS: readonly (readonly [string, string])[] = PAGES.flatMap((p) => (p.slot && p.filler
  ? [[p.slot, p.filler] as const] : []));

/** "3 / 11": how many of the rows are on (a toggle on, a count or a level past 0), of those shown; "" while any is not
 *  read, locked, or none is shown. */
export function ownedOf(states: readonly (SettingsHostRow | null)[]): string {
  let on = 0, of = 0;
  for (const s of states) {
    if (!s || s.locked !== "")
      return "";
    if (s.shown) {
      of++;
      on += s.value !== 0 ? 1 : 0;
    }
  }
  return of ? `${on} / ${of}` : "";
}

/** The rows a link shows with only while they are on (SHOWN_WITH's): a page's layout changes with their value, not only with
 *  what is shown. */
export const SHOWN_WITH_ROWS: ReadonlySet<string> = new Set([...SHOWN_WITH.values()].filter((w) => !w.any).map((w) => w.key));

/** The flags of a declaration of the menu's own: none (one object for all of them). */
const OWN_FLAGS: SettingsHostDecl["flags"] = Object.freeze({ restart: false, presetExempt: false, stopsAtEnds: false,
  wraps: false, commitOnRelease: false, hints: false, game: false });
const NONE: readonly never[] = Object.freeze([]);

/** A declaration of the menu's own: a tab, a page, a heading, a link or a line, its label in the menu's language. */
function own(kind: "tab" | "page" | "heading" | "link" | "line", key: string, page: string, section: string,
  label: string, opens = "", help = "", at?: { after?: string; before?: string; order?: number }): SettingsHostDecl {
  return { key, page, section, kind, label, help, lo: 0, hi: 0, step: 1, default: 0, choices: NONE, opens,
    choiceHints: NONE, verb: "", confirm: "", picks: "", headings: NONE, unit: null, displayScale: null, mod: MENU_OWN, after: at?.after ?? null,
    before: at?.before ?? null, order: at?.order ?? 0, notPickable: NONE, shownOrder: NONE, presets: NONE, flags: OWN_FLAGS };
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
  for (let i = 0; i < onPage.length; i++)
    last.set(onPage[i]!.key, i);
  for (let i = 0; i < onPage.length; i++) {
    const d = onPage[i]!;
    if (d.mod !== MENU_OWN && last.get(d.key) === i)
      lines.push(d);
  }
  const byKey = new Map<string, SettingsHostDecl>();
  for (const d of lines)
    byKey.set(d.key, d);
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
  const sections = new Set<string>();
  for (const h of headings)
    sections.add(h.key);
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

/** The pages that hold a tab's section (layout.ts `from`), by page. */
const FROM = new Map(PAGES.flatMap((p) => (p.from ? [[p.key, p.from] as const] : [])));

/** The tab or page whose declarations hold a page's rows: its tab's for a page of a tab's section, else its own. */
export const sourceOf = (page: string): string => FROM.get(page)?.tab ?? page;

/** The declarations with each row on the page it is laid out on: a row of a section a page holds (`from`), and a row
 *  placed after or before one that is there (or a link of that page), on that page; every other where its place says.
 *  The row's section is the page's top when it named the section the page holds. */
function moved(decls: readonly SettingsHostDecl[]): SettingsHostDecl[] {
  const tabs = new Set([...FROM.values()].map((f) => f.tab));
  const byKey = new Map(decls.filter((d) => tabs.has(d.page) && d.mod !== MENU_OWN).map((d) => [d.key, d]));
  // (the layout's own links of those pages, which a row may be placed after or before)
  const linkAt = new Map([...FROM.keys()].flatMap((key) => PAGES.find((p) => p.key === key)!.entries
    .flatMap((e) => ("link" in e ? [[e.link, key] as const] : []))));
  const pageOf = (d: SettingsHostDecl, seen: Set<string>): string => {
    seen.add(d.key);
    const anchor = d.after ?? d.before;
    if (anchor && !seen.has(anchor)) {
      const row = byKey.get(anchor);
      if (row && row.page === d.page)
        return pageOf(row, seen);
      const link = linkAt.get(anchor);
      if (link && sourceOf(link) === d.page)
        return link;
      // (a link of the tab's own: the row stays with it)
      if (!row && TABS.find((t) => t.key === d.page)?.entries.some((e) => "link" in e && e.link === anchor))
        return d.page;
    }
    for (const [key, from] of FROM)
      if (from.tab === d.page && from.section === d.section)
        return key;
    return d.page;
  };
  return decls.map((d) => {
    if (!tabs.has(d.page) || d.mod === MENU_OWN)
      return d;
    const page = pageOf(d, new Set());
    return page === d.page ? d : { ...d, page, section: d.section === FROM.get(page)!.section ? "" : d.section };
  });
}

/** The menu as it lays it out: its tabs and pages first, then each one's lines in order (`panelLines`), from the
 *  settings' declarations (`decls`, keyed by .ini key, each on the page its place names) and the menu's own layout
 *  (layout.ts). `tr` puts the layout's English in the menu's language. */
export function laidOut(decls: readonly SettingsHostDecl[], tr: (english: string) => string, only?: string | null):
  SettingsHostDecl[] {
  const out: SettingsHostDecl[] = [];
  for (const p of TABS)
    out.push(own("tab", p.key, "", "", tr(p.label)));
  for (const p of PAGES)
    out.push(own("page", p.key, "", "", tr(p.label)));
  if (only !== undefined) {
    if (only === null)
      return out;
    // (a tab's declarations hold its sections' pages' rows too: those pages are laid out with it, the rows moved to
    //  them first; every other page's rows are where their places say)
    const shared = FROM.has(only) || [...FROM.values()].some((f) => f.tab === only);
    const rows = shared ? moved(decls) : decls;
    for (const panel of [...TABS, ...PAGES]) {
      if (panel.key !== only && panel.from?.tab !== only)
        continue;
      const onPage: SettingsHostDecl[] = [];
      for (const d of rows)
        if (d.page === panel.key)
          onPage.push(d);
      for (const d of panelLines(panel, onPage, tr))
        out.push(d);
    }
    return out;
  }
  const byPage = new Map<string, SettingsHostDecl[]>();
  for (const d of moved(decls)) {
    const list = byPage.get(d.page);
    if (list)
      list.push(d);
    else
      byPage.set(d.page, [d]);
  }
  for (const p of TABS)
    for (const d of panelLines(p, byPage.get(p.key) ?? [], tr))
      out.push(d);
  for (const p of PAGES)
    for (const d of panelLines(p, byPage.get(p.key) ?? [], tr))
      out.push(d);
  return out;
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
/** The most values a slider's row shows as a Slider of texts, and a range's row as a Choice: more make a plain slider. */
export const CHOICES = 64;
/** The most options a choice's row takes as a Choice (the UI's cap, game/crates/ui caps.rs OPTIONS, which is a
 *  manifest's OPTIONS_MAX): each of a mod's options reachable by its label. */
export const CHOICE_OPTIONS = 1024;
/** The most values the row of `d` shows as a Choice: a choice's every option, a range's CHOICES. */
export const choiceMost = (d: { readonly kind: string }): number => d.kind === "choice" ? CHOICE_OPTIONS : CHOICES;

/** The shortcuts a press in the game's window fires, from its key presses (Open menu, the Command palette and
 *  Fast-forward's toggle): no mouse button comes there, so none is their key. */
const KEYS_ONLY = new Set(["menu_shortcut", "command_palette_key", "fast_forward_trigger"]);

/** Whether a keybind row takes the key a Keybind captured (`""`: none, always): a mouse button is none of the shortcuts
 *  in KEYS_ONLY. */
export const takesKey = (row: string, name: string): boolean => !(KEYS_ONLY.has(row) && name.startsWith("Mouse"));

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

/** The power menu's dialog: what follows the save (null: a Save alone), the question asked first, and the save request
 *  waited for (`status().save.run`; null while the question is up). */
export interface Power {
  readonly then: "restart" | "quit" | null;
  readonly question: string;
  readonly run: number | null;
}

/** The id of the page a picking button's row opens (the button's `picks`), over the page `page` it is on. */
export const pickPage = (page: string, button: string) => `pick:${page}:${button}`;
/** That id's page and button; null for another page. */
export function pickOf(id: string): { readonly page: string; readonly button: string } | null {
  const [kind, page, button] = id.split(":");
  return kind === "pick" && page && button ? { page, button } : null;
}

/** A binding's own page, its … button's on the Bindings page: `binding:<row key>` (a game control's or a shortcut's),
 *  or `binding:@mod:<mod id>:<setting>` (a mod's keybind); what follows `binding:`, null for another page. */
export function bindingOf(id: string): string | null {
  return id.startsWith("binding:") ? id.slice("binding:".length) : null;
}

/** A mod's keybind's own page's binding (bindingOf): its mod's id and its setting's, null for a row's. */
export function modBindingOf(binding: string): { readonly modId: string; readonly action: string } | null {
  if (!binding.startsWith("@mod:"))
    return null;
  const rest = binding.slice("@mod:".length);
  const at = rest.lastIndexOf(":");
  return at > 0 ? { modId: rest.slice(0, at), action: rest.slice(at + 1) } : null;
}

/** The tabs' and pages' declarations a search reads: each tab's and page's own, once (a page of a tab's section is its
 *  tab's). Not the Mods tab's, which has none: what the search finds there is mods.ts's. */
export const SEARCHED: readonly string[] = [...new Set([...TABS, ...PAGES]
  .filter((p) => p.key !== "mods").map((p) => p.from?.tab ?? p.key))];

/** A setting a search can find, and the tab's or page's it is on (searchIndex says where that is), or a thing of the
 *  Mods tab's (`mods`; its panel, heading and focus ""). */
export interface Found {
  /** Its key (a result's, once). */
  readonly id: string;
  readonly label: string;
  /** What the search reads after the label and `keywords`: its help, its hint now, its options' hints. */
  readonly help: string;
  /** What a result shows as its help. */
  readonly tip: string;
  /** Its key's words and, for a link, its page's (English, found in any menu language), then its options' names. */
  readonly keywords: string;
  /** The tab or page of the layout it is on, and its heading there ("" none). */
  readonly panel: string;
  readonly heading: string;
  /** The focus key of its input there. */
  readonly focus: string;
  readonly mods?: ModsEntry;
}

/** Where a result is. */
export interface Place {
  /** Its tab's place in the strip, and the page it is on (null: the tab's own). */
  readonly tab: number;
  readonly page: View["page"];
  /** Its tab, pages and heading, in the menu's language ("Graphics › HDR"). */
  readonly path: string;
  /** The Mods tab's: the page and control system/mods-tab is told to show. */
  readonly to?: ModsPlace;
}

/** What a search takes of one page it reads (SEARCHED): its rows and links, and where its links lead. */
export interface SearchPart {
  readonly entries: readonly Found[];
  readonly links: readonly { readonly opens: string; readonly panel: string; readonly label: string }[];
  /** `<mod>:<key>` of every setting declared on those pages, shown or not: the Mods tab's entry for one is left out. */
  readonly declared?: readonly string[];
}

/** Some of the Mods tab's entries as a part of the index. */
export function modsPart(entries: readonly ModsEntry[]): SearchPart {
  return {
    entries: entries.map((e) => ({ id: e.id, label: e.label, help: e.help, tip: e.help, keywords: e.keywords,
      panel: "", heading: "", focus: "", mods: e })),
    links: [],
  };
}

/** What a search reads of a row's values beside its help: its options' names, and their hints with the row's hint now.
 *  The options offered here, and the one it has: not one this PC cannot pick. */
export function optionTexts(d: SettingsHostDecl, now: SettingsHostRow | null): { names: string; hints: string } {
  const names: string[] = [];
  const hints: string[] = [];
  if (d.kind === "choice")
    d.choices.forEach((name, i) => {
      const v = d.lo + i;
      if (v !== now?.value && (d.notPickable.includes(v) || v > d.hi))
        return;
      names.push(name);
      hints.push(d.choiceHints[i] ?? "");
    });
  // (a slider with presets: their names and hints, as a choice's)
  for (const p of d.presets ?? []) {
    names.push(p.label);
    hints.push(p.hint);
  }
  hints.push(now?.hint ?? "");
  return { names: names.join(" "), hints: hints.join(" ") };
}

/** The rows and links of the page `source` (SEARCHED), from its declarations laid out: those shown (as the pages show
 *  them: `stateOf`), on its own tab or page and on those of its sections. `skip` are rows on no page. A page at a
 *  time, so a search's index is made over several frames. */
export function searchPart(source: string, decls: readonly SettingsHostDecl[],
  stateOf: (key: string) => SettingsHostRow | null, skip: readonly string[], runs: (id: string) => boolean = ALL_RUN):
  SearchPart {
  const entries: Found[] = [];
  const links: { opens: string; panel: string; label: string }[] = [];
  for (const panel of [...TABS, ...PAGES]) {
    if (sourceOf(panel.key) !== source)
      continue;
    let heading = "";
    if (pageModOf(panel.key) !== undefined && !runs(pageModOf(panel.key)!))
      continue;
    for (const line of pageLines(decls, panel.key, stateOf, runs)) {
      if ("heading" in line) {
        heading = line.heading.label;
        continue;
      }
      const row = line.row;
      if (row.kind === "link")
        links.push({ opens: row.opens, panel: panel.key, label: row.label });
      if (row.kind === "line" || skip.includes(row.key))
        continue;
      // (a binding's and a keybind's focus key is its key's cell's, BindingRow's)
      const options = optionTexts(row, stateOf(row.key));
      entries.push({ id: row.key, label: row.label, help: `${row.help} ${options.hints}`, tip: row.help,
        keywords: `${`${row.key} ${row.opens}`.replace(/[_:-]+/g, " ")} ${options.names}`,
        panel: panel.key, heading, focus: row.key });
    }
  }
  return { entries, links,
    declared: decls.filter((d) => d.mod !== MENU_OWN).map((d) => `${d.mod}:${d.key}`) };
}

/** Every row and link a search can find in the pages read (`parts`), those on a page a shown link leads to, and where
 *  each is, with the Mods tab's entries (modsPart): not one that is a setting a page read declares, and Longshot's own
 *  mods' only once `whole` (every page read: until then which of them are rows is not known). `tr` puts the tabs'
 *  titles in the menu's language. */
export function searchIndex(parts: readonly SearchPart[], tr: (english: string) => string, whole = true):
  { readonly items: readonly Found[]; readonly placeOf: (f: Found) => Place } {
  const parent = new Map<string, { readonly panel: string; readonly label: string }>();
  for (const part of parts)
    for (const link of part.links)
      if (!parent.has(link.opens))
        parent.set(link.opens, link);
  // (a page's tab and the pages down to it, null for one no shown link leads to: worked out once a page)
  type Way = { readonly tab: number; readonly pages: readonly { id: string; label: string }[] } | null;
  const ways = new Map<string, Way>();
  const wayTo = (panel: string): Way => {
    let way = ways.get(panel);
    if (way !== undefined)
      return way;
    const tab = TABS.findIndex((x) => x.key === panel);
    const up = parent.get(panel);
    ways.set(panel, null);   // (links in a ring lead nowhere)
    const above = tab < 0 && up ? wayTo(up.panel) : null;
    way = tab >= 0 ? { tab, pages: [] }
      : above ? { tab: above.tab, pages: [...above.pages, { id: panel, label: up!.label }] } : null;
    ways.set(panel, way);
    return way;
  };
  const places = new Map<Found, Place>();
  const declared = new Set<string>();
  for (const part of parts)
    for (const row of part.declared ?? [])
      declared.add(row);
  const listed = (e: Found) => e.mods
    ? (whole || !e.mods.late) && !(e.mods.row !== undefined && declared.has(e.mods.row))
    : wayTo(e.panel) !== null;
  const modsTab = TABS.findIndex((x) => x.key === MODS_TAB);
  return {
    items: parts.flatMap((part) => part.entries.filter(listed)),
    placeOf: (f) => {
      let place = places.get(f);
      if (!place && f.mods)
        places.set(f, place = { tab: modsTab, page: null, path: f.mods.path, to: f.mods.to });
      if (!place) {
        const at = wayTo(f.panel)!;
        places.set(f, place = { tab: at.tab,
          page: at.pages.reduce<View["page"]>((under, p) => ({ id: p.id, label: p.label, parent: under }), null),
          path: [tr(TABS[at.tab]!.label), ...at.pages.map((p) => p.label), ...(f.heading ? [f.heading] : [])]
            .join(" › ") });
      }
      return place;
    },
  };
}

/** What is shown: a tab of the strip, a page a link opened (from that tab), a question in the page's stead. */
export interface View {
  readonly tab: number;
  /** The page a link opened, and the page that link was on (Back goes there; none: the tab). */
  readonly page: { readonly id: string; readonly label: string; readonly parent?: View["page"] } | null;
  readonly asking: Asking | null;
  /** The power menu's dialog, shown. */
  readonly power?: Power | null;
  /** How many times the tab was chosen again while shown (the Mods tab's slot's epoch: its filler back to its top). */
  readonly again?: number;
  /** The focus key of the control a search's result led to, which takes the focus as its page shows it. */
  readonly target?: string;
}

export const START: View = { tab: 0, page: null, asking: null };

/** The rows whose hint may lead their help box ({@link leadOf}), `<mod>:<key>`: Longshot's own Frame gen. multiplier,
 *  for MFG Unlocker's line (api facts.rs mfg_unlocker_line). Any other row's hint is shown as it is, a `^` and all. */
const HINT_LEADS = new Set(["system/graphics:frame_generation_multiplier"]);

/** Whether row `d`'s hint may lead its help box ({@link HINT_LEADS}). */
export function hintLeads(d: { readonly mod: string; readonly key: string }): boolean {
  return HINT_LEADS.has(`${d.mod}:${d.key}`);
}

/** The help shown while a row has the focus: its help, then the line about its value, then why it is locked, in the
 *  help box's bytes (a help a mod declares fits on its own, but not always in another language with the other two:
 *  Game frame rate cap's in Russian, #3101), the help cut rather than the other two. On a row of {@link HINT_LEADS}, a
 *  paragraph of the line about its value that starts with `^` comes first instead, under the row's name, the `^` left
 *  out ({@link leadOf}). */
export function helpOf(d: SettingsHostDecl, s: SettingsHostRow): string {
  if (!hintLeads(d))
    return fitHelp(d.help, [s.hint, s.locked]);
  const { lead, rest } = leadOf(s.hint);
  return fitHelp(d.help, [rest, s.locked], lead);
}

/** A hint's paragraphs that start with `^` (`lead`, the `^` left out) and the others (`rest`), each in its order. */
export function leadOf(hint: string): { lead: string; rest: string } {
  const paras = hint.split("\n\n");
  return {
    lead: paras.filter((p) => p.startsWith("^")).map((p) => p.slice(1)).join("\n\n"),
    rest: paras.filter((p) => !p.startsWith("^")).join("\n\n"),
  };
}

/** The most bytes of UTF-8 an input's `help` takes (the UI refuses more: `longshot/ui`'s create faults). */
export const HELP_BYTES = 1024;

/** `s`'s length in bytes of UTF-8, as the UI counts it. */
export function utf8Bytes(s: string): number {
  let n = 0;
  for (const ch of s) {
    const c = ch.codePointAt(0)!;
    n += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
  }
  return n;
}

/** `s` in `max` bytes: whole when it fits, else cut on a character (on a space when one is in its second half) and
 *  ended with "…". */
function cutTo(s: string, max: number): string {
  if (utf8Bytes(s) <= max)
    return s;
  let out = "", n = 0;
  for (const ch of s) {
    const b = utf8Bytes(ch);
    if (n + b > max - 3)   // (room for the "…", 3 bytes)
      break;
    out += ch;
    n += b;
  }
  const space = out.search(/\s\S*$/);
  return (space > out.length / 2 ? out.slice(0, space) : out).trimEnd() + "…";
}

/** The most bytes of UTF-8 an input's `label` takes (the UI refuses more: `longshot/ui`'s create faults). */
const LABEL_BYTES = 256;

/** The most bytes of UTF-8 an input's `focusKey` and a page's `page` take (the UI refuses more, as a longer label). */
const KEY_BYTES = 128;

/** `s` as an input's `label`: whole when it fits {@link LABEL_BYTES}, else cut on a character ({@link cutTo}). */
export function fitLabel(s: string): string {
  return cutTo(s, LABEL_BYTES);
}

/** The most bytes of UTF-8 a mod's setting's `label` takes in its manifest (docs/modding/settings.md); the mod's
 *  strings may translate it to more. */
const MOD_LABEL_BYTES = 128;

/** A mod's setting's or keybind's label, as written or translated, in {@link MOD_LABEL_BYTES}: cut on a character
 *  ({@link cutTo}), so a label that puts its mod's name or a word beside it keeps room for them. */
export function modLabel(s: string): string {
  return cutTo(s, MOD_LABEL_BYTES);
}

/** A mod's `name`, then `after` it, as an input's `label` with room for `more` after it (what a label made of it adds:
 *  the … button's ": More"): the name cut on a character to the room the rest leaves, `after` whole. */
export function namedLabel(name: string, after: string, more = ""): string {
  return cutTo(name, LABEL_BYTES - utf8Bytes(after) - utf8Bytes(more)) + after;
}

/** `key` as an input's `focusKey` or a page's `page`, with room for `more` after it (what is put after it: a
 *  BindingRow's `:pad` and `:more`, a keybind page's `:clear`): whole when it fits {@link KEY_BYTES}, else cut and
 *  ended with `#` and a hash of the whole (FNV-1a), so a mod's long id still keys its own input and page, the same each
 *  frame. */
export function fitKey(key: string, more = ""): string {
  const room = KEY_BYTES - utf8Bytes(more);
  if (utf8Bytes(key) <= room)
    return key;
  let hash = 0x811c9dc5;
  for (let i = 0; i < key.length; i++)
    hash = Math.imul(hash ^ key.charCodeAt(i), 0x01000193);
  const tag = `#${(hash >>> 0).toString(16).padStart(8, "0")}`;
  return cutTo(key, room - tag.length) + tag;
}

/** A help box's text: `lead` (none by default), then `first`, then the `kept` lines given (the empty ones left out),
 *  each after a blank line, in {@link HELP_BYTES}; `first` is cut to the room `lead` and the kept lines leave, and only
 *  when they alone are too long is the whole cut at its end. */
export function fitHelp(first: string, kept: readonly string[], lead = ""): string {
  const tail = kept.filter((t) => t !== "").join("\n\n");
  const all = [lead, first, tail].filter((t) => t !== "").join("\n\n");
  // (a UTF-16 unit is 3 bytes of UTF-8 at most, a pair 4: short text fits uncounted, and most fits counted once)
  if (all.length * 3 <= HELP_BYTES || utf8Bytes(all) <= HELP_BYTES)
    return all;
  const room = HELP_BYTES - (tail === "" ? 0 : utf8Bytes(tail) + 2) - (lead === "" ? 0 : utf8Bytes(lead) + 2);
  // (less room than a few words: the lead and the kept lines alone)
  const head = first === "" || room < 32 ? "" : cutTo(first, room);
  return cutTo([lead, head, tail].filter((t) => t !== "").join("\n\n"), HELP_BYTES);
}

/** Exact rounded display percent for a canonical twelfth (`4..=12` -> `33..=100`; `0` otherwise). */
export function percentOfTwelfth(twelfth: number): number {
  return twelfth >= 4 && twelfth <= 12 ? Math.floor((twelfth * 100 + 6) / 12) : 0;
}

/** Whether engine `v` of the Upscaler row runs here. */
function upscalerRuns(d: SettingsHostDecl, v: number): boolean {
  return !d.notPickable.includes(v);
}

/** The Upscaler row's texts for its engines `values` (their names `texts`): one that does not run here, listed only
 *  while it is the one chosen, says so (Auto picks by the card, and NVIDIA's runtime may still refuse it). */
export function upscalerLabels(d: SettingsHostDecl, values: readonly number[], texts: readonly string[],
  say: (english: string, vars: string[]) => string): string[] {
  return texts.map((text, i) => upscalerRuns(d, values[i]!) ? text : say("%s (not available)", [text]));
}

/** The Upscaler (`dlss`) row's values as it lists them: Off first, then the engines (Game's own, DLSS, FSR 3.1,
 *  FSR 4, XeSS, GSR 2, MAKO), each that runs here (`d.notPickable` leaves out the others, except `now`). */
export function upscalerEngines(d: SettingsHostDecl, now: number): number[] {
  const out: number[] = [];
  for (let v = d.lo; v <= d.hi; v++) {
    // (an engine that does not run here: listed only while it is the one chosen, as every row's value shown only)
    if (v === now || upscalerRuns(d, v))
      out.push(v);
  }
  // (Off is shown first; the values keep their numbers)
  return [...out.filter((v) => v === UPSCALER.OFF), ...out.filter((v) => v !== UPSCALER.OFF)];
}

/** Supported fixed `resolution` stop twelfths for `upscaler` in strictly ascending scale order. */
export function resolutionStops(upscaler: number): readonly number[] {
  return twelfthsOf(upscalerSpec(upscaler).manualTwelfths);
}

/** Nearest supported fixed `resolution` twelfth for `upscaler`, matching `upscaler_rows.h` `snap_render`. */
export function snapRenderResolution(upscaler: number, twelfth: number): number {
  return snapTwelfth(upscalerSpec(upscaler).manualTwelfths, twelfth);
}

/** Fixed Render resolution default twelfth when Dynamic resolution is Off (`engine_rules.rs`: 8/12 = 67%). */
export const FIXED_RESOLUTION_DEFAULT = 8;

/** Pickable fixed `resolution` stop twelfths for `upscaler` in ascending order, respecting `d.notPickable`. */
export function resolutionStopValues(d: SettingsHostDecl, upscaler: number, now?: number): number[] {
  const snappedNow = now !== undefined ? snapRenderResolution(upscaler, now) : undefined;
  const out: number[] = [];
  for (const v of resolutionStops(upscaler)) {
    if (v === snappedNow || !d.notPickable.includes(v))
      out.push(v);
  }
  return out;
}

/** One displayed fixed Render resolution choice. */
export interface ResolutionChoice {
  readonly label: string;
  /** Target canonical `resolution` twelfth (`4..=12`). */
  readonly resolution: number;
  /** Resulting renderer render scale in percent (33..100), matching `snap_render` / `effective_resolution_scale`. */
  readonly percent: number;
}

/** Displayed fixed Render resolution choices and active index for `upscaler` (`dlss` value), matching C++ `snap_render`.
 *  `100%` (twelfth 12) appends ` (${nativeAaLabel})` when the engine has a Native AA label (`DLAA`, `FSR 4 Native AA`,
 *  `XeSS Native AA`; kept untranslated as proper names). */
export function resolutionChoices(
  d: SettingsHostDecl,
  upscaler: number,
  now?: number,
  stopLabels?: readonly string[],
): { readonly choices: readonly ResolutionChoice[]; readonly index: number } {
  const spec = upscalerSpec(upscaler);
  const snappedNow = now !== undefined ? snapRenderResolution(upscaler, now) : undefined;
  const stops = resolutionStopValues(d, upscaler, now);
  const choices: ResolutionChoice[] = [];
  for (let i = 0; i < stops.length; i++) {
    const v = stops[i]!;
    const pct = percentOfTwelfth(v);
    const base = stopLabels?.[i] ?? d.choices[v - d.lo] ?? `${pct}%`;
    const label = v === 12 && spec.nativeAaLabel !== null ? `${base} (${spec.nativeAaLabel})` : base;
    choices.push({ label, resolution: v, percent: pct });
  }
  let index = 0;
  if (snappedNow !== undefined) {
    const found = choices.findIndex((c) => c.resolution === snappedNow);
    index = found >= 0 ? found : 0;
  }
  return { choices, index };
}

/** Pickable `drs_min_scale` option indices (`0..=5`, mapping to twelfths `4..=9`) supported by `upscaler`. */
export function drsMinStops(upscaler: number): readonly number[] {
  const mask = upscalerSpec(upscaler).supportedTwelfths;
  const out: number[] = [];
  for (let opt = 0; opt <= 5; opt++) {
    if (hasTwelfth(mask, opt + 4))
      out.push(opt);
  }
  return out;
}

/** Effective `drs_min_scale` option index (`0..=5`) for `savedOpt` under `upscaler`, matching C++/Rust `effective_drs_min_twelfth`. */
export function effectiveDrsMin(upscaler: number, savedOpt: number): number {
  const savedTwelfth = savedOpt >= 0 && savedOpt <= 5 ? savedOpt + 4 : 6;
  return effectiveDrsMinTwelfth(upscalerSpec(upscaler), savedTwelfth) - 4;
}

/** Filtered `Dynamic res. min.` choices and active index for `upscaler`, highlighting the effective floor when `savedOpt`
 *  is unsupported on the active engine without mutating the saved disk preference. */
export function drsMinChoices(
  d: SettingsHostDecl,
  upscaler: number,
  savedOpt: number,
  _s?: SettingsHostRow,
  stopLabels?: readonly string[],
): { readonly values: readonly number[]; readonly options: readonly string[]; readonly index: number } {
  const values = drsMinStops(upscaler);
  const options = values.map((v, i) => stopLabels?.[i] ?? d.choices[v - d.lo] ?? `${percentOfTwelfth(v + 4)}%`);
  const eff = effectiveDrsMin(upscaler, savedOpt);
  const found = values.indexOf(eff);
  return { values, options, index: found >= 0 ? found : 0 };
}

/** A row's values from lo to hi in its steps, at most `most` (null past that). */
export function valuesOf(d: SettingsHostDecl, most: number, now?: number, upscaler?: number): number[] | null {
  if (d.key === "resolution" && d.lo === 4 && d.hi === 12 && upscaler !== undefined) {
    const out: number[] = [];
    for (const v of resolutionStops(upscaler)) {
      if (out.length === most)
        return null;
      if (v === now || !d.notPickable.includes(v))
        out.push(v);
    }
    return out;
  }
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

/** How many of Menu theme's choices are built in: the mods' themes come after them. */
const BUILT_IN_THEMES = 3;

/** A choice's values in the order shown: its declaration's order (`shownOrder`, Render resolution's Auto then lowest to
 *  highest; a value it leaves out after the rest), a limit's "no limit" first (NO_LIMIT_FIRST), Menu theme's
 *  Classic after the Modern ones, the rest as declared. `items` (the values' texts, say) follow `values`, one for one; the values keep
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
  // (Menu theme: Classic after the two Modern ones, before the mods' themes; the values keep their numbers)
  if (d.key === "menu_theme" && values.length >= BUILT_IN_THEMES)
    return [values[0]!, values[2]!, values[1]!, ...values.slice(BUILT_IN_THEMES)];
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

/** The Output resolution, and Custom output size: drawn by the Output resolution's row, under it, while that is Custom
 *  or Custom was just picked (rows.tsx OutputResRow), never as a line of its own; a page's lines (the search's) have
 *  it while the Output resolution is Custom (`customShown`). */
export const OUTPUT_RES = "output_res";
export const CUSTOM_OUTPUT_SIZE = "custom_output_size";

/** Whether the Output resolution is Custom (its order's first, a size of the player's own: not `notPickable`), so
 *  Custom output size's field shows. */
function customShown(decls: readonly SettingsHostDecl[], stateOf: (key: string) => SettingsHostRow | null): boolean {
  const out = decls.find((x) => x.key === OUTPUT_RES);
  const custom = out?.shownOrder?.[0];
  return out !== undefined && custom !== undefined && !out.notPickable.includes(custom)
    && stateOf(OUTPUT_RES)?.value === custom;
}

/** A page's lines in order: a section (its heading) once it has a row shown, then each row shown. */
export type Line = { readonly heading: SettingsHostDecl } | { readonly row: SettingsHostDecl; readonly state: SettingsHostRow };

export function pageLines(decls: readonly SettingsHostDecl[], page: string,
  stateOf: (key: string) => SettingsHostRow | null, runs: (id: string) => boolean = ALL_RUN): Line[] {
  const out: Line[] = [];
  let pending: SettingsHostDecl | null = null;
  // (a choice a button picks from is that button's page, not a row of its own)
  const picked = new Set(decls.filter((d) => d.page === page && d.picks).map((d) => d.picks));
  for (const d of decls) {
    if (d.page !== page)
      continue;
    if (d.kind === "heading") {
      pending = d;
      continue;
    }
    if (d.kind === "tab" || d.kind === "page" || picked.has(d.key))
      continue;
    if (d.key === CUSTOM_OUTPUT_SIZE && !customShown(decls, stateOf))
      continue;
    const s = rowState(d, stateOf(d.key));
    if (!s || !s.shown)
      continue;
    // (a link to a page of the tab's section: only while that page has a row to show)
    if (d.kind === "link" && FROM.has(d.opens) && !decls.some((x) => x.page === d.opens && x.mod !== MENU_OWN
      && rowState(x, stateOf(x.key))?.shown))
      continue;
    // (a link to the pages a mod draws: only while it runs)
    const mod = d.kind === "link" ? LINKS.get(d.key)?.withMod : undefined;
    if (mod !== undefined && !runs(mod))
      continue;
    const withKey = d.kind === "link" ? SHOWN_WITH.get(d.key) : undefined;
    if (withKey !== undefined) {
      const w = stateOf(withKey.key);
      if (!w || !w.shown || (!withKey.any && w.value === 0))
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

/** The keys of a page's rows (the ones the game answers a state for: not the menu's own lines and links), a tab's with
 *  its sections' pages' (its links to them show while they have a row to show). */
export function pageKeys(decls: readonly SettingsHostDecl[], page: string): string[] {
  return decls.filter((d) => sourceOf(d.page) === page && d.mod !== MENU_OWN && d.kind !== "heading" && d.kind !== "tab"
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
