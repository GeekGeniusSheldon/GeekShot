// A page's rows, each drawn as the game declares it (longshot/settings-host), from the store's rows
// (longshot/settings-host/store): a line reads its own row (useRow) and is drawn again only when that row changes.

import { Canvas, Text, memo, styles, useHost, useMemo, useState } from "longshot/ui";
import type { Draw, StyleRef, UiNode } from "longshot/ui";
import { BindingRow as KitBindingRow, Button, Checkbox, Checklist, Choice, Column, Field, Keybind, Link, Note, PickList, Progress, Row, Section, Slider,
  TextInput } from "longshot/ui/kit";
import type { ChecklistItem } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import type { SettingsHostDecl, SettingsHostRow } from "longshot/settings-host";
import * as mods from "longshot/mods-host";
import type { ModsHostTab } from "longshot/mods-host";
import { keptRow, useDecls, useRow, useRows, useStatus, useStatusOf } from "longshot/settings-host/store";
import { t } from "longshot/i18n";
import { BIND, takesKey, CHOICES, CHOICE_OPTIONS, choiceMost, CUSTOM_OUTPUT_SIZE, FIXED_RESOLUTION_DEFAULT, OUTPUT_RES, RECORDING_ROWS, UPSCALER, askingOf,
  bindValue, fitKey, modLabel, namedLabel,
  countPageOf, drsMinChoices, drsMinStops, effectiveDrsMin, fitHelp, helpOf, micTexts, modBindingOf, ownedOf, pageKeys,
  pageLines, pickPage, resolutionChoices, resolutionStopValues, rowState, shownOrder, snapRenderResolution, swapOf,
  upscalerEngines, upscalerLabels, valueKeyOf, valuesOf } from "./view.ts";
import { lay, modRuns, set, settle, st, textsOf, withNote } from "./shared.ts";
import type { Go } from "./shared.ts";
import { isModsKeybind } from "./mods.ts";

// A mod row must distinguish Reset from choosing a value equal to today's default.
// Built-in settings keep their own reset actions, including device and renderer choices.
function resetRow(d: SettingsHostDecl) {
  if (d.mod && d.mod !== "lines" && !d.mod.startsWith("system/"))
    settle(d.key, host.reset(d.key));
  else
    set(d, d.default);
}

/** A binding's Toggle cell's help, by its key (English, the strings' keys): Sprint's says what its toggle does. */
const TOGGLE_HELP: Readonly<Record<string, string>> = {
  bind_sprint: "Toggle for Sprint: On, a press of its key or button starts Sprint and the next ends it; Off, Link "
    + "sprints only while you hold it. A toggled sprint ends when Link stops, attacks, targets with ZL, uses an item, "
    + "talks, swims or climbs; a roll keeps it, and opening Insert, pausing or losing focus does not end it. On by default.",
};

interface RowProps {
  readonly d: SettingsHostDecl;
  readonly s: SettingsHostRow;
  readonly go: Go;
  /** Its Field's style. */
  readonly style?: StyleRef;
  /** Whether the Upscaler (`dlss`) row is declared on the menu, enabling upscaler-aware fixed Render resolution stops. */
  readonly hasDlss?: boolean;
  /** A search led to it: its input takes the focus (true, else not given). */
  readonly focus?: true;
  /** The Output resolution's: Custom output size's declaration, its field drawn under the row while the value is
   *  Custom or Custom was just picked (OutputResRow). */
  readonly custom?: SettingsHostDecl;
  /** A search led to Custom output size: its field takes the focus. */
  readonly customFocus?: true;
}

/** A press of the row: asked first when it has a question. */
export function press(d: SettingsHostDecl, go: Go) {
  if (d.confirm)
    go({ kind: "ask", asking: askingOf(d, { kind: "press" }, t) });
  else
    settle(d.key, host.press(d.key));
}

function ResolutionRow({ d, s, style, focus }: RowProps) {
  const dlssRow = useRow("dlss");
  if (!dlssRow)
    return <ChoiceRow d={d} s={s} style={style} focus={focus} go={() => {}} />;
  const upscaler = dlssRow.value;
  const stops = resolutionStopValues(d, upscaler, s.value);
  const labels = textsOf(d, stops).map((text, i) => withNote(d, s, stops[i]!, text));
  const { choices, index } = resolutionChoices(d, upscaler, s.value, labels);
  const options = choices.map((c) => c.label);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  const fixedReset = snapRenderResolution(upscaler, FIXED_RESOLUTION_DEFAULT);
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={options} value={index}
        onReset={() => set(d, fixedReset)}
        onChange={(i) => {
          const picked = choices[i];
          if (picked)
            set(d, picked.resolution);
        }} />
    </Field>
  );
}

function DrsMinRow({ d, s, style, focus }: RowProps) {
  const dlssRow = useRow("dlss");
  const runningUpscaler = useStatusOf((st) => st.runningUpscaler);
  if (!dlssRow)
    return <ChoiceRow d={d} s={s} style={style} focus={focus} go={() => {}} />;
  const upscaler = runningUpscaler ?? dlssRow.value;
  const stops = drsMinStops(upscaler);
  const labels = textsOf(d, stops).map((text, i) => withNote(d, s, stops[i]!, text));
  const { values, options, index } = drsMinChoices(d, upscaler, s.value, s, labels);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  const resetOpt = effectiveDrsMin(upscaler, d.default);
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={options} value={index}
        onReset={() => set(d, resetOpt)}
        onChange={(i) => {
          const picked = values[i];
          if (picked !== undefined)
            set(d, picked);
        }} />
    </Field>
  );
}

/** The Upscaler row: Off first, then the engines (`upscalerEngines`). Native AA at 100% is simply `{engine, 12}` on
 *  the Render resolution row. */
function UpscalerRow({ d, s, style, focus }: RowProps) {
  const values = upscalerEngines(d, s.value);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={upscalerLabels(d, values, textsOf(d, values), t)} value={Math.max(values.indexOf(s.value), 0)}
        onReset={() => resetRow(d)}
        onChange={(i) => {
          const v = values[i];
          if (v === undefined || v === s.value)
            return;
          set(d, v);
        }} />
    </Field>
  );
}

