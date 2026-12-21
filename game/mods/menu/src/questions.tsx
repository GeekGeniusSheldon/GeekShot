// The questions drawn in the page's stead: the game's own (Restart Needed, the Output resolution preview's Keep
// changes? and its countdown, from its status), and the menu's asking (a row's `confirm`, a binding another control
// uses: Rebind or Cancel); and the power menu's dialog (Save, Restart, Quit).

import { Scroll, Text, styles, useEffect, useRef, useState } from "longshot/ui";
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
  // (a short answer, Saving… or Game saved., keeps about the width of the question before it)
  dialog: { alignSelf: "end", minSize: { width: "32%" }, maxSize: { width: "48%", height: "100%" },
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

type SaveStatus = SettingsHostStatus["save"];
type SaveResult = SaveStatus | { state: "failed"; why: "superseded" };

export function usePowerSave(power: Power | null | undefined, open: boolean, status: SettingsHostStatus, go: Go) {
  const lastRun = useRef<number | null>(null);
  const pending = useRef<Power | null>(null);
  const [result, setResult] = useState<SaveResult | null>(null);
  const cancel = () => {
    const p = pending.current;
    pending.current = null;
    if (p?.then && p.run !== null) {
      const key = `cancel_save_power/${p.run}`;
      settle("cancel_save_power", host.press(key));
    }
  };
  const dismiss = () => {
    cancel();
    go({ kind: "power", power: null });
  };
  const submit = (p: Power) => {
    if (pending.current)
      return;
    const key = p.then ? "save_power" : "save";
    const before = host.status().save?.run;
    const pressed = host.press(key);
    const after = host.status().save?.run;
    const last = lastRun.current;
    // The status may still show an earlier request. Order request numbers across the unsigned wrap.
    const base = last !== null && (before === undefined || ((before - last) >>> 0) >= 0x80000000)
      ? last : before ?? 0;
    const run = after !== undefined && after !== before ? after : (base + 1) >>> 0;
    const requested = { ...p, run };
    lastRun.current = run;
    pending.current = requested;
    setResult(null);
    go({ kind: "power", power: requested });
    const refused = () => {
      if (pending.current !== requested)
        return;
      pending.current = null;
      lastRun.current = last;
      setResult({ run, state: "failed", why: "" });
    };
    settle(key, pressed);
    void pressed.then((ok) => {
      if (!ok)
        refused();
    }, refused);
  };
  const save = status.save;
  useEffect(() => {
    if (!power) {
      cancel();
      return;
    }
    if (!open) {
      dismiss();
      return;
    }
    if (pending.current !== power || !save || power.run === null)
      return;
    if (save.run !== power.run) {
      // The host reports only its latest request. An older frame can still arrive across a u32 wrap.
      if (((save.run - power.run) >>> 0) < 0x80000000) {
        cancel();
        setResult({ state: "failed", why: "superseded" });
      }
      return;
    }
    if (save.state === "failed")
      cancel();
    else if (save.state === "saved" && !status.question)
      pending.current = null;
    else
      return;
    setResult(save);
    if (save.state === "saved" && power.then) {
      dismiss();
      settle(power.then, host.press(power.then));
    }
  }, [power, open, status.question, save?.run, save?.state, save?.why]);
  return { submit, dismiss, result };
}

// Group failures by what the player can do next. The save log keeps the underlying reason.
function failure(why: SaveResult["why"]): string {
  switch (why) {
    case "cutscene": return t("You can't save during a conversation or cutscene.");
    case "loading": return t("You can't save while the game is loading.");
    case "title": return t("You can't save on the title screen.");
    case "paused": return t("Wait for the pause menu to open fully or return to the game, then try again.");
    // An earlier request can block submission even when Link is standing on safe ground.
    case "pending": return t("Another save is pending. Please try again shortly.");
    case "busy": return t("Saving is taking longer than expected. The game may still finish saving.");
    case "no_slot": return t("Couldn't find a safe autosave slot.");
    case "restricted": return t("The game has disabled saving for now.");
    // Call out mod data separately because game progress can commit even when mod storage fails.
    case "mod_storage_failed": return t("Longshot couldn't save mod data. Your game progress may still have been saved.");
    // The game's files are on disk, the mods' data was not in time.
    case "published_unconfirmed": return t("Game progress was saved. Check the save list before trying again.");
    // Folder access is one possible cause. A timeout alone tells us nothing about permissions.
    case "unconfirmed": return t("Longshot couldn't confirm the save. The game may still finish saving.");
    // Superseded requests share the fallback because the player has no more specific action than retrying.
    default: return t("Couldn't save the game. Please try again.");
  }
}

export function PowerQuestion({ p, result, submit, dismiss }: { p: Power; result: SaveResult | null;
  submit: (p: Power) => void; dismiss: () => void }) {
  const state = p.run === null ? null : result?.state ?? "saving";
  const act = () => {
    dismiss();
    if (p.then)
      settle(p.then, host.press(p.then));
  };
  const title = t(p.then === "restart" ? "Restart" : p.then === "quit" ? "Quit" : "Save");
  if (state === null) {
    const restart = p.then === "restart";
    return (
      <Question title={title} text={p.question} banner>
        <Button focusKey="@no" autoFocus onPress={dismiss}>{t("Cancel")}</Button>
        {/* Keep Save reachable from Cancel. Each press asks the game to check again. */}
        <Button focusKey="@save" onPress={() => submit(p)}>
          {t(restart ? "Save and Restart" : "Save and Quit")}
        </Button>
        <Button focusKey="@yes" onPress={act}>
          <Text style={st.danger}>{t(restart ? "Restart without saving" : "Quit without saving")}</Text>
        </Button>
      </Question>
    );
  }
  const text = state === "saved" ? t("Game saved.")
    : state === "failed" ? failure(result?.why ?? "") : t("Saving…");
  return (
    <Question title={title} text={text} banner>
      <Button focusKey="@no" autoFocus onPress={dismiss}>{t(state === "saving" && p.then ? "Cancel" : "OK")}</Button>
    </Question>
  );
}
