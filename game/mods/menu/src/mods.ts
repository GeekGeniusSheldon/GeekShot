// What the search finds of the Mods tab (longshot/mods-host's tab, as system/mods-tab draws it): each mod by its name
// and id, its settings and permissions, the cheats its folder or another brings, the keybinds, commands and HUD roots,
// and the lines that open those pages. Each says where system/mods-tab shows it: its page and the focus key of the
// control there, sent to it as the menu's event `goto` (main.tsx) when the result is chosen. Pure, so the tests and
// the drawing read the same. The focus keys are system/mods-tab's (src/main.tsx): change them together.

import * as host from "longshot/mods-host";
import type { ModsHostMod, ModsHostTab } from "longshot/mods-host";
import { namedLabel } from "./view.ts";

/** A page of the Mods tab (system/mods-tab's own names). */
export type ModsPage =
  | { readonly kind: "list" }
  | { readonly kind: "mod"; readonly id: string }
  | { readonly kind: "commands" }
  | { readonly kind: "hud" };

/** What the menu's `goto` event carries: the Mods tab's page and the focus key of the control on it. */
// (a type, not an interface: it is an event's data, which an interface's open shape cannot be)
export type ModsPlace = {
  readonly page: ModsPage;
  readonly focus: string;
};

/** Whether a line of the tab's keybinds is a mod's: the list also holds Longshot's own after the mods' (the game's
 *  controls, owned by system/controls as `bind_<name>`, and the keys no setting changes, owned by `longshot`), so a
 *  clash with them is found; those are the Bindings page's own rows and its Always line, never a mod's line or a search
 *  result of the Mods tab's. */
export const isModsKeybind = (k: { readonly modId: string; readonly action: string }): boolean =>
  k.modId !== "longshot" && !(k.modId === "system/controls" && k.action.startsWith("bind_"));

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
  /** A setting the game's search found: its rank there, as searchRanks ranks (it read the whole label and help). */
  readonly rank?: number;
}

type Say = (english: string, vars?: Record<string, string>) => string;

const LIST: ModsPage = { kind: "list" };

/** An id's words beside the id itself, so either finds it. */
const words = (id: string) => `${id} ${id.replace(/[_/:.-]+/g, " ")}`;

/** A mod's name as the Mods tab says it. */
const nameOf = (r: ModsHostMod) => r.page?.name || r.folder || r.id;


/** The mods' settings `query` finds, searched by the game (modsHost.find: the script never holds them all), as the
 *  search's entries, and how many more it found: none of `skip` (`<page>:<setting>`, the rows of the menu's, found
 *  there), Longshot's own mods' only when `system`. A keybind setting is its keybind's entry (its id), found by its
 *  help too: it takes the place of modEntries' entry for it. */
export function settingEntries(tab: ModsHostTab, query: string, most: number, skip: readonly string[], system: boolean,
  say: Say): { readonly entries: readonly ModsEntry[]; readonly more: number } {
  const mods = say("Mods");
  const rows = new Map(tab.mods.map((r) => [r.id, r]));
  const keys = new Set(tab.keybinds.map((k) => `${k.modId}:${k.action}`));
  const { found, more } = host.find(query, most, skip, system);
  const entries = found.map((f): ModsEntry => {
    const r = rows.get(f.id);
    const owner = r ? nameOf(r) : f.id;
    const row = `${f.page}:${f.setting}`;
    const to: ModsPlace = { page: { kind: "mod", id: f.id }, focus: `@setting:${f.setting}` };
    if (f.keybind && keys.has(row))
      return { id: `@mods:keybind:${row}`, label: namedLabel(owner, `: ${f.label}`), help: f.help,
        keywords: `${owner} ${words(f.setting)}`, path: `${mods} › ${owner}`, to, row, late: f.system, rank: f.rank };
    return { id: `@mods:setting:${f.id}:${f.setting}`, label: f.label, help: f.help, keywords: words(f.setting),
      path: `${mods} › ${owner}`, to, row, late: f.system, rank: f.rank };
  });
  return { entries, more };
}

/** Everything of `tab` a search finds (its settings apart: settingEntries), one at a time (the search takes a few a frame). */
export function* modEntries(tab: ModsHostTab, say: Say): Generator<ModsEntry, void> {
  const mods = say("Mods");
  const under = (page: string) => `${mods} › ${page}`;
  const line = (focus: string, label: string, keywords: string): ModsEntry =>
    ({ id: `@mods:line:${focus}`, label, help: "", keywords, path: mods, to: { page: LIST, focus } });
  if (tab.commands.length)
    yield line("@commands", say("Commands"), "commands palette");
  if (tab.hud.length)
    yield line("@hud", say("HUD layout"), "hud layout");

  const rows = new Map(tab.mods.map((r) => [r.page?.id ?? r.id, r]));
  const owner = (id: string) => {
    const r = rows.get(id);
    return r ? nameOf(r) : id;
  };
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
  }

  for (const k of tab.keybinds.filter(isModsKeybind)) {
    const row = `${k.modId}:${k.action}`;
    const r = rows.get(k.modId);
    // (a mod's keybind setting is rebound on its page (and the Bindings page); any other key is only shown: its mod)
    const page: ModsPage = { kind: "mod", id: r?.id ?? k.modId };
    const name = owner(k.modId);
    yield { id: `@mods:keybind:${row}`, label: namedLabel(name, `: ${k.label}`), help: "",
      keywords: `${name} ${words(k.modId)} ${words(k.action)} ${k.key ?? ""} ${k.pad ?? ""}`, path: under(name),
      to: { page, focus: k.setting ? `@setting:${k.action}` : "@switch" }, row, late: r?.system ?? false };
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
