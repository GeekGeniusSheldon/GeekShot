// The questions drawn in the page's stead: the game's own (Restart Needed, the Output resolution preview's Keep
// changes? and its countdown, from its status), and the menu's asking (a row's `confirm`, a binding another control
// uses: Rebind or Cancel).

import { Box, Scroll, Text } from "longshot/ui";
import type { UiNode } from "longshot/ui";
import { Button, Row, Section } from "longshot/ui/kit";
import * as host from "longshot/settings-host";
import type { SettingsHostStatus } from "longshot/settings-host";
import { t } from "longshot/i18n";
import { listOf, questionOf } from "./view.ts";
import type { Asking } from "./view.ts";
import { settle, st } from "./shared.ts";
import type { Go } from "./shared.ts";

/** The page's root: the hosted body whole. */
export function Page({ children }: { children?: UiNode }) {
  return <Box style={st.page}>{children}</Box>;
}

/** What scrolls in the page: its rows, down. */
export function Body({ children }: { children?: UiNode }) {
  return <Scroll style={st.fill}><Box style={st.rows}>{children}</Box></Scroll>;
}

/** A question in the page's stead: its title, its text, a line under it, and its two buttons. */
function Question({ title, text, hint, children }: { title: string; text: string; hint?: string; children?: UiNode }) {
  return (
    <Page>
      <Body>
        <Section title={title}>
          <Text>{text}</Text>
          {hint ? <Text style={st.muted}>{hint}</Text> : null}
          <Row>{children}</Row>
        </Section>
      </Body>
    </Page>
  );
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
