// UI's kit, the module "longshot/ui/kit": TypeScript Longshot ships over longshot/ui's primitives and
// styles, so every control here is a composition a mod could write itself (docs/modding/ui.md, The kit). The game
// compiles it with its own compiler the first time a mod imports it in a run (script::modules' shipped TypeScript),
// as it compiles a mod's own TSX; its types are modapi/ui/longshot-ui.d.ts's "longshot/ui/kit".
//
// Every look is a style of the theme's tokens ("$accent", "$space.3"): the player's Menu theme decides the colours, and
// a mod restyles a control by giving its own style after the kit's (style={[mine]} is added after the kit's own).

import {
  Box, Choice, Keybind, Pressable, Slider, Text, TextInput, settingSpec, styles, useSetting, useState,
} from "longshot/ui";
import type { StyleRef, UiNode } from "longshot/ui";

const s = styles({
  row: { flexDirection: "row", alignItems: "center", gap: "$space.3" },
  column: { flexDirection: "column", gap: "$space.3" },
  stack: { position: "relative" },
  over: { position: "absolute", inset: 0 },
  grow: { flexGrow: 1 },
  divider: { size: { height: 2 }, alignSelf: "stretch", background: "$border", margin: { bottom: "$space.1" } },
  dividerAcross: {
    size: { width: 2 }, alignSelf: "stretch", background: "$border", margin: { left: "$space.1", right: "$space.1" },
  },
  card: {
    flexDirection: "column", gap: "$space.3", padding: "$space.4", background: "$surfaceRaised", borderRadius: "$radius",
    boxShadow: { x: 0, y: 4, blur: 12, spread: 0, color: "#00000060" },
  },
  // (room before a heading, a little after it; its title starts where the rows' labels do: a row's border and padding)
  section: { flexDirection: "column", gap: "$space.2", margin: { top: "$space.5" } },
  sectionTitle: { color: "$accent", fontSize: "$text.large", fontWeight: "bold", padding: { left: 14, bottom: "$space.1" } },
  badge: {
    flexDirection: "row", alignItems: "center", borderRadius: 999, background: "$surfaceSunken",
    padding: { left: "$space.2", right: "$space.2", top: "$space.1", bottom: "$space.1" },
  },
  badgeAccent: { background: "$accent", color: "$accentInk" },
  badgeDanger: { background: "$danger", color: "$inkBright" },
  badgeText: { fontSize: "$text.small", textWrapMode: "noWrap" },
  track: { size: { width: 240, height: 12 }, background: "$surfaceSunken", borderRadius: 6, overflow: "clip" },
  fill: { size: { height: "100%" }, background: "$accent", borderRadius: 6 },
  fillDanger: { background: "$danger" },
  fillWarn: { background: "$warn" },
  fillGood: { background: "$good" },
  button: {
    flexDirection: "row", alignItems: "center", justifyContent: "center", gap: "$space.2", minSize: { height: "$row" },
    padding: { left: "$space.5", right: "$space.5", top: "$space.2", bottom: "$space.2" }, borderRadius: "$radius",
    background: "$surfaceRaised", border: 2, borderColor: "$border", color: "$ink",
    hover: { background: "$hover", borderColor: "$muted" },
    focus: { borderColor: "$focus", background: "$hover", color: "$inkBright" },
    press: { background: "$accent", color: "$accentInk" },
    disabled: { opacity: 0.45 },
  },
  label: { textWrapMode: "noWrap" },
  toggle: {
    flexDirection: "row", alignItems: "center", gap: "$space.3", minSize: { height: "$row" },
    padding: { left: "$space.3", right: "$space.3" }, borderRadius: "$radius", border: 2, borderColor: "#00000000",
    hover: { background: "$hover" },
    focus: { borderColor: "$focus", background: "$hover" },
    disabled: { opacity: 0.45 },
  },
  switchTrack: {
    flexDirection: "row", justifyContent: "start", alignItems: "center", size: { width: 56, height: 30 }, padding: 3,
    borderRadius: 15, background: "$surfaceSunken", border: 2, borderColor: "$border",
    selected: { justifyContent: "end", background: "$accent", borderColor: "$accent" },
  },
  switchKnob: { size: { width: 24, height: 24 }, borderRadius: 12, background: "$inkBright" },
  // (a Toggle's border and padding too, so a row's label and control start and end where its neighbours' do)
  field: {
    flexDirection: "row", alignItems: "center", gap: "$space.4", minSize: { height: "$row" },
    padding: { left: "$space.3", right: "$space.3" }, border: 2, borderColor: "#00000000",
  },
  // (a Toggle's: all the room its small switch leaves)
  toggleLabel: { flexGrow: 1, color: "$ink" },
  // (a Field's: its whole text first, up to half the row: its control gives way before it wraps a word a line, and is
  //  at the row's end)
  fieldLabel: { flexShrink: 0, maxSize: { width: "50%" }, color: "$ink" },
  // (540 wide when there is room; narrower, its control across it all, when its Field is given less)
  fieldControl: { flexDirection: "column", size: { width: 540 }, minSize: { width: 0 }, margin: { left: "auto" } },
});