/** The Output resolution row: its closed row the game's own short text (`s.text`: the size and its shape, "Native"
 *  left to the list; the picture drawn for a size the Aspect ratio widens). Custom first, then the most pixels first
 *  (the game's `shownOrder`), each picture once by
 *  its text (the sizes that make one picture are named alike): the value's entry, else the first of them. Every size
 *  stays a value the game takes. Custom output size's field is drawn under it while the value is Custom, and once
 *  Custom with no size yet (`notPickable`: no value to set, offered all the same) is picked: its field takes the focus,
 *  to type one. (Here, not by the game's hideWhen: only the menu knows Custom was just picked.) */
function OutputResRow({ d, s, style, focus, custom, customFocus }: RowProps) {
  // (Custom picked with no size: while the value it was picked at stays, a size made or another chosen ends it)
  const [askedAt, setAskedAt] = useState<number | null>(null);
  const asked = askedAt === s.value;
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  // (Custom: the order's first, there once the game lists its sizes)
  const order = d.shownOrder ?? [];
  const customValue = order.length > 0 ? order[0] : undefined;
  const listed = valuesOf(d, CHOICES, s.value) ?? [];
  const all = customValue !== undefined && !listed.includes(customValue) ? [...listed, customValue] : listed;
  const allTexts = textsOf(d, all);
  // (each text once: the value's, then the first in the order shown)
  const taken = new Set<string>();
  const kept = new Set<number>();
  const at = all.indexOf(s.value);
  if (at >= 0) {
    taken.add(allTexts[at]!);
    kept.add(s.value);
  }
  for (const v of shownOrder(d, all)) {
    const text = allTexts[all.indexOf(v)]!;
    if (!taken.has(text)) {
      taken.add(text);
      kept.add(v);
    }
  }
  const values = all.filter((v) => kept.has(v));
  const texts = allTexts.filter((_, i) => kept.has(all[i]!));
  const shown = shownOrder(d, values);
  const index = Math.max(shown.indexOf(asked && customValue !== undefined ? customValue : s.value), 0);
  const isCustom = customValue !== undefined && s.value === customValue;
  const cs = useRow(custom?.key ?? d.key);
  return (
    <>
      <Field label={d.label} style={style}>
        <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
          options={shownOrder(d, values, texts)} value={index} valueText={asked ? undefined : s.text || undefined}
          onReset={() => { setAskedAt(null); resetRow(d); }}
          onChange={(i) => {
            const v = shown[i];
            if (v === undefined)
              return;
            // (Custom with no size: its field asks for one; nothing set yet)
            if (v === customValue && d.notPickable.includes(v)) {
              setAskedAt(s.value);
              return;
            }
            setAskedAt(null);
            if (v !== s.value)
              set(d, v);
          }} />
      </Field>
      {custom && cs && (asked || isCustom) ? (
        <Field label={custom.label}>
          <TextInput label={custom.label} focusKey={custom.key}
            autoFocus={(asked && !isCustom) || customFocus ? true : undefined}
            help={helpOf(custom, cs)} disabled={disabled || cs.fixed || cs.locked !== ""}
            value={isCustom ? cs.text : ""} placeholder={t("None")}
            onSubmit={(text) => settle(custom.key, host.putText(custom.key, text))} />
        </Field>
      ) : null}
    </>
  );
}

/** A field under its row, set in a little (non-breaking spaces: the kit's label is plain text). */
const INDENT = "\u00a0\u00a0\u00a0\u00a0";

/** A slider with named values (`presets`: Dynamic res. target's Auto, 30, 40...): a Choice of them and Custom,
 *  the slider itself under it while the value is none of them, or Custom was just picked (it keeps the value until a
 *  number is set). One setting: a preset sets its number, the slider any other. */
function PresetRow({ d, s, style, focus }: RowProps) {
  const presets = d.presets;
  // (Custom picked: its slider stays up while it is adjusted, though a step lands on a preset's number, and until a
  // preset is picked; a value that is none of the presets shows it whatever was picked)
  const [pinned, setPinned] = useState(false);
  // (Custom just picked: the slider takes the focus, once)
  const [pickedAt, setPickedAt] = useState<number | null>(null);
  const at = presets.findIndex((p) => p.value === s.value);
  const custom = at < 0 || pinned;
  const disabled = s.fixed || s.locked !== "";
  const help = fitHelp(d.help, [custom ? "" : presets[at]?.hint ?? "", s.hint, s.locked]);
  const step = Math.max(d.step, 1);
  return (
    <>
      <Field label={d.label} style={style}>
        <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
          options={[...presets.map((p) => p.label), t("Custom")]} value={custom ? presets.length : at}
          onReset={() => { setPinned(false); setPickedAt(null); resetRow(d); }}
          onChange={(i) => {
            const preset = presets[i];
            if (!preset) {
              // (Custom: its slider; a value off the slider's range, a preset's such as Auto's 0, starts at its nearest end)
              setPinned(true);
              setPickedAt(s.value);
              if (s.value < d.lo || s.value > d.hi)
                set(d, Math.min(Math.max(s.value, d.lo), d.hi));
              return;
            }
            setPinned(false);
            setPickedAt(null);
            if (preset.value !== s.value)
              set(d, preset.value);
          }} />
      </Field>
      {custom ? (
        <Field label={`${INDENT}${t("Custom")}`}>
          <Slider label={d.label} focusKey={`${d.key}:custom`} autoFocus={pickedAt !== null ? true : undefined} help={help}
            disabled={disabled} value={Math.min(Math.max(s.value, d.lo), d.hi)} min={d.lo} max={d.hi} step={step}
            unit={d.unit || undefined} displayScale={d.displayScale ?? undefined}
            commitOnRelease={d.flags.commitOnRelease || undefined}
            // (editing ends when the focus leaves: a number that is a preset's then shows as that preset)
            onBlur={() => { setPinned(false); setPickedAt(null); }}
            onChange={(v) => { setPinned(true); set(d, Math.round(v)); }} />
        </Field>
      ) : null}
    </>
  );
}

