// A page's rows, each drawn as the game declares it (longshot/settings-host), from the store's rows
// (longshot/settings-host/store): a line reads its own row (useRow) and is drawn again only when that row changes.

import { Text, memo, styles, useMemo, useState } from "longshot/ui";
import type { StyleRef, UiNode } from "longshot/ui";
import { Button, Checkbox, Checklist, Choice, Column, Field, Keybind, Link, Note, PickList, Progress, Row, Section, Slider,
  TextInput } from "longshot/ui/kit";
import type { ChecklistItem } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import type { SettingsHostDecl, SettingsHostRow } from "longshot/settings-host";
import { keptRow, useDecls, useRow, useRows, useStatus, useStatusOf } from "longshot/settings-host/store";
import { t } from "longshot/i18n";
import { BIND, CHOICES, CHOICE_OPTIONS, choiceMost, CUSTOM_OUTPUT_SIZE, FIXED_RESOLUTION_DEFAULT, OUTPUT_RES, RECORDING_ROWS, UPSCALER, askingOf,
  bindValue,
  countPageOf, fitHelp, helpOf, isFullScaleUpscaler, micTexts, nativeUpscalerOf, ownedOf, pageKeys, pageLines, pickPage,
  resolutionChoices, resolutionStopValues, rowState, shownOrder, snapRenderResolution, swapOf, upscalerEngine,
  upscalerEngines, upscalerLabels, valueKeyOf, valuesOf } from "./view.ts";
import { lay, set, settle, st, textsOf, withNote } from "./shared.ts";
import type { Go } from "./shared.ts";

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
  /** A binding's page: its keys' row (the Keyboard page) or its gamepad's (the Controller page). */
  readonly bind?: "keys" | "pad";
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
  const fullScale = isFullScaleUpscaler(upscaler);
  const dlssLocked = dlssRow.fixed || dlssRow.locked !== "";
  const stops = fullScale && dlssLocked ? [] : resolutionStopValues(d, upscaler, s.value);
  const rawLabels = stops.length ? textsOf(d, stops) : [];
  const labels = fullScale ? rawLabels : rawLabels.map((text, i) => withNote(d, s, stops[i]!, text));
  const { choices, index } = resolutionChoices(d, upscaler, s.value, t, labels, !dlssLocked);
  const options = choices.map((c) => fullScale && c.resolution === null ? withNote(d, s, 1, c.label) : c.label);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "" || (fullScale && dlssLocked);
  const fixedReset = snapRenderResolution(upscaler, d.default !== 0 ? d.default : FIXED_RESOLUTION_DEFAULT);
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={options} value={index}
        onReset={() => {
          if (fullScale && dlssLocked)
            return;
          set(d, fixedReset);
          if (fullScale)
            settle("dlss", host.set("dlss", upscalerEngine(upscaler)));
        }}
        onChange={(i) => {
          const picked = choices[i];
          if (!picked)
            return;
          if (picked.resolution !== null)
            set(d, picked.resolution);
          if (picked.upscaler !== null && picked.upscaler !== upscaler && !dlssLocked)
            settle("dlss", host.set("dlss", picked.upscaler));
        }} />
    </Field>
  );
}

/** The Upscaler row: the engines alone (upscalerEngines), the engine shown while its native AA runs (DLAA shows NVIDIA
 *  DLSS: its 100% is on the Render resolution row). Choosing the engine that runs keeps its native AA; another engine
 *  is set as it is (its own, scaled from a smaller 3D), or its native AA where that alone runs here. */
