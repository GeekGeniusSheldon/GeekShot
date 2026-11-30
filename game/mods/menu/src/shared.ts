// What the menu's parts share: their styles, a change's settling, the view's actions, and a row's value texts.

import { styles } from "longshot/ui";
import * as host from "longshot/settings-host";
import type { SettingsHostDecl } from "longshot/settings-host";
import log from "longshot/log";
import type { Asking } from "./view.ts";

export const st = styles({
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
export function settle(what: string, p: Promise<boolean>) {
  p.catch((e: unknown) => {
    if (!told.has(what)) {
      told.add(what);
      log.warn(`${what}: ${e instanceof Error ? e.message : String(e)}`);
    }
  });
}

/** What the player does to the view: a tab or page shown, Back, a question asked or answered. */
export type Go = (a: Act) => void;
export type Act = { kind: "tab"; tab: number } | { kind: "open"; id: string; label: string } | { kind: "back" }
  | { kind: "ask"; asking: Asking } | { kind: "answered" };

/** The texts of a row's values: its own choices, else the game's. */
export function textsOf(d: SettingsHostDecl, values: readonly number[]): string[] {
  const theirs = values.some((_, i) => d.choices[i] === undefined) ? host.texts(d.key, values) : [];
  return values.map((v, i) => d.choices[i] ?? theirs[i] ?? String(v));
}

export const set = (d: SettingsHostDecl, v: number) => settle(d.key, host.set(d.key, v));