function ChoiceRow({ d, s, style, focus }: RowProps) {
  const values = valuesOf(d, choiceMost(d), s.value);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  if (!values) {
    // (more values than a Choice holds: a plain slider)
    return (
      <Field label={d.label} style={style}>
        <Slider label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled} value={s.value}
          min={d.lo} max={d.hi}
          step={Math.max(d.step, 1)}
          onChange={(v) => set(d, Math.round(v))} />
      </Field>
    );
  }
  const shown = shownOrder(d, values);   // (its declaration's order; a limit's "no limit" first)
  const index = Math.max(shown.indexOf(s.value), 0);
  // Auto and Custom describe the closed control. The dropdown always names the preset it selects. The Aspect ratio's
  // names the picture drawn while it is locked (graphics mod.toml's textWhen: HOS_ASPECT's).
  const texts = textsOf(d, values).map((text, i) => withNote(d, s, values[i]!, text));
  // (a preset whose option's values were changed since says so: "Beginner (changed)")
  const changed = s.presetChanged && texts[values.indexOf(s.value)] !== undefined
    ? t("{option} (changed)", { option: texts[values.indexOf(s.value)]! }) : undefined;
  const valueText = (d.page === "sim_turf_settings" || d.key === "ultrawide") && s.text ? s.text : changed;
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={shownOrder(d, values, texts)} value={index} valueText={valueText} onReset={() => resetRow(d)}
        onChange={(i) => { const v = shown[i]; if (v !== undefined) set(d, v); }} />
    </Field>
  );
}

/** A control's input of a slot set: asked first when another control uses it (Rebind or Cancel), as the game's rules
 *  say (bindQuestion). `input`: a key's name (key slots), a gamepad input's name or code (pad slots), null none. */
function bindSlot(d: SettingsHostDecl, go: Go, slot: number, input: number | string | null) {
  const question = host.bindQuestion(d.key, slot, input);
  if (question)
    go({ kind: "ask", asking: swapOf(d, question, slot, input, t) });
  else
    settle(d.key, host.bind(d.key, slot, input, false));
}

/** Whether a binding takes a way of the right stick as its button: an ocarina note's, the only control that does. */
const takesWays = (key: string): boolean => key.startsWith("bind_note_");

/** The N64's button an ocarina note row names in its label's brackets, as the N64 played the note (the Switch's L, R, A,
 *  Y and X as its A and its C buttons' down, right, left and up), for the players who learnt the songs on it: the way
 *  of its C button's arrow ([x, y], y down), or "a" for the A. Always shown, whatever N64 ocarina button prompts says. */
const N64_NOTES: Readonly<Record<string, "a" | readonly [number, number]>> = {
  bind_note_l: "a", bind_note_r: [0, 1], bind_note_a: [1, 0], bind_note_y: [-1, 0], bind_note_x: [0, -1],
};

/** The N64's A as a note's disc cuts it out (a copy of build-assets prompts/glyphs.rs N64_A and N64_A_COUNTER, kept
 *  in step by hand: x right, y up, in the disc's radii from its centre). */
const N64_A = [[-0.08, 0.55], [0.08, 0.55], [0.41, -0.55], [0.23, -0.55], [0.155, -0.3], [-0.155, -0.3], [-0.23, -0.55],
  [-0.41, -0.55]] as const;
const N64_A_COUNTER = [[0, 0.217], [0.107, -0.14], [-0.107, -0.14]] as const;

/** A note's disc as the ocarina's hint and staff draw it (glyphs.rs `disc`): the row's ink, its C button's arrow or the
 *  N64's A in the row's sunken colour (Draw cuts no holes: on a lit row, focused or under the pointer, the shape stays
 *  the unlit row's colour, a little darker than the row round it). */
function drawNote(d: Draw, note: "a" | readonly [number, number]) {
  // (the disc inside the canvas by a pixel and a half: its rim drawn whole, not cut at the canvas's edge)
  const c = (d.width ?? NOTE_SIDE) / 2, r = c - 1.5, side = 2 * r;
  d.circle({ x: c, y: c, r, fill: "$ink" });
  if (note === "a") {
    const at = (ps: readonly (readonly [number, number])[]) => ps.map(([x, y]) => [c + x * r, c - y * r] as const);
    d.path({ points: at(N64_A), closed: true, fill: "$surfaceSunken" });
    d.path({ points: at(N64_A_COUNTER), closed: true, fill: "$ink" });
    return;
  }
  // (a triangle toward its way, a little off centre toward its tip, as glyphs.rs's)
  const [tx, ty] = note, a = side * 0.26, [sx, sy] = [-ty, tx], [ox, oy] = [c + tx * a / 6, c + ty * a / 6];
  d.path({ points: [[ox + tx * a, oy + ty * a], [ox - tx * a + sx * a, oy - ty * a + sy * a],
    [ox - tx * a - sx * a, oy - ty * a - sy * a]], closed: true, fill: "$surfaceSunken" });
}

/** A note disc's side, virtual px: a little over the label's text, in its line. */
const NOTE_SIDE = 26;

/** A note row's N64 button ([`N64_NOTES`]) after a slash, inside its label's closing bracket ("Ocarina note (L / "
 *  disc ")"; a translation's full-width one too), else at its end; none for another row. Its button's letter before
 *  the bracket is drawn in a box of one width (n64Letter), so the discs of the rows one under another line up whatever
 *  the letters' widths. */
function n64Note(key: string, label: string): { icon?: UiNode; iconAt?: number; iconSpan?: number } {
  const n = N64_NOTES[key];
  if (n === undefined)
    return {};
  const disc = <Canvas style={own.n64} onDraw={(d) => drawNote(d, n)} />;
  if (!/[)）]$/.test(label) || label.length < 2)
    return { icon: <><Text>{" / "}</Text>{disc}</>, iconAt: label.length };
  const at = label.length - 2;
  return {
    icon: <><Text style={own.n64Letter}>{label.charAt(at)}</Text><Text>{" / "}</Text>{disc}</>,
    iconAt: at, iconSpan: 1,
  };
}