/** A style ref given after the kit's own, as an array the host takes: the kit's first, the mod's winning */
function withStyle(own: StyleRef, given: StyleRef | undefined): StyleRef {
  return given === undefined || given === null ? own : [own, given];
}

/** What every container of the kit takes: gap, padding, align and justify as a style of their own, and a mod's style */
export interface FlexProps {
  gap?: number | string;
  padding?: number | string;
  align?: "start" | "center" | "end" | "stretch" | "baseline";
  justify?: "start" | "center" | "end" | "between" | "around" | "evenly";
  wrap?: boolean;
  grow?: number;
  style?: StyleRef;
  onLayout?: (size: { width: number; height: number }) => void;
  children?: UiNode;
}

/** Frozen style objects by their text: made once, so the reconciler does not write the same definition again each render
 *  (a frozen definition's text is kept by the object) */
const made = new Map<string, StyleRef>();
function once(o: Record<string, unknown>): StyleRef {
  const k = JSON.stringify(o);
  let v = made.get(k);
  if (v === undefined) {
    for (const [name, x] of Object.entries(o))   // (a copy of a mod's array or object: theirs is left as it is)
      if (x !== null && typeof x === "object")
        o[name] = Object.freeze(Array.isArray(x) ? [...x] : { ...x });
    v = Object.freeze(o) as StyleRef;
    if (made.size < 512)
      made.set(k, v);
  }
  return v;
}

/** The props of a container as one style object (interned by its values: the same values are the same style) */
function flex(p: FlexProps): StyleRef | undefined {
  const o: Record<string, unknown> = {};
  if (p.gap !== undefined) o.gap = p.gap;
  if (p.padding !== undefined) o.padding = p.padding;
  if (p.align !== undefined) o.alignItems = p.align;
  if (p.justify !== undefined)
    o.justifyContent = ({ between: "spaceBetween", around: "spaceAround", evenly: "spaceEvenly" } as Record<string, string>)[p.justify]
      ?? p.justify;
  if (p.wrap !== undefined) o.flexWrap = p.wrap ? "wrap" : "noWrap";
  if (p.grow !== undefined) o.flexGrow = p.grow;
  return Object.keys(o).length ? once(o) : undefined;
}

/** Children along the line, in the text's direction (right to left in an RTL page) */
export function Row(p: FlexProps): UiNode {
  return <Box style={[s.row, flex(p), p.style]} onLayout={p.onLayout}>{p.children}</Box>;
}

/** Children down */
export function Column(p: FlexProps): UiNode {
  return <Box style={[s.column, flex(p), p.style]} onLayout={p.onLayout}>{p.children}</Box>;
}

/** Children over each other: the first in the flow (it gives the Stack its size), each other over it, filling it */
export function Stack(p: FlexProps): UiNode {
  const kids = Array.isArray(p.children) ? p.children : [p.children];
  return (
    <Box style={[s.stack, flex(p), p.style]} onLayout={p.onLayout}>
      {kids.map((c, i) => (i === 0 ? c : <Box key={"over" + i} style={s.over}>{c}</Box>))}
    </Box>
  );
}

