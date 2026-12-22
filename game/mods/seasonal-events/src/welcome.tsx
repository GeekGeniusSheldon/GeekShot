// An event's welcome: a plate at the top of the HUD for 10 seconds (mount's `for`), its text shaped by the kit (the
// emoji, the line breaks) and kept legible over snow by the plate. src/main.ts shows each event's once a run.
import { mount, styles, Text } from "longshot/ui";
import { t } from "longshot/i18n";

const s = styles({
  welcome: {
    background: "#000000b0", borderRadius: 12, padding: { left: 22, right: 22, top: 14, bottom: 14 },
    color: "$ink", fontSize: 28, textAlign: "center", lineHeight: 1.4,
  },
});

export function showWelcome(id: string, text: string): void {
  mount(<Text style={s.welcome}>{t(text)}</Text>, { surface: "hud", region: "top", anchor: "center", id: `seasonal-${id}`, for: 10 });
}