/** A binding's own page's address (bindingOf): its … opens it. */
const bindingPage = (binding: string, label: string): Parameters<Go>[0] =>
  ({ kind: "open", id: `binding:${binding}`, label });

/** A game control's line on the Bindings page: its name, its first key and its first gamepad input (a Keybind each:
 *  a press listens for the next key, or the next button, the controller's own; Delete there puts its defaults back,
 *  asked first), and its … (its own page: the second key and input, its Toggle, Clear and Reset). An input another
 *  control uses is asked first (Rebind or Cancel). */
function BindingRow({ d, s, go, focus }: RowProps) {
  const b = host.binding(d.key);
  if (!b)
    return null;
  const disabled = s.fixed || s.locked !== "";
  return (
    <KitBindingRow label={d.label} {...n64Note(d.key, d.label)} focusKey={d.key} autoFocus={focus} help={helpOf(d, s)}
      disabled={disabled} keyValue={b.keys[0] ?? ""} padValue={b.pad?.[0] ?? ""} pad="one" ways={takesWays(d.key)} padOff={!b.pad}
      onKey={(name) => bindSlot(d, go, BIND.keys[0], name === "" ? null : name)}
      onPad={(name) => bindSlot(d, go, BIND.pad[0], name === "" ? null : name)}
      onReset={() => press(d, go)} onMore={() => go(bindingPage(d.key, d.label))} moreLabel={`${d.label}: ${t("More")}`} />
  );
}

/** A keybind row (a menu shortcut, a Longshot mod's key): its key and its controller's button or chord, the
 *  controller's own buttons held together (Start, then A: `plus+a`); Delete puts its default back; its … its own page
 *  (Clear, Reset). */
function KeybindRow({ d, s, go, focus }: RowProps) {
  const disabled = s.fixed || s.locked !== "";
  return (
    <KitBindingRow label={d.label} focusKey={d.key} autoFocus={focus} help={helpOf(d, s)} disabled={disabled}
      keyValue={s.text} padValue={s.pad ?? ""} padOff={s.pad === undefined}
      onKey={(name) => { if (takesKey(d.key, name)) settle(d.key, host.putText(d.key, name)); }}
      onPad={(name) => settle(d.key, host.putPad(d.key, name))}
      onReset={() => resetRow(d)} onMore={() => go(bindingPage(d.key, d.label))} moreLabel={`${d.label}: ${t("More")}`} />
  );
}

/** A binding's own page (its … on the Bindings page): a game control's two keys and two gamepad inputs, its Toggle,
 *  Clear (none of its inputs) and Reset (its defaults, asked first); a mod's keybind's key and button, and Clear. Every
 *  one of them reachable by the controller alone, as Delete is not. */
export function BindingPage({ decls, binding, go }: { decls: readonly SettingsHostDecl[]; binding: string; go: Go }) {
  const mod = modBindingOf(binding);
  if (mod)
    return <ModBindingPage modId={mod.modId} action={mod.action} go={go} />;
  const d = decls.find((x) => x.key === binding);
  const s = useRow(binding);
  if (!d || !s)
    return null;
  return d.kind === "keybind" ? <KeybindPage d={d} s={s} /> : <ControlPage d={d} s={s} go={go} />;
}

/** A keybind row's own page: its key, its button or chord, Clear and Reset. */
function KeybindPage({ d, s }: { d: SettingsHostDecl; s: SettingsHostRow }) {
  const disabled = s.fixed || s.locked !== "";
  // (one edit of both: two in a frame each keep the other's field as the row had it)
  const clear = () => settle(d.key, host.putKeybind(d.key, "", ""));
  return (
    <>
      <Field label={t("Key")}>
        <Keybind label={`${d.label}: ${t("Key")}`} focusKey={`${d.key}:key`} autoFocus disabled={disabled} value={s.text}
          onReset={() => resetRow(d)}
          onChange={(name) => { if (takesKey(d.key, name)) settle(d.key, host.putText(d.key, name)); }} />
      </Field>
      {s.pad !== undefined ? (
        <Field label={t("Button")}>
          <Keybind label={`${d.label}: ${t("Button")}`} focusKey={`${d.key}:pad`} pad disabled={disabled} value={s.pad}
            onReset={() => resetRow(d)} onChange={(name) => settle(d.key, host.putPad(d.key, name))} />
        </Field>
      ) : null}
      <Button variant="row" label={t("Clear")} focusKey={`${d.key}:clear`} disabled={disabled || (!s.text && !s.pad)}
        onPress={clear}>
        {t("Clear")}
      </Button>
      <Button variant="row" label={t("Reset")} focusKey={`${d.key}:reset`} disabled={disabled} onPress={() => resetRow(d)}>
        {t("Reset")}
      </Button>
    </>
  );
}