/** Cells of `columns` equal tracks (or the tracks given), rows as tall as their tallest */
export function Grid(p: FlexProps & { columns?: number | readonly (number | string)[] }): UiNode {
  return (
    <Box style={[once({ display: "grid", gridTemplateColumns: p.columns ?? 2, gap: p.gap ?? "$space.3" }), flex(p), p.style]}
      onLayout={p.onLayout}>
      {p.children}
    </Box>
  );
}

/** Room: `size` virtual px along its parent, or all the free room there is */
export function Spacer(p: { size?: number }): UiNode {
  return <Box style={p.size === undefined ? s.grow : once({ size: { width: p.size, height: p.size }, flexShrink: 0 })} />;
}

/** A fine line across its parent (`vertical`: down a Row) */
export function Divider(p: { vertical?: boolean; style?: StyleRef }): UiNode {
  return <Box style={withStyle(p.vertical ? s.dividerAcross : s.divider, p.style)} />;
}

/** A titled column: the title in the accent colour, a line under it */
export function Section(p: FlexProps & { title: string }): UiNode {
  return (
    <Box style={[s.section, flex(p), p.style]} onLayout={p.onLayout}>
      <Text style={s.sectionTitle}>{p.title}</Text>
      <Divider />
      {p.children}
    </Box>
  );
}

/** A raised panel with a soft shadow */
export function Card(p: FlexProps): UiNode {
  return <Box style={[s.card, flex(p), p.style]} onLayout={p.onLayout}>{p.children}</Box>;
}

/** A small pill of text */
export function Badge(p: { tone?: "plain" | "accent" | "danger"; style?: StyleRef; children?: UiNode }): UiNode {
  const tone = p.tone === "accent" ? s.badgeAccent : p.tone === "danger" ? s.badgeDanger : null;
  return <Box style={[s.badge, tone, p.style]}><Text style={s.badgeText}>{p.children}</Text></Box>;
}

const FILL_TONE = { accent: null, danger: s.fillDanger, warn: s.fillWarn, good: s.fillGood };

/** A track and its fill: value of max (default 1), in its tone (or fillStyle's colour); style is the track's. The
 *  fill's share is a whole percent, so at most 101 styles */
export function Progress(p: {
  value: number; max?: number; tone?: keyof typeof FILL_TONE; fillStyle?: StyleRef; style?: StyleRef;
}): UiNode {
  const max = p.max ?? 1;
  const v = p.value / max;
  const share = max > 0 && Number.isFinite(v) ? Math.round(Math.min(1, Math.max(0, v)) * 100) : 0;
  const fill = [s.fill, FILL_TONE[p.tone ?? "accent"], p.fillStyle ?? null,
    once({ size: { width: share + "%", height: "100%" } })];
  return <Box style={withStyle(s.track, p.style)}><Box style={fill} /></Box>;
}

/** A button: its label (children) on the theme's raised cell, gold or blue when focused, filled while pressed; label
 *  is its name for the help box (its text, when left out, is not) */
export function Button(p: {
  onPress?: () => void; disabled?: boolean; label?: string; help?: string; focusKey?: string; autoFocus?: boolean;
  onFocus?: () => void; onBlur?: () => void; onReset?: () => void; style?: StyleRef; children?: UiNode;
}): UiNode {
  const label = typeof p.children === "string" || typeof p.children === "number"
    ? <Text style={s.label}>{p.children}</Text> : p.children;
  return (
    <Pressable style={withStyle(s.button, p.style)} onPress={p.onPress} disabled={p.disabled} label={p.label}
      help={p.help} focusKey={p.focusKey} autoFocus={p.autoFocus} onFocus={p.onFocus} onBlur={p.onBlur}
      onReset={p.onReset}>
      {label}
    </Pressable>
  );
}

/** On or off: its label (also its name for the help box), and a switch that is `value`; onChange(!value) when
 *  pressed */
