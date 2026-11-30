// The tune bar: one slider's row in a strip at the screen's bottom, over the live game (the old menu's tune mode).

import { Slider, Text, Window, mount } from "longshot/ui";
import type { Mounted } from "longshot/ui";
import { Button, Row } from "longshot/ui/kit";
import type { SettingsHostDecl } from "longshot/settings-host";
import { useRow } from "longshot/settings-host/store";
import { t } from "longshot/i18n";
import { CHOICES, helpOf, valuesOf } from "./view.ts";
import { set, textsOf } from "./shared.ts";

let tuneBar: Mounted | null = null;

/** A slider's row alone, in a docked window that leaves the game its input and its picture: changed while watching. */
function TuneBar({ d }: { d: SettingsHostDecl }) {
  const s = useRow(d.key);
  if (!s)
    return null;
  const values = d.unit === null ? valuesOf(d, CHOICES) : null;
  return (
    <Window title={d.label} dock="bottom" passInput>
      <Row align="center">
        <Text>{d.label}</Text>
        <Slider label={d.label} focusKey={d.key} help={helpOf(d, s)} value={s.value} min={d.lo} max={d.hi}
          step={Math.max(d.step, 1)} unit={d.unit || undefined} displayScale={d.displayScale ?? undefined}
          options={values ? textsOf(d, values) : undefined} commitOnRelease={d.flags.commitOnRelease || undefined}
          onChange={(v) => set(d, Math.round(v))} />
        <Button focusKey="@tune-done" onPress={() => { tuneBar?.unmount(); tuneBar = null; }}>{t("Done")}</Button>
      </Row>
    </Window>
  );
}

/** The tune bar of `d`, in place of any before. */
export function tune(d: SettingsHostDecl) {
  tuneBar?.unmount();
  tuneBar = mount(<TuneBar d={d} />, { surface: "window", open: true });
}