function ControlPage({ d, s, go }: { d: SettingsHostDecl; s: SettingsHostRow; go: Go }) {
  const b = host.binding(d.key);
  if (!b)
    return null;
  const disabled = s.fixed || s.locked !== "";
  const onText = b.toggle === null ? "" : host.texts(d.key, [bindValue(BIND.toggle, 1)])[0] ?? "";
  const reset = () => press(d, go);
  const clear = () => {
    for (const slot of [...BIND.keys, ...(b.pad ? BIND.pad : [])])
      settle(d.key, host.bind(d.key, slot, null, false));
  };
  return (
    <>
      <Field label={t("Keys")}>
        {BIND.keys.map((slot, k) => (
          <Keybind key={`key${slot}`} style={st.bindInput} label={`${d.label}: ${t("Keys")}`} focusKey={`${d.key}:key${slot}`}
            autoFocus={k === 0 ? true : undefined} disabled={disabled} value={b.keys[k] ?? ""} onReset={reset}
            onChange={(name) => bindSlot(d, go, slot, name === "" ? null : name)} />
        ))}
      </Field>
      {b.pad ? (
        <Field label={t("Buttons")}>
          {BIND.pad.map((slot, k) => (
            <Keybind key={`pad${slot}`} style={st.bindInput} label={`${d.label}: ${t("Buttons")}`} focusKey={`${d.key}:pad${slot}`}
              pad="one" ways={takesWays(d.key)} disabled={disabled} value={b.pad?.[k] ?? ""} onReset={reset}
              onChange={(name) => bindSlot(d, go, slot, name === "" ? null : name)} />
          ))}
        </Field>
      ) : null}
      {b.toggle !== null ? (
        <Checkbox label={`${d.label}: ${t("Toggle")}`} focusKey={`${d.key}:toggle`} disabled={disabled}
          value={b.toggle === onText} help={TOGGLE_HELP[d.key] ? t(TOGGLE_HELP[d.key]) : undefined}
          onChange={(on) => bindSlot(d, go, BIND.toggle, on ? 1 : 0)} />
      ) : null}
      <Button variant="row" label={t("Clear")} focusKey={`${d.key}:clear`} disabled={disabled} onPress={clear}>
        {t("Clear")}
      </Button>
      <Button variant="row" label={d.verb || t("Reset")} focusKey={`${d.key}:reset`} disabled={disabled || b.isDefault}
        onPress={reset}>
        {d.verb || t("Reset")}
      </Button>
    </>
  );
}

/** The mods' keybind settings, edited as the Mods tab edits them (the same value: a change here is one there). */
const editModKey = (tab: ModsHostTab, modId: string, action: string, key: string | null, pad: string | null) =>
  settle(`${modId}:${action}`, mods.edit("setting", { id: modRowIdOf(tab, modId), key: action, value: { key, pad } }));

/** A manifest id's row id in the Mods tab's list (what an edit names), system/mods-tab's view.ts rowIdOf. */
const modRowIdOf = (tab: ModsHostTab, id: string) => tab.mods.find((m) => m.page?.id === id)?.id ?? id;

/** Whether a mod's keybind may be a notch of the wheel: a mod's own action's (it reads presses), never Open debug page's
 *  (`$debugKey`: read from the renderer's key queue, which the wheel never reaches). */
const takesWheel = (action: string) => action !== "$debugKey";

/** A keybind's label: one the game gives a mod (its action `$debugKey`: Open debug page) in the menu's language, a
 *  mod's own as the mod wrote or translated it (system/mods-tab's view.ts hostWord), cut to its manifest's 128 bytes
 *  ({@link modLabel}). */
const keybindLabel = (k: { readonly action: string; readonly label: string }) =>
  modLabel(k.action.startsWith("$") && k.label ? t(k.label) : k.label);

/** A mod's name as the Mods tab says it. */
const modNameOf = (tab: ModsHostTab, id: string) => {
  const r = tab.mods.find((m) => m.page?.id === id);
  return r ? r.page?.name || r.folder || r.id : id;
};

/** The Mods section's lines drawn at once (as the Mods tab's long lists, a part at a time): a mod may declare hundreds of
 *  keybinds, and a line each at once would take the page past the UI's nodes. */
export const MOD_LINES_A_PART = 32;

/** The Bindings page's Mods section: each mod's keybinds by its name, a keybind setting a line (its key, its button or
 *  chord, its …), an action of no setting its keys as it has them; none of `skip` (`<mod>:<setting>`: a row of this
 *  page already, a shortcut). One sharing a key with another binding says so. */
function ModBindings({ go, skip }: { go: Go; skip: ReadonlySet<string> }) {
  const tab = useHost(mods.tab, [mods.stateChanged, mods.profileChanged]);
  // (read-only while the game holds no channel to the builder, as the Mods tab is: an edit would be refused)
  const writable = useHost(mods.state, [mods.stateChanged, mods.profileChanged]).channel;
  const [asked, setPart] = useState(0);
  const all = tab.keybinds.filter((k) => isModsKeybind(k) && !skip.has(`${k.modId}:${k.action}`));
  if (!all.length)
    return <Note tone="muted" style={st.line}>{t("No mod has a keybind.")}</Note>;
  const parts = Math.ceil(all.length / MOD_LINES_A_PART);
  const part = Math.min(asked, parts - 1);
  const lines = all.slice(part * MOD_LINES_A_PART, (part + 1) * MOD_LINES_A_PART);
  const more = `: ${t("More")}`;
  return (
    <>
      {lines.map((k) => {
        const label = namedLabel(modNameOf(tab, k.modId), `: ${keybindLabel(k)}`, more);
        const help = k.clashes.length ? t("It shares a key or a button with another binding.") : undefined;
        const at = `@mod:${k.modId}:${k.action}`;
        // (the row's keys: this one, and the kit's with `:pad` and `:more` after it)
        const focus = fitKey(at, ":more");
        return k.setting ? (
          <KitBindingRow key={at} label={label} focusKey={focus} help={help} disabled={!writable}
            wheel={takesWheel(k.action)} keyValue={k.key ?? ""} padValue={k.pad ?? ""}
            onKey={(key) => editModKey(tab, k.modId, k.action, key === "" ? null : key, k.pad)}
            onPad={(pad) => editModKey(tab, k.modId, k.action, k.key, pad === "" ? null : pad)}
            onMore={() => go(bindingPage(at, label))} moreLabel={`${label}${more}`} />
        ) : (
          <KitBindingRow key={at} label={label} focusKey={focus} help={help} keyValue={k.key ?? ""}
            padValue={k.pad ?? ""} keyOff padOff warn={k.clashes.length > 0} />
        );
      })}
      {parts > 1 ? (
        <Row style={st.line}>
          <Button focusKey="@mod_bindings:previous" disabled={part === 0} onPress={() => setPart(part - 1)}>
            {t("Previous page")}
          </Button>
          <Note tone="muted">{t("Page {n} of {all}", { n: part + 1, all: parts })}</Note>
          <Button focusKey="@mod_bindings:next" disabled={part === parts - 1} onPress={() => setPart(part + 1)}>
            {t("Next page")}
          </Button>
        </Row>
      ) : null}
    </>
  );
}

