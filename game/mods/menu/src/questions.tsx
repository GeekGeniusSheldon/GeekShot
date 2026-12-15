// The questions drawn in the page's stead: the game's own (Restart Needed, the Output resolution preview's Keep
// changes? and its countdown, from its status), and the menu's asking (a row's `confirm`, a binding another control
// uses: Rebind or Cancel); and the power menu's dialog (Save, Restart, Quit).

import { Scroll, Text, styles, useEffect } from "longshot/ui";
import type { UiNode } from "longshot/ui";
import { Button, Card, Column, Note, Page, PageBody, Row, Section } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import type { SettingsHostStatus } from "longshot/settings-host";
import { useRow } from "longshot/settings-host/store";
import { t } from "longshot/i18n";
import { listOf, questionOf } from "./view.ts";
import type { Asking, Power } from "./view.ts";
import { settle, st } from "./shared.ts";
import type { Go } from "./shared.ts";

const own = styles({
  answers: { margin: { top: "$space.3" } },
  dialog: { alignSelf: "end", maxSize: "100%",
    padding: { left: "$space.2", right: "$space.2", top: "$space.5", bottom: "$space.5" } },
  content: { margin: { top: 0 }, flexShrink: 0 },
});

function PowerCard({ children }: { children?: UiNode }) {
  const compact = !!useRow("compact_menu")?.value;
  return <Card over compact={compact} style={own.dialog}><Scroll>{children}</Scroll></Card>;
}

/** The power menu's questions fit their contents under Exit. Other questions use the usual page. */
function Question({ title, text, hint, banner, children }: { title: string; text: string; hint?: string;
  banner?: boolean; children?: UiNode }) {
  const content = (
    <Section title={title} collapsible={false} style={banner ? own.content : undefined}>
      <Note>{text}</Note>
      {hint ? <Note tone="muted">{hint}</Note> : null}
      {banner ? <Column gap="$space.1" style={[st.line, own.answers]}>{children}</Column>
        : <Row style={[st.line, own.answers]}>{children}</Row>}
    </Section>
  );
  return banner ? <PowerCard>{content}</PowerCard>
    : <Page><PageBody>{content}</PageBody></Page>;
}

/** The game's question waiting (Restart Needed, Keep changes?), over everything, or null; the restart's default is
 *  Restart Now. */
export function gameQuestion(status: SettingsHostStatus): UiNode | null {
  const q = questionOf(status.question, status.previewSeconds, listOf(status.restart, (k, v) => t(k, v)));
  if (!q)
    return null;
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

/** The menu's own question (a row's confirm, a binding's swap): yes does what was asked. */
export function Asked({ a, go }: { a: Asking; go: Go }) {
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

/** A save asked of the game: its request, which `status().save` answers (each press is a new one). */
export function askSave(): number {
  const before = host.status().save;
  settle("save", host.press("save"));
  return before.run + 1;
}

function failure(why: SettingsHostStatus["save"]["why"]): string {
  switch (why) {
    case "cutscene": return t("You can't save during a conversation or cutscene.");
    case "loading": return t("You can't save while the game is loading.");
    case "title": return t("You can't save on the title screen.");
    case "paused": return t("Close the game's pause menu and try again.");
    case "busy": return t("Saving is delayed. The game may save once Link reaches a safe position.");
    default: return t("The game couldn't be saved now.");
  }
}

/** The power menu's dialog. Restart and Quit ask first: Cancel, save then act, or act without a save. Then, and for
 *  Save alone, how the save goes: what follows it is pressed only once the game's save is written. */
export function PowerQuestion({ p, save, go }: { p: Power; save: SettingsHostStatus["save"]; go: Go }) {
  const state = p.run === null ? null : save.run === p.run ? save.state : "saving";
  const done = () => go({ kind: "power", power: null });
  const act = () => {
    done();
    if (p.then)
      settle(p.then, host.press(p.then));
  };
  useEffect(() => {
    if (state === "saved" && p.then)
      act();
  }, [state]);
  const title = t(p.then === "restart" ? "Restart" : p.then === "quit" ? "Quit" : "Save");
  if (state === null) {
    const restart = p.then === "restart";
    return (
      <Question title={title} text={p.question} banner>
        <Button focusKey="@no" autoFocus onPress={done}>{t("Cancel")}</Button>
        <Button focusKey="@save" onPress={() => go({ kind: "power", power: { ...p, run: askSave() } })}>
          {t(restart ? "Save and Restart" : "Save and Quit")}
        </Button>
        <Button focusKey="@yes" onPress={act}>
          <Text style={st.danger}>{t(restart ? "Restart without saving" : "Quit without saving")}</Text>
        </Button>
      </Question>
    );
  }
  const text = state === "saved" ? t("Game saved.")
    : state === "failed" ? failure(save.why) : t("Saving…");
  return (
    <Question title={title} text={text} banner>
      <Button focusKey="@no" autoFocus onPress={done}>{t(state === "saving" && p.then ? "Cancel" : "OK")}</Button>
    </Question>
  );
}