function UpscalerRow({ d, s, style, focus }: RowProps) {
  const values = upscalerEngines(d, s.value);
  const engine = upscalerEngine(s.value);
  const help = helpOf(d, s);
  const disabled = s.fixed || s.locked !== "";
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={upscalerLabels(d, values, textsOf(d, values), t)} value={Math.max(values.indexOf(engine), 0)}
        onReset={() => resetRow(d)}
        onChange={(i) => {
          const v = values[i];
          if (v === undefined || v === engine)
            return;
          const native = nativeUpscalerOf(v);
          set(d, d.notPickable.includes(v) && native !== null && !d.notPickable.includes(native) ? native : v);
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
  // names the picture drawn while it is locked (graphics mod.toml's textWhen: the Handheld profile's, HOS_ASPECT's).
  const valueText = (d.page === "sim_turf_settings" || d.key === "ultrawide") && s.text ? s.text : undefined;
  const texts = textsOf(d, values).map((text, i) => withNote(d, s, values[i]!, text));
  return (
    <Field label={d.label} style={style}>
      <Choice label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled}
        options={shownOrder(d, values, texts)} value={index} valueText={valueText} onReset={() => resetRow(d)}
        onChange={(i) => { const v = shown[i]; if (v !== undefined) set(d, v); }} />
    </Field>
  );
}

/** A binding's row on the Keyboard or the Controller page (`bind`): its name, then in the one control width its two
 *  keys (Keybinds: a press listens for the next key or mouse button, Delete there clears it; Delete on a key not
 *  listening puts its default back) or its gamepad's two inputs (choices
 *  of the renderer's inputs; the row is one stop: Confirm enters it, the directions go between the two, Confirm again
 *  opens the one's list, Back leaves it), and Reset (its defaults back, asked first), off while they are its defaults; a binding
 *  with a toggle has it as a checkbox row under it. An input another control uses is asked first (Rebind or Cancel). */
function BindingRow({ d, s, go, bind, focus }: RowProps) {
  const b = host.binding(d.key);
  if (!b)
    return null;
  const disabled = s.fixed || s.locked !== "";
  const set = (slot: number, input: number | string | null) => {
    const question = host.bindQuestion(d.key, slot, input);
    if (question) {
      go({ kind: "ask", asking: swapOf(d, question, slot, input, t) });
    } else
      settle(d.key, host.bind(d.key, slot, input, false));
  };
  const onText = b.toggle === null ? "" : host.texts(d.key, [bindValue(BIND.toggle, 1)])[0] ?? "";
  const names = b.inputs.map((x) => x.name);
  const reset = () => press(d, go);
  const inputs = bind === "pad"
    ? (b.pad ? BIND.pad.map((slot, k) => (
      <Choice key={`pad${slot}`} style={st.bindInput} label={d.label} focusKey={`${d.key}:pad${slot}`} arrows={false}
        autoFocus={k === 0 ? focus : undefined}
        disabled={disabled} options={names} value={Math.max(names.indexOf(b.pad?.[k] ?? ""), 0)} onReset={reset}
        onChange={(i) => { const x = b.inputs[i]; if (x) set(slot, x.code); }} />
    )) : null)
    : BIND.keys.map((slot, k) => (
      <Keybind key={`key${slot}`} style={st.bindInput} label={d.label} focusKey={`${d.key}:key${slot}`}
        autoFocus={k === 0 ? focus : undefined}
        disabled={disabled} value={b.keys[k] ?? ""} onReset={reset}
        onChange={(name) => set(slot, name === "" ? null : name)} />
    ));
  if (!inputs)
    return null;
  return (
    <>
      <Field label={d.label} enter={bind === "pad"}>
        <Row gap="$space.2">
          {inputs}
          {/* (beside the keys, Reset; beside the gamepad's choices none. Delete on an input resets the control, as the
              page's hint says) */}
          {bind === "pad" ? null : (
            <Button label={d.label} focusKey={`${d.key}:reset`} disabled={b.isDefault} onPress={reset}>
              {d.verb || t("Reset")}
            </Button>
          )}
        </Row>
      </Field>
      {b.toggle !== null ? (
        // (the whole row the control, as every checkbox's: Down reaches it from any of the inputs over it)
        <Checkbox label={`${d.label}: ${t("Toggle")}`} focusKey={`${d.key}:toggle`} disabled={disabled}
          value={b.toggle === onText} help={TOGGLE_HELP[d.key] ? t(TOGGLE_HELP[d.key]) : undefined}
          onChange={(on) => set(BIND.toggle, on ? 1 : 0)} />
      ) : null}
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
      const RowComp = props.hasDlss && d.key === "resolution" && d.lo === 0 && d.hi === 9 ? ResolutionRow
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
      // (a key the engine reads (the Compact menu key): a press listens for the next key or mouse button, Delete
      //  there clears it; Delete on it not listening puts its default back)
      return (
        <Field label={d.label}>
          <Keybind label={d.label} focusKey={d.key} autoFocus={focus} help={help} disabled={disabled} value={s.text}
            onReset={() => resetRow(d)}
            onChange={(name) => settle(d.key, host.putText(d.key, name))} />
        </Field>
      );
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
const BINDINGS_RESET = "bindings_reset";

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
function RowLineOf({ d, go, bind, hasDlss, focus, custom, customFocus }: { d: SettingsHostDecl; go: Go;
  bind?: "keys" | "pad"; hasDlss?: boolean; focus?: true; custom?: SettingsHostDecl; customFocus?: true }): UiNode {
  const s = rowState(d, useRow(d.key));
  return s ? <SettingLine d={d} s={s} go={go} bind={bind} hasDlss={hasDlss} focus={focus} custom={custom}
    customFocus={customFocus} /> : null;
}
const RowLine = memo(RowLineOf);

// (a heading's own room over it parts it from the rows before: a page that starts with one has none to part)
const own = styles({ firstSection: { margin: { top: "$space.1" } } });

/** A page's rows, its headings made sections; a section with no row shown is left out. Laid out again only when
 *  `layout` (what of the rows is shown: the menu's useRows) or the microphone test changed; each line reads its own
 *  row. */
function PageRowsOf({ decls, page, go, bind, target }: { decls: readonly SettingsHostDecl[]; layout: string;
  page: string; go: Go; bind?: "keys" | "pad"; target?: string }) {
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
  for (const l of pageLines(decls, page, keptRow)) {
    if ("heading" in l) {
      if (bind)
        continue;   // (the bindings' pages: their rows alone, under the page's title)
      flush();
      section = [];
      title = l.heading.label;
      continue;
    }
    const key = l.row.key;
    if ((key === "no_recordings" && recordings()) || (key === "microphone_level" && !testing))
      continue;   // (the meter only while the test runs)
    // (the bindings and their Reset to defaults on the Keyboard and Controller pages alone; those pages show nothing else)
    if (POWER_KEYS.includes(key))
      continue;   // (Save, Restart and Quit: the banner's power menu's, main.tsx)
    const binds = l.row.kind === "binding" || key === BINDINGS_RESET;
    if (binds !== (bind !== undefined))
      continue;
    // (a binding's focus key is its first input's)
    if (key === CUSTOM_OUTPUT_SIZE)
      continue;   // (its field is the Output resolution's line's: OutputResRow)
    const focus = target === key || target?.startsWith(`${key}:`) ? true : undefined;
    // (a search's Custom output size: the Output resolution's line, its field focused)
    const customFocus = key === OUTPUT_RES && target === CUSTOM_OUTPUT_SIZE ? true : undefined;
    wanted ||= (focus === true || customFocus === true) && section !== null;
    const line = key === "microphone_level" ? <MicLine key={key} d={l.row} />
      : key === "no_recordings" ? <NoRecordings key={key} d={l.row} />
      : <RowLine key={key} d={l.row} go={go} bind={bind} hasDlss={hasDlss} focus={focus}
        custom={key === OUTPUT_RES ? decls.find((x) => x.key === CUSTOM_OUTPUT_SIZE) : undefined}
        customFocus={customFocus} />;
    (section ?? out).push(line);
  }
  flush();
  return <>{out}</>;
}
export const PageRows = memo(PageRowsOf);