/** A mod's keybind's own page: its key, its button or chord, Clear. */
function ModBindingPage({ modId, action }: { modId: string; action: string; go: Go }) {
  const tab = useHost(mods.tab, [mods.stateChanged, mods.profileChanged]);
  const writable = useHost(mods.state, [mods.stateChanged, mods.profileChanged]).channel;
  const k = tab.keybinds.find((x) => x.modId === modId && x.action === action && x.setting);
  if (!k)
    return <Note tone="muted" style={st.line}>{t("No mod has a keybind.")}</Note>;
  const at = fitKey(`@mod:${modId}:${action}`, ":clear");
  return (
    <>
      <Field label={t("Key")}>
        <Keybind label={`${keybindLabel(k)}: ${t("Key")}`} focusKey={`${at}:key`} autoFocus wheel={takesWheel(action)}
          disabled={!writable} value={k.key ?? ""}
          onChange={(key) => editModKey(tab, modId, action, key === "" ? null : key, k.pad)} />
      </Field>
      <Field label={t("Button")}>
        <Keybind label={`${keybindLabel(k)}: ${t("Button")}`} focusKey={`${at}:pad`} pad disabled={!writable} value={k.pad ?? ""}
          onChange={(pad) => editModKey(tab, modId, action, k.key, pad === "" ? null : pad)} />
      </Field>
      <Button variant="row" label={t("Clear")} focusKey={`${at}:clear`} disabled={!writable || (!k.key && !k.pad)}
        onPress={() => editModKey(tab, modId, action, null, null)}>
        {t("Clear")}
      </Button>
    </>
  );
}

/** A link row showing a row's value after its name (view.ts valueKeyOf), while neither is locked. */
function ValueLink({ d, disabled, help, valueKey, onPress, focus }: { d: SettingsHostDecl; disabled: boolean;
  help: string; valueKey: string; onPress: () => void; focus?: true }) {
  const s = useRow(valueKey);
  const value = !disabled && s && s.shown && s.locked === "" ? s.text : "";
  return <Link label={d.label} focusKey={d.key} autoFocus={focus} help={help || undefined} disabled={disabled}
    value={value || undefined} onPress={onPress} />;
}

/** A link row showing how many of a page's rows are on ("3 / 11"): the page's rows read as it is shown. */
function CountLink({ d, help, page, onPress, focus }: { d: SettingsHostDecl; help: string; page: string;
  onPress: () => void; focus?: true }) {
  const decls = useDecls(page, lay, pageKeys, false);
  const keys = useMemo(() => (decls ? pageKeys(decls, page) : []), [decls]);
  const value = useRows(keys, ownedOf);
  return <Link label={d.label} focusKey={d.key} autoFocus={focus} help={help || undefined} value={value || undefined}
    onPress={onPress} />;
}

/** A row opening a page (a link, a picking button): with what it shows of the page's, if anything. */
function PageLink({ d, s, help, opens, go, focus }: { d: SettingsHostDecl; s: SettingsHostRow; help: string;
  opens: string; go: Go; focus?: true }) {
  const onPress = () => go({ kind: "open", id: opens, label: d.label });
  const counted = countPageOf(d);
  if (counted)
    return <CountLink d={d} help={help} page={counted} onPress={onPress} focus={focus} />;
  const valueKey = valueKeyOf(d);
  if (valueKey)
    return <ValueLink d={d} disabled={s.locked !== ""} help={help} valueKey={valueKey} onPress={onPress} focus={focus} />;
  return <Link label={d.label} focusKey={d.key} autoFocus={focus} help={help || undefined} disabled={s.locked !== ""}
    onPress={onPress} />;
}

