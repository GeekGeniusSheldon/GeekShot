// What the search finds of the Mods tab (longshot/mods-host's tab, as system/mods-tab draws it): each mod by its name
// and id, its settings and permissions, the cheats its folder or another brings, the keybinds, commands and HUD roots,
// and the lines that open those pages. Each says where system/mods-tab shows it: its page and the focus key of the
// control there, sent to it as the menu's event `goto` (main.tsx) when the result is chosen. Pure, so the tests and
// the drawing read the same. The focus keys are system/mods-tab's (src/main.tsx): change them together.

import type { ModsHostMod, ModsHostSetting, ModsHostTab } from "longshot/mods-host";

/** A page of the Mods tab (system/mods-tab's own names). */
export type ModsPage =
  | { readonly kind: "list" }
  | { readonly kind: "mod"; readonly id: string }
  | { readonly kind: "keybinds" }
  | { readonly kind: "commands" }
  | { readonly kind: "hud" };

/** What the menu's `goto` event carries: the Mods tab's page and the focus key of the control on it. */
// (a type, not an interface: it is an event's data, which an interface's open shape cannot be)
export type ModsPlace = {
  readonly page: ModsPage;
  readonly focus: string;
};

/** One thing of the Mods tab a search can find. */
export interface ModsEntry {
  readonly id: string;
  readonly label: string;
  readonly help: string;
  readonly keywords: string;
  /** Where it is, in the menu's language ("Mods › Plain Test"). */
  readonly path: string;
  readonly to: ModsPlace;
  /** `<mod>:<key>` of the setting it is: not listed when a row of the menu is that setting (found there). */
  readonly row?: string;
  /** One of Longshot's own mods' settings: most are rows of the menu, so listed only once every page is searched. */
  readonly late?: boolean;
}

type Say = (english: string, vars?: Record<string, string>) => string;

const LIST: ModsPage = { kind: "list" };

/** An id's words beside the id itself, so either finds it. */
const words = (id: string) => `${id} ${id.replace(/[_/:.-]+/g, " ")}`;

/** A mod's name as the Mods tab says it. */
const nameOf = (r: ModsHostMod) => r.page?.name || r.folder || r.id;

const settingsOf = (r: ModsHostMod): readonly ModsHostSetting[] =>
  r.page ? (r.page.debugKey ? [...r.page.settings, r.page.debugKey] : r.page.settings) : [];

/** Everything of `tab` a search finds, one at a time (the search takes a few a frame). */
export function* modEntries(tab: ModsHostTab, say: Say): Generator<ModsEntry, void> {
  const mods = say("Mods");
  const under = (page: string) => `${mods} › ${page}`;
  const line = (focus: string, label: string, keywords: string): ModsEntry =>
    ({ id: `@mods:line:${focus}`, label, help: "", keywords, path: mods, to: { page: LIST, focus } });
  if (tab.keybinds.length)
    yield line("@keybinds", say("Keybinds"), "keybinds keys");
  if (tab.commands.length)
    yield line("@commands", say("Commands"), "commands palette");
  if (tab.hud.length)
    yield line("@hud", say("HUD layout"), "hud layout");

  const rows = new Map(tab.mods.map((r) => [r.page?.id ?? r.id, r]));
  const owner = (id: string) => {
    const r = rows.get(id);
    return r ? nameOf(r) : id;
  };
  // (a keybind that is a setting on its mod's page is found there, not a second time on the Keybinds page)
  const onPage = new Set<string>();
  for (const r of tab.mods) {
    const name = nameOf(r);
    const page: ModsPage = { kind: "mod", id: r.id };
    yield { id: `@mods:mod:${r.id}`, label: name, help: "", keywords: `${words(r.id)} ${r.folder}`,
      path: r.system ? under(say("Built-in")) : mods, to: { page, focus: "@switch" } };
    const p = r.page;
    if (!p)
      continue;
    if (p.permissions.length)
      yield { id: `@mods:permissions:${r.id}`, label: say("Permissions"), help: "",
        keywords: `permissions ${name} ${words(r.id)}`, path: under(name), to: { page, focus: "@permissions" } };
    for (const s of settingsOf(r)) {
      onPage.add(`${p.id}:${s.id}`);
      // (no input on the page: a button, a binding; Longshot's own mods' debug pages' keys are not worth listing)
      if (s.type === "button" || s.type === "binding" || (r.system && s === p.debugKey))
        continue;
      yield { id: `@mods:setting:${r.id}:${s.id}`, label: s.label, help: s.help ?? "", keywords: words(s.id),
        path: under(name), to: { page, focus: `@setting:${s.id}` }, row: `${p.id}:${s.id}`, late: r.system };
    }
  }

  for (let i = 0; i < tab.keybinds.length; i++) {
    const k = tab.keybinds[i]!;
    const row = `${k.modId}:${k.action}`;
    if (onPage.has(row))
      continue;
    // (a mod's setting is rebound on the Keybinds page; any other key is only shown there, nothing to focus: its link)
    yield { id: `@mods:keybind:${row}`, label: `${owner(k.modId)}: ${k.label}`, help: "",
      keywords: `${words(k.modId)} ${words(k.action)} ${k.key ?? ""} ${k.pad ?? ""}`, path: under(say("Keybinds")),
      to: k.setting ? { page: { kind: "keybinds" }, focus: `@keybind:${i}` } : { page: LIST, focus: "@keybinds" },
      row, late: rows.get(k.modId)?.system ?? false };
  }
  for (let i = 0; i < tab.commands.length; i++) {
    const c = tab.commands[i]!;
    yield { id: `@mods:command:${c.modId}:${c.id}`, label: c.label, help: c.help,
      keywords: `${owner(c.modId)} ${words(c.modId)} ${words(c.id)}`, path: under(say("Commands")),
      to: { page: { kind: "commands" }, focus: `@command:${i}` } };
  }
  for (let i = 0; i < tab.hud.length; i++) {
    const h = tab.hud[i]!;
    yield { id: `@mods:hud:${h.modId}:${h.key}`, label: `${owner(h.modId)}: ${h.label}`, help: "",
      keywords: `${words(h.modId)} ${words(h.key)}`, path: under(say("HUD layout")),
      to: { page: { kind: "hud" }, focus: `@hud:${i}` } };
  }
  const folders = new Map(tab.mods.filter((r) => r.cheatsFolder !== "").map((r) => [r.cheatsFolder, r]));
  for (const c of tab.cheats) {
    if (c.kind !== "data")
      continue;
    // (a folder no mod's: its cheats are on the list, under its own heading)
    const r = folders.get(c.folder);
    yield { id: `@mods:cheat:${c.index}`, label: c.name, help: c.note,
      keywords: `cheat ${c.folder} ${r ? nameOf(r) : ""}`,
      path: under(r ? nameOf(r) : say("Cheats: {folder}", { folder: c.folder })),
      to: { page: r ? { kind: "mod", id: r.id } : LIST, focus: `@cheat:${c.index}` } };
  }
}
