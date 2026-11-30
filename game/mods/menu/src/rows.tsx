// A page's rows, each drawn as the game declares it (longshot/settings-host), from the store's rows
// (longshot/settings-host/store): a line reads its own row (useRow) and is drawn again only when that row changes.

import { Choice, Keybind, Slider, Text, TextInput, memo } from "longshot/ui";
import type { StyleRef, UiNode } from "longshot/ui";
import { Button, Column, Field, Progress, Row, Section, Toggle } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import type { SettingsHostDecl, SettingsHostRow, SettingsHostStatus } from "longshot/settings-host";
import { keptRow, useRow } from "longshot/settings-host/store";
import { t } from "longshot/i18n";
import { BIND, CHOICES, RECORDING_ROWS, askingOf, bindValue, helpOf, micTexts, pageLines, rowState, swapOf,
  valuesOf } from "./view.ts";
import { set, settle, st, textsOf } from "./shared.ts";
import type { Go } from "./shared.ts";
import { tune } from "./tune.tsx";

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
  /** A link's: the page Back left, its link focused again (autoFocus). */
  readonly came?: string | null;
  /** Its Field's style. */
  readonly style?: StyleRef;
  /** A button after its input, in the Field's control. */
  readonly after?: UiNode;
}

/** A press of the row: asked first when it has a question. */
function press(d: SettingsHostDecl, go: Go) {
  if (d.confirm)
    go({ kind: "ask", asking: askingOf(d, { kind: "press" }, t) });
  else
    settle(d.key, host.press(d.key));
}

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

/** A row's look, drawn again only when its declaration or its state changed (memo). */
const SettingLine = memo(SettingLineOf);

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

/** A row's line: its row (useRow), drawn again only when that row changed or its declaration did. */
function RowLineOf({ d, go, came }: { d: SettingsHostDecl; go: Go; came?: string | null }): UiNode {
  const s = rowState(d, useRow(d.key));
  return s ? <SettingLine d={d} s={s} go={go} came={came} /> : null;
}
const RowLine = memo(RowLineOf);

/** A page's rows, its headings made sections; a section with no row shown is left out. Laid out again only when
 *  `layout` (what of the rows is shown: the menu's useRows) or the status changed; each line reads its own row. */
function PageRowsOf({ decls, status, page, go, came }: { decls: readonly SettingsHostDecl[]; layout: string;
  status: SettingsHostStatus; page: string; go: Go; came?: string | null }) {
  const out: UiNode[] = [];
  let section: UiNode[] | null = null;
  let title = "";
  const flush = () => {
    if (section)
      out.push(<Section key={`@section:${out.length}`} title={title}>{section}</Section>);
    section = null;
  };
  // (the Play recording page's empty line: only while nothing else on it is shown; its rows are that page's, read with it)
  const recordings = () => RECORDING_ROWS.some((k) => keptRow(k)?.shown);
  const testing = (status.mic.state & 1) !== 0;
  for (const l of pageLines(decls, page, keptRow)) {
    if ("heading" in l) {
      flush();
      section = [];
      title = l.heading.label;
      continue;
    }
    const key = l.row.key;
    if ((key === "no_recordings" && recordings()) || (key === "microphone_level" && !testing))
      continue;   // (the meter only while the test runs)
    const line = key === "microphone_level" ? <MicLine key={key} d={l.row} status={status} />
      : key === "no_recordings" ? <NoRecordings key={key} d={l.row} />
      : <RowLine key={key} d={l.row} go={go} came={l.row.kind === "link" ? came : undefined} />;
    (section ?? out).push(line);
  }
  flush();
  return <>{out}</>;
}
export const PageRows = memo(PageRowsOf);