function SettingLineOf(props: RowProps): UiNode {
  const { d, s, go, focus } = props;
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  switch (d.kind) {
    case "toggle":
      return <Checkbox label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        value={s.value !== 0}
        onReset={() => resetRow(d)}
        onChange={(on) => {
          if (on && d.confirm)
            go({ kind: "ask", asking: askingOf(d, { kind: "set", value: 1 }, t) });
          else
            set(d, on ? 1 : 0);
        }} />;
    case "choice": {
      const RowComp = props.hasDlss && d.key === "resolution" && d.lo === 4 && d.hi === 12 ? ResolutionRow
        : props.hasDlss && d.key === "drs_min_scale" ? DrsMinRow
        : d.key === "dlss" && d.lo === 0 ? UpscalerRow : d.key === OUTPUT_RES ? OutputResRow : ChoiceRow;
      if (d.verb) {
        // (a choice a press acts on: its verb a row of its own under it)
        return (
          <>
            <RowComp {...props} />
            {/* (its verb a row of its own: Up and Down reach it, as every row; beside the Choice, Left and Right change the value) */}
            <Link label={d.verb} focusKey={`${d.key}:press`} onPress={() => press(d, go)} />
          </>
        );
      }
      return <RowComp {...props} />;
    }
    case "slider": {
      if ((d.presets ?? []).length > 0)
        return <PresetRow {...props} />;
      const unit = d.unit;   // (the renderer's: its values' texts the number and it, or null: texts of their own)
      // (texts of its own (Native, Auto): a Slider showing them, when it has few enough values; else its numbers)
      const values = unit === null ? valuesOf(d, CHOICES) : null;
      if (unit === null && !values)
        return <ChoiceRow {...props} />;
      // (an empty unit is a plain number, Gamma's 1.30: the Slider shows it, so `unit ?? undefined`, not `||`)
      const fog = d.page === "fog_settings";
      const step = Math.max(d.step, 1);
      const gamesValue = fog && s.value === d.default;
      // Game's sits one step below zero, even when the saved sentinel is further away.
      const slider = (
        <Slider label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
          value={gamesValue ? -step : s.value}
          style={fog ? st.fogSlider : undefined}
          min={fog ? -step : d.lo} max={d.hi} step={step} unit={fog ? undefined : (unit ?? undefined)}
          displayScale={fog ? undefined : (d.displayScale ?? undefined)} options={values ? textsOf(d, values) : undefined}
          commitOnRelease={d.flags.commitOnRelease || undefined}
          onReset={() => resetRow(d)}
          onChange={(v) => set(d, fog && v < 0 ? d.default : Math.round(v))} />
      );
      if (fog) {
        const number = (s.value * (d.displayScale ?? 1)).toFixed(1);
        // (a row whose values have texts of their own, a textWhen's (unit null, #2822): its value's text, unit and all, as
        // its options show it; #3241's percentage rows showed "0.0", their "%" lost)
        const value = gamesValue ? (s.text || t("Game's")) : unit === null ? textsOf(d, [s.value])[0]!
          : unit === "x" ? `x${number}` : `${number}${unit}`;
        return <Field label={d.label}>
          <Row gap="$space.2" align="center">{slider}<Text style={st.fogValue}>{value}</Text></Row>
        </Field>;
      }
      return (
        <Field label={d.label}>
          {slider}
        </Field>
      );
    }
    case "link":
      return <PageLink d={d} s={s} help={help} opens={d.opens} go={go} focus={focus} />;
    case "button":
      // (a button that picks from a list: its own page, one button a choice)
      if (d.picks)
        return <PageLink d={d} s={s} help={help} opens={pickPage(d.page, d.key)} go={go} focus={focus} />;
      // (a button with its action's word (Test microphone: Start test): a row as every other, its name the label, the
      //  button in the controls' place; one with none, across the row as a link is)
      if (s.text || d.verb) {
        return (
          <Field label={d.label}>
            <Button variant="secondary" label={d.label} focusKey={d.key} autoFocus={focus} help={help || undefined}
              disabled={s.locked !== ""} onPress={() => press(d, go)}>
              {s.text || d.verb}
            </Button>
          </Field>
        );
      }
      return (
        <Button variant="row" label={d.label} focusKey={d.key} autoFocus={focus} help={help || undefined}
          disabled={s.locked !== ""} onPress={() => press(d, go)}>
          <Text>{d.label}</Text>
        </Button>
      );
    case "text":
      return (
        <Field label={d.label}>
          <TextInput label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled} value={s.text}
            placeholder={t("None")}
            onSubmit={(t) => settle(d.key, host.putText(d.key, t))} />
        </Field>
      );
    case "keybind":
      return <KeybindRow {...props} />;
    case "line":   // (a line with a range is a meter: its text, then its level as the kit's bar, lo to hi; the Microphone level's)
      return d.hi > d.lo ? (
        <Column gap="$space.1" style={st.line}>
          <Text>{s.text || d.label}</Text>
          <Progress value={Math.max(0, s.value - d.lo)} max={d.hi - d.lo} style={st.meter} />
        </Column>
      ) : <Note>{d.label}</Note>;
    case "binding":
      return <BindingRow {...props} />;
    default:
      return null;
  }
}

/** A picking button's page (its `picks`): the kit's PickList of the choice's values under its headings, a press setting
 *  the choice to the value and then pressing the button. A button whose row shows the choice's value (PICK_VALUES) has
 *  it checked. */
export function PickRows({ decls, button, go }: { decls: readonly SettingsHostDecl[]; button: string; go: Go }) {
  const d = decls.find((x) => x.key === button);
  const list = decls.find((x) => x.key === d?.picks);
  const s = useRow(button);
  const picked = useRow(list?.key ?? button);
  const state = d ? rowState(d, s) : null;
  if (!d || !list || !state)
    return null;
  const values = valuesOf(list, CHOICES) ?? [];
  const names = shownOrder(list, values, textsOf(list, values));
  const options = shownOrder(list, values).map((v, i) => ({ value: v, label: names[i]! }));
  return (
    <PickList options={options} headings={list.headings} focusKey={button} help={helpOf(d, state) || undefined}
      disabled={state.locked !== ""} value={valueKeyOf(d) === list.key && state.locked === "" ? picked?.value : undefined}
      onPick={(v) => { set(list, v); press(d, go); }} />
  );
}

/** A checklist page's rows (layout.ts `checklist`) as the kit's Checklist, under the page's headings: a toggle a thing
 *  had or not, a slider a count, a choice a level. Drawn again when any row of the page changes; only a changed row's
 *  line then. */
export function ChecklistRows({ decls, page, target }: { decls: readonly SettingsHostDecl[]; page: string;
  target?: string }) {
  const keys = useMemo(() => pageKeys(decls, page), [decls, page]);
  useRows(keys, (rows) => rows);
  const sections: { title?: string; id?: string; items: ChecklistItem[] }[] = [{ items: [] }];
  const byKey = new Map<string, SettingsHostDecl>();
  for (const l of pageLines(decls, page, keptRow)) {
    if ("heading" in l) {
      sections.push({ title: l.heading.label, id: `${page}:${l.heading.label}`, items: [] });
      continue;
    }
    const { row: d, state: s } = l;
    const common = { key: d.key, label: d.label, help: helpOf(d, s) || undefined, disabled: s.fixed || s.locked !== "",
      autoFocus: target === d.key || undefined };
    const items = sections.at(-1)!.items;
    byKey.set(d.key, d);
    if (d.kind === "toggle")
      items.push({ ...common, kind: "check", value: s.value !== 0 });
    else if (d.kind === "slider" && d.mod === "system/cheats" && d.key === "inv_rupees" && s.locked !== "")
      items.push({ ...common, kind: "text", text: t("Unavailable") });
    else if (d.kind === "slider")
      items.push({ ...common, kind: "count", value: s.value, min: d.lo, max: d.hi, step: Math.max(d.step, 1) });
    else if (d.kind === "choice") {
      const values = valuesOf(d, CHOICE_OPTIONS, s.value) ?? [];
      items.push({ ...common, kind: "level", value: Math.max(values.indexOf(s.value), 0), levels: textsOf(d, values) });
    }
  }
  return (
    <Checklist sections={sections}
      onChange={(key, v) => { const d = byKey.get(key); if (d) set(d, d.kind === "choice" ? d.lo + v : v); }} />
  );
}

