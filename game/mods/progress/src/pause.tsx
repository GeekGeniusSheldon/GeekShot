// The game's pause menu's Progress page (after Collection): Link's area as the corner panel has it, every line
// pinned then every line feasible there (the stick and the D-pad scroll them), the story's next step, and a footer
// action that opens the Progress window over the menu (X). The controller's way in, with no chord to remember: Start,
// then the shoulders to the page. It reads the game's values only while it shows.

import * as longshot from "longshot";
import { Box, Icon, Scroll, Text, createPausePage, styles } from "longshot/ui";
import type { Mounted, PausePage, UiElement } from "longshot/ui";
import { paused } from "longshot/game";
import { t, tGame } from "longshot/i18n";
import { every } from "longshot/time";
import { areaKnown, brokenWhy, catalogueNow, follow, hereNow, load, markedIds, onChange, onMarks, placeName, seeLink,
  statesNow, textsNow } from "./shared.ts";
import { KIND_ICONS, cornerLines, nextStep } from "./view.ts";
import { PanelLine } from "./companions.tsx";

const s = styles({
  page: { flexDirection: "column", gap: 18, padding: { left: 64, right: 64, top: 36, bottom: 36 }, flexGrow: 1 },
  head: { flexDirection: "row", alignItems: "baseline", gap: 16 },
  area: { fontSize: 38, fontWeight: "bold", flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  count: { fontSize: 26, fontWeight: "bold", color: "$warn", flexShrink: 0 },
  lines: { flexDirection: "column", gap: 14, flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 } },
  none: { fontSize: 24, color: "$muted" },
  rule: { size: { height: 1 }, background: "$border" },
  story: { flexDirection: "row", alignItems: "center", gap: 12 },
  storyIcon: { fontSize: 24, color: "$muted" },
  storyText: { fontSize: 24, color: "$muted", flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
});

/** The page as it is now (a tree of its own each time: the body draws what it is given) */
function pageNow(): UiElement {
  const c = catalogueNow(), states = c ? statesNow() : null;
  // (inside Hyrule Field, Link's area is the nearest line's: none until the map's placements are read)
  if (!c || !states || !areaKnown(c))
    return <Box style={s.page}><Text style={s.none}>{brokenWhy() || t("Reading the save…")}</Text></Box>;
  const area = hereNow(c), tx = textsNow();
  const { feasible, lines } = cornerLines(c, states, area, markedIds(), c.lines.length, c.lines.length, 0);
  // (the story's step pinned: among the lines, not again below them)
  const next = nextStep(c, states), story = next >= 0 && !lines.includes(next);
  return (
    <Box style={s.page}>
      <Box style={s.head}>
        <Text style={s.area} maxLines={1}>{placeName(area)}</Text>
        <Text style={s.count}>{t("{n} feasible", { n: feasible })}</Text>
      </Box>
      <Scroll style={s.lines}>
        {lines.length ? lines.map((i) => <PanelLine key={i} c={c} states={states} line={i} area={area} big />)
          : <Text style={s.none}>{t("Nothing feasible here now.")}</Text>}
      </Scroll>
      {story ? <Box style={s.rule} /> : null}
      {story ? (
        <Box style={s.story}>
          <Icon name={KIND_ICONS.story} style={s.storyIcon} />
          <Text style={s.storyText} maxLines={2}>{tx.name(c.lines[next])}</Text>
        </Box>
      ) : null}
    </Box>
  );
}

/** The page has what it shows (the save's first read, and inside Hyrule Field the map's placements) */
function pageNowReady(): boolean {
  const c = catalogueNow();
  return !!c && areaKnown(c);
}

let page: PausePage | null = null;
let body: Mounted | null = null;
/** While the page shows and the save's first read has not come: asked again each second (real time, the game paused) */
let waiting: { off(): void } | null = null;

/** The page drawn again while it shows: a line's state or the pins changed, the catalogue or a read came */
function redraw(): void {
  if (page?.isActive())
    body?.update(pageNow());
}

/** The page registered, `open` its footer action's (the window over the menu); none on a game build without pause pages */
export function pausePage(open: () => void): void {
  if (!longshot.has("game.pauseMenu.addPage"))
    return;
  // (the tab's and the footer's captions in the game's language, which its font draws)
  page = createPausePage({ id: "progress", label: tGame("Progress") }, { after: "collection" });
  // (Link's place as the game pauses: a quarter second into its pause menu, player.state() has none, and inside Hyrule
  //  Field his area is the line nearest it)
  if (longshot.has("game.paused"))
    paused.on((p) => {
      if (p.game)
        seeLink();
    });
  body = page.mount(pageNow());
  const opens = longshot.has("game.pauseMenu.addFooterButton")
    ? page.addFooterButton({ button: "x", label: tGame("Open the Progress window") }) : null;
  opens?.pressed.on(open);
  page.onEnter.on(() => {
    follow("pause", true);
    if (!catalogueNow())
      void load().then(redraw, redraw);
    redraw();
    waiting?.off();
    waiting = every(1, () => {
      redraw();
      if ((catalogueNow() && statesNow() && pageNowReady()) || brokenWhy()) {
        waiting?.off();
        waiting = null;
      }
    });
  });
  page.onExit.on(() => {
    follow("pause", false);
    waiting?.off();
    waiting = null;
  });
}

onChange(redraw);
onMarks(redraw);