export function Toggle(p: {
  label?: string; value: boolean; onChange?: (value: boolean) => void; disabled?: boolean; help?: string;
  focusKey?: string; autoFocus?: boolean; onReset?: () => void; style?: StyleRef;
}): UiNode {
  return (
    <Pressable style={withStyle(s.toggle, p.style)} selected={p.value} disabled={p.disabled} label={p.label}
      help={p.help} focusKey={p.focusKey} autoFocus={p.autoFocus} onReset={p.onReset}
      onPress={p.onChange ? () => p.onChange?.(!p.value) : undefined}>
      {p.label !== undefined ? <Text style={s.toggleLabel}>{p.label}</Text> : null}
      <Box style={s.switchTrack}><Box style={s.switchKnob} /></Box>
    </Pressable>
  );
}

/** A labelled row: the label at the start, the control at the end, the menu's row height */
export function Field(p: { label: string; style?: StyleRef; children?: UiNode }): UiNode {
  return (
    <Box style={withStyle(s.field, p.style)}>
      <Text style={s.fieldLabel}>{p.label}</Text>
      <Box style={s.fieldControl}>{p.children}</Box>
    </Box>
  );
}

/** A declared setting's value as it is kept (longshot/settings): a keybind's is an object */
type Kept = boolean | number | string | { key: string | null; pad: string | null } | null;

/** One of the mod's declared settings (its manifest's "settings", by id) as its standard row, bound to its value as
 *  useSetting binds it: a toggle a Toggle, a choice a Choice, a slider a Slider, a keybind a Keybind; a number, a text
 *  and a colour a TextInput whose Enter sets it */
export function SettingRow(p: { id: string; style?: StyleRef }): UiNode {
  const spec = settingSpec(p.id);
  const [value, set] = useSetting(p.id) as [Kept, (v: Kept) => void];
  const [draft, setDraft] = useState<string | null>(null);
  if (spec === null)
    throw new TypeError(`<SettingRow id="${p.id}">: its manifest (mod.toml) declares no setting "${p.id}"`);
  const help = spec.help ?? undefined;
  const typed = (parse: (t: string) => Kept | undefined, hidden: boolean) => (
    <Field label={spec.label} style={p.style}>
      <TextInput help={help} maxLength={spec.maxLength ?? undefined}
        placeholder={hidden && value ? "(set)" : undefined}
        value={draft ?? (hidden || value === null || value === undefined ? "" : String(value))}
        onChange={(t: string) => setDraft(t)}
        onSubmit={(t: string) => {
          setDraft(null);
          const v = parse(t);
          if (v === undefined) return;
          try {
            set(v);
          } catch {
            // (not one of its values: the row shows the value it keeps)
          }
        }} />
    </Field>
  );
  switch (spec.type) {
    case "toggle":
      return <Toggle label={spec.label} help={help} value={value === true} onChange={(v) => set(v)} style={p.style} />;
    case "choice":
      return (
        <Field label={spec.label} style={p.style}>
          <Choice help={help} options={spec.options ?? []} value={typeof value === "number" ? value : 0}
            onChange={(i: number) => set(i)} />
        </Field>
      );
    case "slider":
      return (
        <Field label={spec.label} style={p.style}>
          <Slider help={help} min={spec.min ?? 0} max={spec.max ?? 1} step={spec.step ?? undefined}
            value={typeof value === "number" ? value : spec.min ?? 0} onChange={(v: number) => set(v)} />
        </Field>
      );
    case "keybind": {
      const kept = value !== null && typeof value === "object" ? value : null;
      return (
        <Field label={spec.label} style={p.style}>
          <Keybind help={help} value={kept && kept.key ? kept.key : ""}
            onChange={(k: string) => set({ key: k === "" ? null : k, pad: kept ? kept.pad : null })} />
        </Field>
      );
    }
    case "number":
      return typed((t) => {
        const n = Number(t);
        return t.trim() !== "" && Number.isFinite(n) ? n : undefined;
      }, false);
    case "color":
      return typed((t) => t, false);
    default:
      return typed((t) => t, spec.secret === true);
  }
}