/** The rows the banner's power menu presses, in its order (Save, Restart, Quit): on no page. */
export const POWER_KEYS: readonly string[] = ["save", "restart", "quit"];

/** The Controls page's Reset to defaults (every binding's): on the Keyboard and Controller pages, at their end. */

/** A row's look, drawn again only when its declaration or its state changed (memo). */
const SettingLine = memo(SettingLineOf);

/** The Microphone level line: the test's levels and what it hears, in the menu's words, and the adjusted level's bar. */
function MicLine({ d }: { d: SettingsHostDecl }) {
  const status = useStatus();
  const m = micTexts(status.mic.state, status.mic.levels);
  const said = (x: { key: string; vars: readonly (number | string)[] }) => t(x.key, [...x.vars]);
  const what = m.status.map(said).join("");
  return (
    <Column gap="$space.1" style={st.line}>
      <Text>{`${d.label}: ${said(m.label)}`}</Text>
      <Progress value={Math.min(Math.max(status.mic.levels[1], 0), 1000)} max={1000} style={st.meter} />
      {what ? <Text style={st.muted}>{what}</Text> : null}
    </Column>
  );
}

/** The empty Play recording page's line: none yet, and a press records one (Record input's press). */
function NoRecordings({ d }: { d: SettingsHostDecl }) {
  return (
    <Button variant="secondary" label={d.label} focusKey={d.key} help={fitHelp(d.help, []) || undefined}
      onPress={() => settle("record_input", host.press("record_input"))}>
      <Text>{d.label}</Text>
      <Text style={st.muted}>{t("Record one")}</Text>
    </Button>
  );
}

/** A row's line: its row (useRow), drawn again only when that row changed or its declaration did. */
function RowLineOf({ d, go, hasDlss, focus, custom, customFocus }: { d: SettingsHostDecl; go: Go;
  hasDlss?: boolean; focus?: true; custom?: SettingsHostDecl; customFocus?: true }): UiNode {
  const s = rowState(d, useRow(d.key));
  return s ? <SettingLine d={d} s={s} go={go} hasDlss={hasDlss} focus={focus} custom={custom}
    customFocus={customFocus} /> : null;
}
const RowLine = memo(RowLineOf);

// (a heading's own room over it parts it from the rows before: a page that starts with one has none to part)
// (a note row's N64 button, n64Note: the hint's disc, in the label's line)
const own = styles({
  firstSection: { margin: { top: "$space.1" } },
  n64: { size: { width: NOTE_SIDE, height: NOTE_SIDE }, flexShrink: 0 },
  // (a note row's button letter before its disc: one width for every letter, so the discs line up)
  n64Letter: { size: { width: 18 }, textAlign: "center", flexShrink: 0 },
});

/** A page's rows, its headings made sections; a section with no row shown is left out. Laid out again only when
 *  `layout` (what of the rows is shown: the menu's useRows), `up` (which mods its links show with run: shared.ts
 *  modsNow) or the microphone test changed; each line reads its own row. */
function PageRowsOf({ decls, page, go, target }: { decls: readonly SettingsHostDecl[]; layout: string; up: string;
  page: string; go: Go; target?: string }) {
  const out: UiNode[] = [];
  let section: UiNode[] | null = null;
  let title = "";
  let wanted = false;   // (the section holds the row a search led to: opened if shut)
  const flush = () => {
    if (section?.length) {
      out.push(
        <Section key={`@section:${title}`} id={`${page}:${title}`} title={title} reveal={wanted}
          style={out.length === 0 ? own.firstSection : undefined}>{section}</Section>);
    }
    section = null;
    wanted = false;
  };
  // (the Play recording page's empty line: only while nothing else on it is shown; its rows are that page's, read with it)
  const recordings = () => RECORDING_ROWS.some((k) => keptRow(k)?.shown);
  const testing = useStatusOf((s) => (s.mic.state & 1) !== 0);
  const hasDlss = decls.some((d) => d.key === "dlss");
  // (the Bindings page's Mods section leaves out the keybinds that are rows of the page: the shortcuts)
  const rowKeys = new Set(decls.filter((d) => d.kind === "keybind").map((d) => `${d.mod}:${d.key}`));
  for (const l of pageLines(decls, page, keptRow, modRuns)) {
    if ("heading" in l) {
      flush();
      section = [];
      title = l.heading.label;
      continue;
    }
    const key = l.row.key;
    if ((key === "no_recordings" && recordings()) || (key === "microphone_level" && !testing))
      continue;   // (the meter only while the test runs)
    if (POWER_KEYS.includes(key))
      continue;   // (Save, Restart and Quit: the banner's power menu's, main.tsx)
    if (key === CUSTOM_OUTPUT_SIZE)
      continue;   // (its field is the Output resolution's line's: OutputResRow)
    const focus = target === key || target?.startsWith(`${key}:`) ? true : undefined;
    // (a search's Custom output size: the Output resolution's line, its field focused)
    const customFocus = key === OUTPUT_RES && target === CUSTOM_OUTPUT_SIZE ? true : undefined;
    wanted ||= (focus === true || customFocus === true) && section !== null;
    const line = key === "microphone_level" ? <MicLine key={key} d={l.row} />
      : key === "no_recordings" ? <NoRecordings key={key} d={l.row} />
      : key === "mod_bindings" ? <ModBindings key={key} go={go} skip={rowKeys} />
      : key === "fixed_keys" ? <Note key={key} tone="muted" style={st.line}>{l.row.label}</Note>
      : <RowLine key={key} d={l.row} go={go} hasDlss={hasDlss} focus={focus}
        custom={key === OUTPUT_RES ? decls.find((x) => x.key === CUSTOM_OUTPUT_SIZE) : undefined}
        customFocus={customFocus} />;
    (section ?? out).push(line);
  }
  flush();
  return <>{out}</>;
}
export const PageRows = memo(PageRowsOf);
