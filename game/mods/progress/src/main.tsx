// The Progress window: what the save being played has done and what is left, as an atlas: the story and the areas on
// the left (Link's first), each with its bar and one mark (done, or "here"), the area chosen on the right, its lines kind
// by kind with each one's icon telling its state (the game's map icon in colour: feasible; grey: not yet; ticked: done),
// and the line chosen in full below with its mark on the spot; or, the map tab (the window's Tabs: L and R), the game's
// own map of the area whole with the same icons at their places, Link's arrow, and the line chosen in full below with
// the same mark. Its key (F2, or both
// stick presses on a controller; the player's own: the key on the Gameplay tab, the chord in the Mods tab) opens and
// closes it; Esc, B or its close box closes it. Show (feasible now, what is left, all) and the rewards shown are kept
// between openings. Its text is at the theme's sizes, on the game's own 1920x1080 px. The Select menu's Full layout
// (pause.tsx) is the same atlas, under that menu's header.
//
// The rules are view.ts's; the catalogue, its texts and the lines' states (longshot/progress's), shared with the corner
// panel and the marks in the world (companions.tsx), are shared.ts's. Nothing of the window runs while it is closed: it
// is mounted when it opens. Open, it follows the lines' changes (the game reads the save's values once a second) and
// works the lists out again only when one of them changed.

import { Box, Canvas, Icon, Image, List, Pressable, Text, Window, styles, useEffect, useMemo, useState }
  from "longshot/ui";
import type { Draw, UiNode } from "longshot/ui";
import { Divider, HintBar, Tabs } from "longshot/ui/kit";
import { t } from "longshot/i18n";
import { action } from "longshot/input";
import settings, { readChanged } from "longshot/settings";
import { flags, flagsChanged, state as gameState } from "longshot/game";
import { state as cameraState } from "longshot/camera";
import { global as store } from "longshot/storage";
import { every } from "longshot/time";
import { areaMapChoices, areaMapChoicesNow, areaPlaces, areaPlacesNow, brokenWhy, catalogueNow, clearMarks, closeWindow, follow, hereNow,
  isMarked, linkSeenNow, load, markCount, markedSpot, onChange, onMarks, openWindow, placeName, poesCaughtNow, statesNow, textsNow,
  toggleMark, windowOpen }
  from "./shared.ts";
import type { AreaMap, Place } from "./shared.ts";
import { KIND_ICONS, SHOWS, STORY, WINDOW_LEAST, areaMaps, bestMap, cell, current, drawnWith, firstView, fitted, floorAt, floorOf,
  groups, headingOn, kindCount, kindOf, mapAreaOf, mapIconOf, mapPoints, nextStep, onFrame, placeIn, poeSpots, pointMarked, pointsIn, spotOf, WOODS, WOODS_AREA, woodsFit, woodsFlags, woodsHidden, woodsLabelBox, zones }
  from "./view.ts";
import type { Catalogue, MapPoint, Show, State, Zone } from "./view.ts";
import { hideCorner } from "./companions.tsx";
import { pausePage } from "./pause.tsx";

const ZONE_ROW = 52;
/** How often the open window looks at Link's age, seconds */
const AGE_EVERY = 0.5;
const ROW = 52;
const TEXT = "$text.body";
const SMALL = "$text.small";
/** A line's icon's square: the row's height less its border; the line chosen's, in its 64 px box */
const LINE_ICON = 44;
const DETAIL_ICON = 60;
/** A point's square on the map tab, and its icon's in it */
const POINT = 44;
const POINT_ICON = 36;
/** The other floors of a dungeon under the one shown: the whole dungeon's picture, this opaque */
const OTHER_FLOORS = 0.22;
/** What the bottles hold (as the catalogue reads them): a Big Poe bottled, or let go, changes one, and the map's spawns
 *  are worked out again */
const POE_BOTTLES = ["A", "B", "C", "D"].map((b) => `PlayerStatus.AssignableItem.BottleInfo.Bottle${b}.BottleItem`);
/** The room at a list's right for its scroll bar (the kit draws it 12 px wide at the box's end) */
const BAR = 14;
/** The room at the right of the area's name for the List and Map tabs and their keys' caps, in the longest language */
const TABS_ROOM = 440;
/** The gutter from the window's edges to its contents */
const EDGE = 26;

const s = styles({
  // (the page against the title bar and the window's edges, its header stuck under the title: no window padding; its
  //  system window resized, popped out, no smaller than its controls need)
  win: { padding: 0, minSize: WINDOW_LEAST },
  page: { flexDirection: "column", size: { width: "100%", height: "100%" }, background: "$card", fontSize: TEXT },
  // (wrapping where a language's words are longer than the least window has room for)
  head: { flexDirection: "row", flexWrap: "wrap", alignItems: "center", gap: 22, flexShrink: 0, padding: { left: EDGE, right: EDGE, top: 10, bottom: 10 } },
  // (4 px over its top: centred, the figures' ink sat higher than the buttons' middle, their line keeping room under
  //  them for descenders that digits have not)
  stat: { flexDirection: "row", alignItems: "center", gap: 8, padding: { top: 4 } },
  // (the glyph alone at the gutter, as wide as it is: on the dark card, a well round it would not show)
  statIcon: { size: { width: 22, height: 34 }, justifyContent: "center", alignItems: "center" },
  // (18 px in its 18 px box: the icon on whole pixels)
  statIconGlyph: { fontSize: 22 },
  statMapIcon: { size: { width: 32, height: 32 }, fontSize: 32 },
  statNum: { fontSize: "$text.body", fontWeight: "bold" },
  statOf: { fontSize: "$text.small", color: "$muted" },
  grow: { flexGrow: 1 },
  // (Show's choices as the menu's tabs: the chosen one on the tab's fill, the others in sand)
  seg: { flexDirection: "row", gap: 4 },
  // (every item and row keeps a 2 px border, clear when it is not chosen: choosing one moves nothing in it)
  // (each on the surface's fill, so it reads as a button; the chosen one on the lighter, raised fill, as the List and
  //  Map tabs. Nothing chosen has an edge: an edge is the focus's alone, as in the Insert menu)
  segItem: { flexShrink: 0, flexDirection: "row", alignItems: "center", gap: 6, padding: { left: 14, right: 14, top: 4, bottom: 4 },
    borderRadius: "$radius.tab", border: 2, borderColor: "#00000000", background: "$surface", hover: { background: "$tabHover" },
    focus: { borderColor: "$focus" } },
  // (what is chosen, as in the launcher: a quiet fill, with a gold line under a button, an area's name in gold; the gold
  //  edge is the focus's alone)
  onUnder: { position: "absolute", inset: { left: 8, right: 8, bottom: 0 }, size: { height: 3 }, borderRadius: 2, background: "$selected" },
  // (in the Select menu: the first row between the ends of its header's arch, the next ones between its curls)
  headTab: { padding: { left: 400, right: 400, top: 24 } },
  underCurls: { padding: { left: 220, right: 220 } },
  segOn: { background: "$active", hover: { background: "$active" } },
  // (an icon, not a "✓" in the text: the game's font has no such glyph)
  segCheck: { fontSize: 20, color: "$ink" },
  segText: { fontSize: "$text.small", color: "$sand" },
  segTextOn: { fontSize: "$text.small", color: "$ink", fontWeight: "bold" },
  rewards: { flexDirection: "row", flexWrap: "wrap", gap: 8, flexShrink: 0, padding: { left: EDGE, right: EDGE, top: 6, bottom: 6 } },
  big: { flexDirection: "row", alignItems: "center", gap: 14, flexShrink: 0, margin: { left: EDGE, right: EDGE, top: 2 } },
  track: { flexGrow: 1, size: { height: 12 }, borderRadius: 5, background: "$border" },
  trackThin: { size: { height: 5 }, borderRadius: 2, background: "$border" },
  // (the fills lie on each other from the left, with the track's corners: done over done and feasible, so the
  // feasible one goes on under the done one's rounded end and no gap shows between them)
  fill: { position: "absolute", inset: { left: 0, top: 0 } },
  fillDone: { background: "$good" },
  fillFeasible: { background: "$warn" },
  counts: { flexDirection: "row", flexShrink: 0 },
  bigText: { fontSize: "$text.small", color: "$muted" },
  body: { flexDirection: "row", flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 }, margin: { top: 10 } },
  // (one gutter, EDGE, from the window's edges to what is in it, header, bars, rows and help alike; the rows on each side of
  //  the divider as far from it, BAR (the left list's scroll bar) and the right column's padding)
  left: { flexDirection: "column", size: { width: 580 }, flexShrink: 0, padding: { left: EDGE, right: 4, top: 10, bottom: 10 },
    gap: 4 },
  story: { flexDirection: "column", gap: 2, padding: { left: 14, right: 14, top: 10, bottom: 10 }, background: "$surfaceSunken", border: 2, borderColor: "$border",
    borderRadius: "$radius", flexShrink: 0, margin: { bottom: 6, right: BAR } },
  eyebrow: { fontSize: "$text.small", color: "$accent", fontWeight: "bold", letterSpacing: 1.5 },
  storyLine: { flexDirection: "row", alignItems: "center", gap: 10 },
  // (a row ends BAR px before its list's right end, where the scroll bar the pointer shows is drawn, as the Insert menu's
  //  rows leave it: the List lays its rows at its whole width; the cards, the story box, the detail and the map end where
  //  the rows do, the scroll bar outside them)
  list: { flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 } },
  // (a striped list's card: the dark shade a box of its own, rounded, behind the list and under every row, ending where
  //  the rows do; the lighter rows square on it, so the stripes meet with no gap at their corners. The list scrolls
  //  inside, a little in from the card's top and bottom: a row scrolled past is cut inside its rounded corners)
  card: { flexDirection: "column", padding: { top: 4, bottom: 4 } },
  cardBack: { position: "absolute", inset: { left: 0, top: 0, bottom: 0, right: BAR }, background: "$surfaceSunken",
    borderRadius: "$radius" },
  // (the name at the top, its bar close under it: clear of the row's bottom edge)
  zone: { flexDirection: "column", justifyContent: "flexStart", gap: 1, size: { height: ZONE_ROW }, margin: { right: BAR },
    padding: { left: 8, right: 8, top: 3 },
    borderRadius: "$radius", border: 2, borderColor: "#00000000" },
  // (the area shown: a fill, still seen while the focus is on its lines)
  zoneOn: { background: "$active", borderRadius: "$radius" },
  // (a List's row under the pointer, and the one with the focus: as the Insert menu's rows)
  rowStates: { hover: { background: "$hover", borderRadius: "$radius" }, focus: { background: "$hover", borderColor: "$focus", borderRadius: "$radius" } },
  rowOnStates: { hover: { background: "$active", borderRadius: "$radius" }, focus: { background: "$active", borderColor: "$focus", borderRadius: "$radius" } },
  zoneTop: { flexDirection: "row", alignItems: "center", gap: 10 },
  zoneMark: { size: { width: 36 }, flexShrink: 0, flexDirection: "row", justifyContent: "center", alignItems: "center", fontSize: "$text.body", color: "$accent" },
  zoneName: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, fontSize: TEXT, fontWeight: "bold" },
  zoneCount: { fontSize: SMALL, color: "$muted" },
  zoneTrack: { margin: { left: 46 } },
  right: { flexDirection: "column", flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, padding: { left: 18, right: EDGE - BAR, top: 10, bottom: 12 }, gap: 6 },
  // (the list and the map: the window's Tabs, their titles at the right of the strip, ending where the rows do, the
  //  area's name and counts at its left; each panel the column's rest, as wide as the column. In as much at both sides:
  //  with its middle left of the lines', Left from them would go to the tabs)
  tabs: { flexDirection: "column", flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 },
    margin: { left: BAR, right: BAR } },
  panel: { flexDirection: "column", flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 }, gap: 6,
    margin: { left: -BAR, right: -BAR } },
  title: { position: "absolute", inset: { left: 18, top: 10, right: TABS_ROOM }, size: { height: 52 }, flexDirection: "row",
    alignItems: "center", gap: 14 },
  titleWords: { flexDirection: "row", alignItems: "center", gap: 14, flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  titleText: { fontSize: "$text.title", fontWeight: "bold", color: "$inkBright" },
  titleNote: { fontSize: "$text.small", color: "$muted" },
  // (a kind's heading: its name and count over a thin rule, the lines' width)
  group: { flexDirection: "column", justifyContent: "flexEnd", gap: 3, size: { height: ROW }, margin: { right: BAR },
    padding: { left: 10, right: 10, bottom: 5 } },
  groupTop: { flexDirection: "row", alignItems: "flexEnd" },
  // (as the menu's section titles: small, bold, in the accent colour)
  groupText: { fontSize: "$text.small", color: "$accent", fontWeight: "bold", letterSpacing: 1.5, flexGrow: 1 },
  line: { flexDirection: "row", alignItems: "center", gap: 10, size: { height: ROW }, margin: { right: BAR }, padding: { left: 8, right: 8 },
    borderRadius: "$radius", border: 2, borderColor: "#00000000" },
  // (rows striped, areas and lines alike: every other one a shade lighter than the list's own fill)
  lineAlt: { background: "$rowAlt", borderRadius: 0 },
  // (the line chosen, shown in full below: a fill; the focus's edge only with the focus, rowStates)
  lineOn: { background: "$active", borderRadius: "$radius" },
  // (the story's next step's state, its diamond or dot, centred in the same width)
  state: { size: { width: 32 }, flexShrink: 0, flexDirection: "row", justifyContent: "center", alignItems: "center" },
  stateGlyph: { fontSize: "$text.body", fontWeight: "bold" },
  // (a line's icon: its square, the game's map icon filling it, or a built-in one at 0.6 of it, centred; our check
  //  at its top right when it is done and the game's icon has no taken variant)
  icon: { flexShrink: 0, justifyContent: "center", alignItems: "center" },
  iconLater: { opacity: 0.7 },
  badge: { position: "absolute", inset: { right: -3, top: -3 }, size: { width: 16, height: 16 }, borderRadius: 8,
    background: "$ink", justifyContent: "center", alignItems: "center" },
  badgeGlyph: { fontSize: 12, color: "$accentInk" },
  lineName: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, fontSize: TEXT },
  chip: { flexShrink: 0, maxSize: { width: 560 }, padding: { left: 12, right: 12, top: 2, bottom: 2 }, borderRadius: "$radius.pill",
    background: "$surfaceRaised", fontSize: SMALL },
  // (the line chosen, under the list)
  detail: { flexDirection: "row", gap: 16, flexShrink: 0, margin: { top: 4, right: BAR }, padding: { left: 16, right: 16, top: 12, bottom: 12 }, background: "$surfaceSunken", border: 2, borderColor: "$border",
    borderRadius: "$radius" },
  detailIcon: { size: { width: 78, height: 78 }, flexShrink: 0, borderRadius: 10, background: "$surface", justifyContent: "center", alignItems: "center" },
  detailText: { flexDirection: "column", gap: 4, flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  detailName: { fontSize: "$text.body", fontWeight: "bold" },
  detailHow: { fontSize: "$text.small", color: "$muted" },
  helpText: { fontSize: "$text.small", color: "$muted" },
  // (the map tab: the floors' column, then the map's box, the picture drawn whole in it, the points over it)
  mapBox: { flexDirection: "row", gap: 10, flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 },
    margin: { right: BAR, bottom: 6 } },
  map: { flexGrow: 1, flexShrink: 1, minSize: { width: 0, height: 0 }, background: "$surfaceSunken", borderRadius: "$radius",
    overflow: "clip" },
  note: { padding: 16 },
  abs: { position: "absolute" },
  floors: { flexDirection: "column", gap: 6, flexShrink: 0, size: { width: 120 }, padding: 8, background: "$surfaceSunken",
    borderRadius: "$radius" },
  floorsHead: { flexDirection: "column", alignItems: "center", gap: 6, margin: { bottom: 4 } },
  floorsTitle: { fontSize: SMALL, color: "$muted" },
  floor: { flexDirection: "row", alignItems: "center", size: { height: 52 }, padding: { left: 12, right: 8 }, borderRadius: "$radius", border: 2,
    borderColor: "$border", hover: { background: "$tabHover" }, focus: { borderColor: "$focus" } },
  floorOn: { background: "$active", hover: { background: "$active" } },
  point: { position: "absolute", size: { width: POINT, height: POINT }, borderRadius: POINT / 2, justifyContent: "center",
    alignItems: "center", border: 2, borderColor: "#00000000", hover: { background: "$hover" }, focus: { borderColor: "$focus" } },
  pointOn: { background: "$active" },
  // (a line marked on the spot, on the map's point or the List's row: a dot of the marks' colour in its corner)
  lineIcon: { size: { width: LINE_ICON, height: LINE_ICON }, flexShrink: 0 },
  pin: { position: "absolute", inset: { right: 0, bottom: 0 }, size: { width: 10, height: 10 }, borderRadius: 5,
    background: "$accent", border: 2, borderColor: "$accentInk" },
  pill: { position: "absolute", maxSize: { width: 420 }, padding: { left: 10, right: 10, top: 2, bottom: 2 }, borderRadius: 6,
    background: "$accent" },
  pillText: { fontSize: "$text.small", fontWeight: "bold", color: "$accentInk" },
  markButton: { flexDirection: "row", alignItems: "center", gap: 10, flexShrink: 0, alignSelf: "center",
    padding: { left: 12, right: 14, top: 6, bottom: 6 }, borderRadius: "$radius", border: 2, borderColor: "$border",
    background: "$surfaceRaised", hover: { background: "$hover" }, focus: { background: "$hover", borderColor: "$focus" } },
  markText: { fontSize: "$text.small", fontWeight: "bold", color: "$ink" },
  muted: { color: "$muted" },
  // (nothing to show yet: a heading and a line, in the middle of the window)
  tabPage: { flexDirection: "column", flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { width: 0, height: 0 } },
  empty: { flexDirection: "column", alignItems: "center", justifyContent: "center", gap: 12, size: { width: "100%", height: "100%" },
    padding: { left: EDGE, right: EDGE } },
  emptyTitle: { fontSize: "$text.title", fontWeight: "bold", textAlign: "center" },
  emptyText: { fontSize: "$text.small", color: "$muted", textAlign: "center" },
  good: { color: "$good" },
  warn: { color: "$warn" },
  danger: { color: "$danger" },
  accent: { color: "$accent" },
});

/** The lines' states as the game read them last, Link's area and whether he is an adult: read again when a line's
 *  state changed, which the window follows while it is open (Link does not move meanwhile: the window has the input),
 *  or his age did */
function useGame(c: Catalogue, who: string): { states: State[] | null; here: string; adult: boolean } {
  const isAdult = (): boolean => gameState().age === "adult";
  const [now, setNow] = useState(() => ({ states: statesNow(), here: hereNow(c), adult: isAdult() }));
  useEffect(() => {
    // (the window popped out and the Select menu's tab can be up together: each its own follower)
    follow(who, true);
    const read = (): void => setNow({ states: statesNow(), here: hereNow(c), adult: isAdult() });
    const change = onChange(read);
    // (his age can change with no line's state, while a popped-out window shows the map (a time travel, the Debug tab's
    //  Switch age): looked at AGE_EVERY, game.state() alone)
    let adult = isAdult();
    const age = every(AGE_EVERY, () => {
      if (isAdult() !== adult) {
        adult = !adult;
        read();
      }
    });
    return () => {
      change.off();
      age.off();
      follow(who, false);
    };
  }, []);
  return now;
}

/** What the window keeps between openings (storage.global "view"): what is shown, the rewards switched off, and
 *  whether the right column shows the map rather than the list */
interface Kept { show: Show; off: string[]; map: boolean }
function loadKept(c: Catalogue): Kept {
  try {
    const v = store.get("view") as Partial<Kept> | null;
    const show = SHOWS.includes(v?.show as Show) ? (v?.show as Show) : "feasible";
    const off = Array.isArray(v?.off) ? v.off.filter((r) => c.rewards.includes(r)) : [];
    return { show, off, map: v?.map === true };
  } catch {
    return { show: "feasible", off: [], map: false };
  }
}

/** A total of the header: its icon (the check, or the game's map icon `mapIcon` in a 26 px square), done and all */
function Stat({ mapIcon, done, total, of }: { mapIcon?: string; done: number; total: number; of?: string }): UiNode {
  return (
    <Box style={s.stat}>
      <Box style={mapIcon ? [s.icon, s.statMapIcon] : s.statIcon}>
        {mapIcon ? <Icon mapIcon={mapIcon} style={s.statMapIcon} /> : <Icon name="check" style={[s.statIconGlyph, s.good]} />}
      </Box>
      <Text style={s.statNum}>{String(done)}</Text>
      <Text style={s.statOf}>{`/${total}${of ? " " + of : ""}`}</Text>
    </Box>
  );
}

/** A bar: done (green), feasible (mustard), the rest the track's */
function Bar({ done, feasible, total, thin }: { done: number; feasible: number; total: number; thin?: boolean }): UiNode {
  const fill = (n: number): object => ({ size: { width: `${total ? (100 * n) / total : 0}%`, height: "100%" },
    borderRadius: thin ? 2 : 5 });
  return (
    <Box style={thin ? [s.trackThin, s.zoneTrack] : s.track}>
      {feasible ? <Box style={[s.fill, s.fillFeasible, fill(done + feasible)]} /> : null}
      {done ? <Box style={[s.fill, s.fillDone, fill(done)]} /> : null}
    </Box>
  );
}

/** Done (green) / feasible (mustard) / all, as the bars show them */
// (in words under the whole game's bar, where there is room; a bare done/feasible/total on an area's row)
function Counts({ done, feasible, total, style, words }: { done: number; feasible: number; total: number; style: unknown;
  words?: boolean }): UiNode {
  return (
    <Box style={s.counts}>
      <Text style={[style as never, s.good]}>{words ? t("{n} done", { n: done }) : String(done)}</Text>
      <Text style={style as never}>{words ? " · " : "/"}</Text>
      <Text style={[style as never, s.warn]}>{words ? t("{n} feasible", { n: feasible }) : String(feasible)}</Text>
      <Text style={style as never}>{words ? " · " + t("{n} total", { n: total }) : `/${total}`}</Text>
    </Box>
  );
}

/** The Interface mod's Menu size (0 Small, 1 Medium, 2 Large; mod.toml's "reads"), read only: Medium while that mod
 *  does not run. The window fills the screen; at Large, for a TV across the room, everything in it is a fifth
 *  larger. */
const MENU_SIZE = "system/interface:menu_size";
// (the theme's sizes as they are, as in the Select menu's tab; at 1.2 for Large)
const DENSITY = 1, LARGE_DENSITY = 1.2;
const largeMenu = (): boolean => settings.get(MENU_SIZE as never) === 2;

function Progress({ onClose }: { onClose: () => void }): UiNode {
  const [c, setC] = useState(catalogueNow());
  const [large, setLarge] = useState(largeMenu);
  useEffect(() => {
    const sub = readChanged.on(({ mod, id }) => {
      if (`${mod}:${id}` === MENU_SIZE)
        setLarge(largeMenu());
    });
    return () => sub.off();
  }, []);
  // (the read over: a failure leaves c null, as it was, so the window draws again on this, the error with it)
  const [, setSettled] = useState(false);
  useEffect(() => {
    void load().then((x) => {
      setC(x);
      setSettled(true);
    });
  }, []);
  return (
    // (no title of its own: the title bar is the mod's name alone, "Progress")
    // (the whole screen; its width and height are its system window's, popped out beside the game)
    <Window width={1520} height={880} popOut={!large} fullscreen density={large ? LARGE_DENSITY : DENSITY} style={s.win}
      closeOn="progress_open" onClose={onClose}>
      <Box style={s.page}>
        {c ? <Atlas c={c} />
          : <Box style={s.empty}>
            <Text style={[s.emptyText, brokenWhy() ? s.danger : null]}>{brokenWhy() ? t("The catalogue cannot be read: {why}", { why: brokenWhy() }) : "…"}</Text>
          </Box>}
      </Box>
    </Window>
  );
}

/** A striped list's card (s.card): its list inside, the dark shade behind it ending where its rows do, the scroll bar
 *  outside */
function Card({ children }: { children: UiNode }): UiNode {
  return (
    <Box style={[s.list, s.card]}>
      <Box inert style={s.cardBack} />
      {children}
    </Box>
  );
}

/** A row of an area's list: a kind's heading, or a line */
type Row = { group: string; done: number; total: number } | { line: number; alt: boolean };
const rowKey = (r: Row): string => ("line" in r ? `l${r.line}` : `g${r.group}`);

/** What A does on the line with the focus, for the Select menu's footer while the page shows it: its English word, a
 *  string's key, and the press */
let onAct: ((act: { label: string; press: () => void } | null) => void) | null = null;
function Act({ label, press }: { label: string; press: () => void }): UiNode {
  useEffect(() => onAct?.({ label, press }));
  useEffect(() => () => onAct?.(null), []);
  return null;
}

/** Turns the page in the Select menu between its list and its map, while it shows (its footer's Y) */
let flip: (() => void) | null = null;

/** The window's contents; `tab`: as the Select menu's page, under the menu's arched header, over its footer */
function Atlas({ c, tab = false }: { c: Catalogue; tab?: boolean }): UiNode {
  const { states, here: link, adult } = useGame(c, tab ? "tab" : "window");
  const [kept, setKept] = useState(() => loadKept(c));
  const keep = (k: Kept): void => {
    setKept(k);
    try {
      store.set("view", { show: k.show, off: k.off, map: k.map });
    } catch {
      // (not kept: the window still shows it)
    }
  };
  const [zone, setZone] = useState<string | null>(null);
  // (the lines marked on the spot: the header's count, and the marks drawn again once they are all taken away)
  const [marks, setMarks] = useState(markCount());
  useEffect(() => onMarks(() => setMarks(markCount())), []);
  // (the line chosen: its row's key, kept while a filter or a read moves the list; its place when the key is gone)
  const [at, setAt] = useState({ i: 0, key: "" });
  const off = useMemo(() => new Set(kept.off), [kept]);
  // (the story, then Link's area, then the others in the story's order)
  const list = useMemo(() => {
    if (!states)
      return [];
    const z = zones(c, states);
    const i = z.findIndex((x) => x.key === link && x.key !== STORY);
    return i > 1 ? [z[0], z[i], ...z.slice(1, i), ...z.slice(i + 1)] : z;
  }, [states, link]);
  const chosen = zone ?? (list.some((z) => z.key === link) ? link : list[0]?.key ?? STORY);
  // (the area's map read ahead, while its list shows: the Map tab then opens on it at once; a read refused is asked
  //  again when the tab opens)
  useEffect(() => {
    if (states)
      Promise.all([areaMapChoices(chosen), areaPlaces(c, chosen)]).catch(() => undefined);
  }, [chosen, adult, !!states]);
  // (the area's places, for the List's marks on the spot: the same read as the map tab's, kept a run)
  const [placed, setPlaced] = useState<{ key: string; places: ReadonlyMap<string, readonly Place[]> } | null>(null);
  useEffect(() => {
    let live = true;
    areaPlaces(c, chosen).then((places) => live && setPlaced({ key: chosen, places }), () => undefined);
    return () => {
      live = false;
    };
  }, [chosen]);
  const grouped = useMemo(() => states ? groups(c, states, chosen, kept.show, off) : [], [states, chosen, kept, off]);
  // (every other line shaded down the whole list, the kinds' headings left out of the count)
  const rows = useMemo(() => {
    let n = 0;
    return grouped.flatMap((g) => [{ group: g.kind, done: g.done, total: g.total },
      ...g.lines.map((line) => ({ line, alt: n++ % 2 === 1 }))]);
  }, [grouped]);
  // (the window just opened, the tab switched, or A on an area: the lines or points take the focus, until one has it or
  //  another area is chosen)
  const [arrive, setArrive] = useState(true);
  const arrived = (): void => setArrive(false);
  // (the focus is on the lines; and the area whose map has no point to focus)
  const [inLines, setInLines] = useState(false);
  const [bare, setBare] = useState("");
  const setMap = (map: boolean): void => {
    keep({ ...kept, map });
    setArrive(true);
  };
  useEffect(() => {
    if (!tab)
      return undefined;
    const mine = (): void => setMap(!kept.map);
    flip = mine;
    return () => {
      if (flip === mine)
        flip = null;
    };
  }, [tab, kept]);
  if (!states)
    return (
      <Box style={s.empty}>
        <Text style={s.emptyTitle}>{t("No save loaded")}</Text>
        <Text style={s.emptyText}>{t("Load a save to see what you have done and what is left to find.")}</Text>
      </Box>
    );
  // (the row chosen, the same for the List and the line shown in full: a line, the one chosen or the first from its
  //  place; never a kind's heading, which the List passes over)
  const atRow = rows.findIndex((r) => rowKey(r) === at.key);
  const want = atRow >= 0 ? atRow : Math.max(0, Math.min(at.i, rows.length - 1));
  const lineFrom = (from: number): number => rows.findIndex((r, i) => i >= from && "line" in r);
  const sel = lineFrom(want) < 0 ? want : lineFrom(want);
  const pickRow = lineFrom(sel);
  const area = list.find((x) => x.key === chosen);
  // (nothing on the right to focus, every line done or filtered out: the areas take the focus the lines would have, or had)
  const none = !rows.length || kept.map && bare === chosen;
  const markIn = (line: number) => markOf(c, states, chosen, placed?.key === chosen ? placed.places : null, line);
  const pickedLine = pickRow < 0 ? -1 : (rows[pickRow] as { line: number }).line;
  // (what A does on the row chosen, in the hint bar, in its card's button's word: on a line with nothing to
  //  mark, nothing, and no hint)
  const pickMark = pickedLine < 0 || sel !== pickRow ? null : markIn(pickedLine);
  return (
    <>
      <Head c={c} states={states} list={list} kept={kept} off={off} keep={keep} tab={tab} />
      <Box style={s.body}>
        <Zones c={c} states={states} list={list} chosen={chosen} link={link} onChoose={(key) => {
          setZone(key);
          setAt({ i: 0, key: "" });
          arrived();
        }} autoFocus={none && (arrive || inLines)} onFocus={() => {
          arrived();
          setInLines(false);
        }} onEnter={() => none || setArrive(true)} />
        <Divider vertical />
        <Box style={s.right}>
          {/* (the list or the map: the window's Tabs, which the controller's shoulders, L and R, switch: of its buttons
              a focused window gets the D-pad, A, B and those alone; and the keyboard's Q and R, their caps beside them) */}
          <Tabs titles={[t("List"), t("Map")]} selected={kept.map ? 1 : 0} style={s.tabs} titlesAt="end" prompts={!tab}
            onChange={(i) => setMap(i === 1)}>
            <Box style={s.panel}>
              {kept.map ? null : <>
                <Lines c={c} states={states} rows={rows} sel={sel} pickRow={pickRow} arrive={arrive} arrived={() => {
                  arrived();
                  setInLines(true);
                }} left={() => setInLines(false)}
                  onMark={(line) => markIn(line)?.press()}
                  onPick={(i, r) => setAt({ i, key: rowKey(r) })} />
                {pickedLine < 0 ? null : <Detail c={c} states={states} line={pickedLine} mark={markIn(pickedLine)} />}
              </>}
            </Box>
            <Box style={s.panel}>
              {kept.map ? <MapTab c={c} states={states} chosen={chosen} adult={adult} rows={rows} pickRow={pickRow} arrive={arrive}
                arrived={arrived} onBare={(is) => setBare(is ? chosen : "")} onPick={(line) => setAt({ i: rows.findIndex((r) => "line" in r && r.line === line),
                  key: `l${line}` })} /> : null}
            </Box>
          </Tabs>
          {/* (on the tabs' strip, at its left) */}
          <Box style={s.title}>
            <Box style={s.titleWords} inert>
            <Text style={s.titleText} maxLines={1}>{placeName(chosen)}</Text>
            {area ? <Text style={[s.titleNote, s.grow, { flexShrink: 1, minSize: { width: 0 } }]} maxLines={1}>{t("{done} done · {feasible} feasible · {later} not yet",
              { done: area.done, feasible: area.feasible, later: area.total - area.done - area.feasible })}</Text> : null}
            </Box>
            {/* (the lines marked on the spot, every area's: taken away at once) */}
            {marks ? (
              <Pressable style={s.segItem} onPress={() => {
                clearMarks();
                // (the button goes with them: the focus to the lines, else the areas)
                setArrive(true);
              }} label={t("Remove the marks ({n})", { n: marks })}>
                <Text style={s.segText} maxLines={1}>{t("Remove the marks ({n})", { n: marks })}</Text>
              </Pressable>
            ) : null}
          </Box>
        </Box>
      </Box>
      {/* (the kit's HintBar: the Insert menu's controller bar's look) */}
      {tab && inLines && !kept.map && pickMark
        ? <Act label={pickMark.on ? "Remove the mark" : pickMark.spot ? "Mark" : "Pin"} press={pickMark.press} /> : null}
      {/* (in the Select menu, its own footer alone: a second row of hints beside it reads as two) */}
      {tab ? null
        : <HintBar inset={EDGE} hints={[
        ...(kept.map ? [{ action: "updown" as const, also: "leftright" as const, label: t("Points") }]
          : [{ action: "updown" as const, label: t("Line") }, { action: "leftright" as const, label: t("Areas and lines") },
            ...(pickMark ? [{ action: "confirm" as const,
              label: pickMark.on ? t("Remove the mark") : pickMark.spot ? t("Mark") : t("Pin") }] : [])]),
        { action: "back", label: t("Close") },
      ]} />}
    </>
  );
}

/** The header: the totals, Show and the rewards shown (kept between openings), and the whole game's bar */
function Head({ c, states, list, kept, off, keep, tab }: { c: Catalogue; states: State[]; list: Zone[]; kept: Kept;
  off: ReadonlySet<string>; keep: (k: Kept) => void; tab: boolean }): UiNode {
  const [rewardsOpen, setRewardsOpen] = useState(false);
  const tx = textsNow();
  const all = list.reduce((k, z) => ({ done: k.done + z.done, feasible: k.feasible + z.feasible, total: k.total + z.total }),
    { done: 0, feasible: 0, total: 0 });
  const [gs, hearts] = useMemo(() => [kindCount(c, states, "skulltula"), kindCount(c, states, "heart")], [states]);
  const showNames: Record<Show, string> = { feasible: t("Feasible"), left: t("Left"), all: t("All") };
  return (
    <>
      <Box style={tab ? [s.head, s.headTab] : s.head}>
        <Stat done={all.done} total={all.total} />
        <Stat mapIcon="MapIconCollectHeartPiece_00" done={hearts.done} total={hearts.total} of={t("hearts")} />
        <Stat mapIcon="MapIconCollectSkullSign_00" done={gs.done} total={gs.total} of={t("Skulltulas")} />
        <Box style={s.grow} />
        <Box style={s.seg}>
          {SHOWS.map((sh) => (
            <Pressable key={sh} style={[s.segItem, kept.show === sh ? s.segOn : null]} onPress={() => keep({ ...kept, show: sh })}
              label={showNames[sh]} selected={kept.show === sh}>
              <Text style={kept.show === sh ? s.segTextOn : s.segText}>{showNames[sh]}</Text>
              {kept.show === sh ? <Box inert style={s.onUnder} /> : null}
            </Pressable>
          ))}
        </Box>
        <Pressable style={[s.segItem, rewardsOpen ? s.segOn : null]} onPress={() => setRewardsOpen(!rewardsOpen)} label={t("Rewards filter")}>
          <Text style={off.size ? s.segTextOn : s.segText} maxLines={1}>{off.size ? t("Rewards filter {n}/{total}", { n: c.rewards.length - off.size, total: c.rewards.length })
            : t("Rewards filter")}</Text>
        </Pressable>
      </Box>
      {rewardsOpen ? (
        <Box style={tab ? [s.rewards, s.underCurls] : s.rewards}>
          {c.rewards.map((r) => (
            <Pressable key={r} style={[s.segItem, off.has(r) ? null : s.segOn]} label={tx.reward(r)}
              onPress={() => keep({ ...kept, off: off.has(r) ? kept.off.filter((x) => x !== r) : [...kept.off, r] })}>
              {off.has(r) ? null : <Icon name="check" style={s.segCheck} />}
              <Text style={off.has(r) ? s.segText : s.segTextOn}>{tx.reward(r)}</Text>
            </Pressable>
          ))}
        </Box>
      ) : null}
      <Box style={tab ? [s.big, s.underCurls] : s.big}>
        <Bar done={all.done} feasible={all.feasible} total={all.total} />
        <Counts done={all.done} feasible={all.feasible} total={all.total} style={s.bigText} words />
      </Box>
    </>
  );
}

/** The left column: the story's next step, then the areas, each with its counts and bar (Link's marked) */
function Zones({ c, states, list, chosen, link, onChoose, onEnter, autoFocus, onFocus }: { c: Catalogue; states: State[]; list: Zone[];
  chosen: string; link: string; onChoose: (key: string) => void; onEnter: () => void; autoFocus: boolean;
  onFocus: () => void }): UiNode {
  const tx = textsNow();
  const [next, chapter] = useMemo(() => [nextStep(c, states), current(c, states)], [states]);
  return (
    <Box style={s.left}>
      <Box style={s.story}>
        <Text style={s.eyebrow} maxLines={1}>{t("Story · chapter: {chapter}", { chapter: tx.chapter(chapter) })}</Text>
        <Box style={s.storyLine}>
          {next < 0 ? null : <Box style={s.state}><Text style={[s.stateGlyph, states[next] === "available" ? s.warn : s.muted]}>
            {states[next] === "available" ? "◆" : "·"}</Text></Box>}
          <Text maxLines={1}>{next < 0 ? t("All done") : tx.name(c.lines[next])}</Text>
        </Box>
      </Box>
      <Card>
      <List items={list} itemSize={ZONE_ROW} style={s.list} focusKey="zones" autoFocus={autoFocus} onFocus={onFocus}
        selected={Math.max(0, list.findIndex((x) => x.key === chosen))}
        keyOf={(x) => x.key}
        onChange={(_i, x) => onChoose(x.key)}
        // (A on the area chosen: into its lines, as Right)
        clickSelectsFirst onPress={onEnter}
        render={(x, i) => (
          <Box style={[s.zone, i % 2 ? s.lineAlt : null, x.key === chosen ? s.zoneOn : null, x.key === chosen ? s.rowOnStates : s.rowStates]}>
            <Box style={s.zoneTop}>
              {x.key === link ? <Box style={s.zoneMark}><Icon name="person" style={s.accent} /></Box>
                : x.done === x.total ? <Box style={s.zoneMark}><Icon name="check" style={s.good} /></Box>
                  : <Box style={s.zoneMark} />}
              <Text style={x.key === chosen ? [s.zoneName, s.accent] : s.zoneName} maxLines={1}>{placeName(x.key)}</Text>
              <Counts done={x.done} feasible={x.feasible} total={x.total} style={s.zoneCount} />
            </Box>
            <Bar done={x.done} feasible={x.feasible} total={x.total} thin />
          </Box>
        )} />
      </Card>
    </Box>
  );
}

/** The area chosen's lines kind by kind, each with its icon (its state), name and value cell */
function Lines({ c, states, rows, sel, pickRow, arrive, arrived, left, onPick, onMark }: { c: Catalogue; states: State[];
  rows: Row[]; sel: number; pickRow: number; arrive: boolean; arrived: () => void; left: () => void; onPick: (i: number, r: Row) => void;
  onMark: (line: number) => void }): UiNode {
  const tx = textsNow();
  const headings = useMemo(() => rows.flatMap((r, i) => ("line" in r ? [] : [i])), [rows]);
  return (
    <>
      {rows.length ? (
        <Card>
        <List items={rows} itemSize={ROW} style={s.list} focusKey="lines" selected={sel} autoFocus={arrive} onFocus={arrived} onBlur={left}
          keyOf={rowKey} headings={headings}
          onChange={onPick}
          // (A on the line chosen marks it, or pins it, as its card's button; a click on the line chosen marks it as A
          //  does. A click on another row only chooses it: the List presses only the row selected before the click)
          clickSelectsFirst
          onPress={(r) => {
            if ("line" in r)
              onMark(r.line);
          }}
          render={(r, i) => {
            if (!("line" in r))
              return (
                <Box style={s.group}>
                  <Box style={s.groupTop}>
                    <Text style={s.groupText}>{tx.kind(r.group)}</Text>
                    <Text style={s.zoneCount}>{`${r.done}/${r.total}`}</Text>
                  </Box>
                  <Divider />
                </Box>
              );
            const line = c.lines[r.line], st = states[r.line];
            const v = cell(c, tx, line, st, { done: t("Done"), later: t("Later in the story") });
            return (
              <Box style={[s.line, r.alt ? s.lineAlt : null, i === pickRow ? s.lineOn : null, i === pickRow ? s.rowOnStates : s.rowStates]}>
                <Box style={s.lineIcon}>
                  <LineIcon c={c} line={r.line} st={st} size={LINE_ICON} />
                  {isMarked(line.id) ? <Box style={s.pin} /> : null}
                </Box>
                <Text style={[s.lineName, st === "done" ? s.muted : null]} maxLines={1}>{tx.name(line)}</Text>
                {/* (no reward named: no chip, not an empty one) */}
                {v.text ? <Text style={[s.chip, v.tone === "done" ? s.good : v.tone === "missing" ? s.danger : s.muted]}
                  maxLines={1}>{v.text}</Text> : null}
              </Box>
            );
          }} />
        </Card>
      ) : <Box style={s.list}><Text style={s.muted}>{t("Nothing to show here with this choice.")}</Text></Box>}
    </>
  );
}

/** A line's icon in a square of `size`: the game's map screen's when it has one (mapIconOf), in colour when it is
 *  feasible, in grey and faded when not yet, its taken variant (the game's check mark in it) when done; else its kind's
 *  built-in icon, in the accent's colour or the muted one. Done with no taken variant of the game's: our check over
 *  its corner. Each icon is cut to its own drawn box, centred in the square (the box it shares with its taken variant,
 *  mapIconFrame, would sit it off the middle) */
function LineIcon({ c, line, st, size }: { c: Catalogue; line: number; st: State; size: number }): UiNode {
  const l = c.lines[line], m = mapIconOf(c, l), done = st === "done", later = st === "locked";
  return (
    <Box style={[s.icon, { size: { width: size, height: size } }]}>
      {m ? <Icon mapIcon={done && m.taken ? m.taken : m.icon}
        grey={later} style={[{ fontSize: size }, later ? s.iconLater : null]} />
        : <Icon name={KIND_ICONS[kindOf(c, l)] ?? "dot"} style={[{ fontSize: Math.round(size * 0.6) }, later ? s.muted : s.accent]} />}
      {done && !m?.taken ? <Box style={s.badge}><Icon name="check" style={s.badgeGlyph} /></Box> : null}
    </Box>
  );
}

/** What the map tab read of the area `key`: its maps (none: the game has none, or the read failed) and its lines'
 *  places, each map's */
interface MapRead { key: string; maps: AreaMap[]; places: ReadonlyMap<string, readonly Place[]>; failed?: boolean }

/** The map tab: the area's map drawn whole in its box (no zoom, no panning: the part of the picture the map is drawn on
 *  fills the box, its proportions kept); each line the list shows that has a place in the area at that place (the one
 *  of the map Link is in, else of his age's: placeIn), its icon telling its state as in the list; Link's arrow where he
 *  is, turned the way the camera looks; the line chosen ringed and named, in full below with its mark on the spot. A
 *  dungeon's map shows the whole dungeon, all its places and Link on it, or one floor over its outline, the floor's
 *  rooms with its own places (floorOf: a place whose floor is not known shows on the whole dungeon alone) and Link when
 *  he is on it (floorAt, by his height). The D-pad and stick move from point to point
 *  (the engine's focus, onFocus choosing it); the card's button (A on it, or a click) marks the line chosen */
function MapTab({ c, states, chosen, adult, rows, pickRow, arrive, arrived, onBare, onPick }: { c: Catalogue; states: State[];
  chosen: string; adult: boolean; rows: Row[]; pickRow: number; arrive: boolean; arrived: () => void;
  onBare: (is: boolean) => void; onPick: (line: number) => void }): UiNode {
  // (the maps are Link's age's (shared.ts's areaMapChoices): read, and shown, by the area and his age, which can
  //  change while a popped-out window shows the map)
  const g = gameState(), key = `${chosen}/${adult}`;
  // (a map read before shows at once)
  const known = (): MapRead | null => {
    const maps = areaMapChoicesNow(chosen), places = areaPlacesNow(chosen);
    return maps && places ? { key, maps, places } : null;
  };
  const [read, setRead] = useState<MapRead | null>(known);
  const [box, setBox] = useState<{ width: number; height: number } | null>(null);
  // (the Lost Woods' ways follow the save's items, and the Big Poes' spawns the Poes bottled: drawn again when one of
  //  those flags changes, though no line's state nor Link's age does, as in a window popped out beside the game)
  const [items, setItems] = useState(0);
  useEffect(() => {
    const watched = chosen === WOODS_AREA ? woodsFlags()
      : c.lines.some((l) => l.kind === "poe" && l.area === chosen) ? POE_BOTTLES : null;
    if (!watched)
      return;
    try {
      const sub = flagsChanged.on(() => setItems((n) => n + 1), { flags: watched });
      return () => sub.off();
    } catch {
      // (a build lacking one of the flags: the ways stay as drawn until the window reads again)
    }
  }, [chosen]);
  // (0: the whole dungeon; i: its floor i - 1)
  const [shownFloor, setShownFloor] = useState({ key: "", i: 0 });
  useEffect(() => {
    let live = true;
    const now = known();
    if (now) {
      setRead(now);
      return;
    }
    Promise.all([areaMapChoices(chosen), areaPlaces(c, chosen)]).then(
      ([maps, places]) => live && setRead({ key, maps, places }),
      () => live && setRead({ key, maps: [], places: new Map(), failed: true }));
    return () => {
      live = false;
    };
  }, [key]);
  // (the read shown on this render: the one of the area and age now, else the cache's, as the effect will set it)
  const here = read?.key === key ? read : known();
  const lines = useMemo(() => rows.flatMap((r) => ("line" in r ? [r.line] : [])), [rows]);
  // (the maps Link's age and his map give the places; the points worked out again when the map read or they change)
  const maps = areaMaps(mapAreaOf(chosen), adult, g.map ?? null);
  // (the Big Poes: the spawns not caught yet for the next one, every spawn when the save's arrays are not read: poeSpots)
  const caught = poesCaughtNow(), caughtKey = caught ? [...caught].sort((a, b) => a - b).join(",") : "-";
  const spawnCaught = caught && here ? (line: number): boolean => {
    const fence = placeIn(c.lines[line], here.places, maps)?.fence;
    return fence !== undefined && caught.has(fence);
  } : null;
  const pointsOn = (f: AreaMap["frame"], of: readonly number[], caught = spawnCaught): MapPoint[] => (here
    ? mapPoints(c, of, (l) => placeIn(l, here.places, maps)?.at, f, poeSpots(c, states, of, caught)) : []);
  // (of the area's maps, the one that draws most of the area's points, every line's (bestMap): the same picture
  //  whatever the list shows, the rewards filter or the Big Poes caught leave out)
  const all = useMemo(() => c.lines.flatMap((l, i) => (l.area === chosen ? [i] : [])), [chosen]);
  const frame = useMemo(() => (here?.maps.length
    ? here.maps[bestMap(here.maps.map((m) => m.frame), (f) => pointsOn(f, all, null))].frame : null),
    [here?.maps, here?.places, all, maps.join("|")]);
  const points = useMemo(() => (frame ? pointsOn(frame, lines) : []),
    [frame, here?.places, lines, states, maps.join("|"), caughtKey]);
  const pickedLine = (rows[pickRow] as { line?: number } | undefined)?.line;
  // (the spawn clicked, of a line shown at several: poeSpots)
  const [spot, setSpot] = useState<number | undefined>(undefined);
  const floors = frame?.floors ?? [];
  const me = linkSeenNow();
  const floor = shownFloor.key === chosen ? shownFloor.i : firstView(frame?.picture ?? null, floors,
    me && (g.map ?? "").split("_")[0] === mapAreaOf(chosen) ? floorAt(floors, me[1]) : -1);
  const setFloor = (i: number): void => setShownFloor({ key: chosen, i });
  // (a floor shown: its own points)
  const shown = floor && here ? points.filter((p) => {
    const l = c.lines[p.spot ?? p.line];
    return floorOf(floors, l.placements, placeIn(l, here.places, maps)?.room) === floor - 1;
  }) : points;
  // (of the points shown: the line chosen can be on another floor)
  const picked = shown.find((p) => p.line === pickedLine && p.spot === spot) ?? shown.find((p) => p.line === pickedLine)
    ?? shown[0];
  // (read, and nothing on it to focus)
  const isBare = !!here && !shown.length;
  useEffect(() => onBare(isBare), [isBare, chosen]);
  const mark = picked ? markOf(c, states, chosen, here?.places ?? null, picked.line, picked.spot) : null;
  if (!here || !frame)
    return (
      <Box style={s.mapBox}>
        <Box style={[s.map, s.note]}>
          <Text style={s.muted}>{!here ? "…" : here.failed ? t("The map cannot be read now.")
            : t("The game's map screen has no map for this list.")}</Text>
        </Box>
      </Box>
    );
  return (
    <>
      <Box style={s.mapBox}>
        {floors.length ? <Floors names={[t("All"), ...floors.map((f) => f.name)]} at={floor} onFloor={setFloor} />
          : null}
        <Box style={s.map} onLayout={(z) => setBox({ width: z.width, height: z.height })}>
          {box ? <MapPicture c={c} states={states} chosen={chosen} frame={frame} floor={floor - 1}
            box={box} points={shown} picked={picked} arrive={arrive} arrived={arrived} onPick={(line, at) => {
              setSpot(at);
              onPick(line);
            }}
            marked={shown.filter((p) => pointMarked(c, p, (id) => (isMarked(id) ? markedSpot(id) : null)))
              .map(pointKey)} items={items} /> : null}
          {!floor && floors.length > 0 && !frame.picture
            ? <Text style={[s.muted, s.note]}>{t("The game has no picture of the whole dungeon: its floors have.")}</Text>
            : null}
        </Box>
      </Box>
      {picked ? <Detail c={c} states={states} line={picked.line} mark={mark} />
        : <Text style={[s.muted, s.note]}>{t("No line shown here has a place on this map.")}</Text>}
    </>
  );
}

/** A dungeon's views, the one shown lit: the whole dungeon (`names[0]`), then its floors top to bottom; a click or A
 *  shows another */
function Floors({ names, at, onFloor }: { names: readonly string[]; at: number; onFloor: (i: number) => void }):
  UiNode {
  return (
    <Box style={s.floors}>
      <Box style={s.floorsHead}>
        <Text style={s.floorsTitle} maxLines={1}>{t("Floors")}</Text>
      </Box>
      {names.map((name, i) => (
        <Pressable key={name} focusKey={i ? `floor:${name}` : "floor:all"} label={name} selected={i === at}
          onPress={() => onFloor(i)} style={[s.floor, i === at ? s.floorOn : null]}>
          <Text style={i === at ? s.segTextOn : s.segText}>{name}</Text>
          {i === at ? <Box inert style={s.onUnder} /> : null}
        </Pressable>
      ))}
    </Box>
  );
}

/** The map's picture in the box laid out `box`, its drawn part filling it, the points over it at their places, the one
 *  chosen named, and Link; for a dungeon's `floor` (-1: the whole dungeon), the whole dungeon faint, then the floor's
 *  ground and rooms, Link when he is on it (`points` are the floor's) */
function MapPicture({ c, states, chosen, frame, floor, box, points, picked, arrive, arrived, onPick, marked }: {
  c: Catalogue; states: State[]; chosen: string; frame: AreaMap["frame"]; floor: number;
  box: { width: number; height: number }; points: MapPoint[]; picked: MapPoint | undefined; arrive: boolean;
  arrived: () => void; onPick: (line: number, spot?: number) => void; marked: readonly string[];
  // (the Lost Woods' item flags' changes, counted: a picture whose other props are the same draws its ways again)
  items: number }): UiNode {
  const tx = textsNow();
  const woods = chosen === WOODS_AREA && floor < 0;
  const r = woods ? woodsFit(frame, box.width, box.height)
    : fitted(box.width, box.height, Math.abs((frame.right - frame.left) / (frame.bottom - frame.top)),
      drawnWith(frame.drawn, points));
  const hidden = woods ? woodsHidden(hasItem) : undefined;
  if (woods) {
    // (the Deku Theater's lines are done on its stage, under the ground west of its hole, not at the hole)
    const [sx, sz] = WOODS.theater.stage, [u, v] = onFrame(frame, [sx, 0, sz]);
    points = points.map((p) => (WOODS.theater.lines.includes(c.lines[p.line].id) ? { ...p, x: u, y: v } : p));
    picked = points.find((p) => p.line === picked?.line && p.spot === picked?.spot) ?? picked;
  }
  const place = { left: r.x, top: r.y };
  const level = frame.floors[floor];
  const pictures = level ? [frame.picture, level.back, level.main] : [frame.picture];
  const at = pointsIn(points.map((p): [number, number] => [r.x + p.x * r.w, r.y + p.y * r.h]), box.width, box.height, POINT);
  const link = linkOn(frame, chosen, r, floor);
  return (
    <>
      {pictures.map((name, i) => name ? (
        <Image key={`${i}:${name}`} map={name} fit="fill" style={[s.abs, { inset: place, size: { width: r.w, height: r.h } },
          level && i === 0 ? { opacity: OTHER_FLOORS } : null]} />
      ) : null)}
      {woods ? (
        <Box inert style={[s.abs, { inset: { left: 0, top: 0 }, size: { width: box.width, height: box.height } }]}>
          <Canvas style={{ size: { width: box.width, height: box.height } }} onDraw={(d) => drawWoods(d, frame, r, hidden!)} />
        </Box>
      ) : null}
      {woods ? woodsLabels(frame, r, box, hidden!) : null}
      {points.map((p, i) => {
        const [x, y] = at[i], l = c.lines[p.line], on = p === picked;
        return (
          <Pressable key={`${l.id}:${p.spot ?? ""}`} focusKey={`point:${l.id}${p.spot === undefined ? "" : `:${p.spot}`}`}
            label={tx.name(l)} selected={on} autoFocus={arrive && on}
            onFocus={() => {
              arrived();
              onPick(p.line, p.spot);
            }} onPress={() => onPick(p.line, p.spot)}
            style={[s.point, { inset: { left: x - POINT / 2, top: y - POINT / 2 } }, on ? s.pointOn : null]}>
            <LineIcon c={c} line={p.line} st={states[p.line]} size={POINT_ICON} />
            {marked.includes(pointKey(p)) ? <Box style={s.pin} /> : null}
          </Pressable>
        );
      })}
      {/* (inert: drawn over the points, its box takes no click from the one under it) */}
      {link ? (
        <Box inert style={[s.abs, { inset: { left: link.x - LINK.x, top: link.y - LINK.y },
          size: { width: LINK.w, height: LINK.h } }]}>
          <Canvas style={{ size: { width: LINK.w, height: LINK.h } }} onDraw={(d) => drawLink(d, link.angle)} />
        </Box>
      ) : null}
      {picked && points.includes(picked) ? (() => {
        // (the name beside its point, on the side with the more room)
        const [x, y] = at[points.indexOf(picked)], right = x < box.width / 2, gap = POINT / 2 + 6;
        return (
          <Box style={[s.pill, { inset: right ? { left: x + gap, top: y - 14 } : { right: box.width - x + gap, top: y - 14 } }]}>
            <Text style={s.pillText} maxLines={1}>{tx.name(c.lines[picked.line])}</Text>
          </Box>
        );
      })() : null}
    </>
  );
}

/** WOODS drawn over the Lost Woods' picture laid at `r`: the picture darkened, the clearings, the ways off the way
 *  through in grey, the exits back to Kokiri Forest crossed in red, then the ways to
 *  Goron City and Zora's River (each unless `hidden`, WOODS.locked) and the way through */
function drawWoods(d: Draw, frame: AreaMap["frame"], r: { x: number; y: number; w: number; h: number },
  hidden: ReadonlySet<string>): void {
  const P = ([x, z]: readonly [number, number]): [number, number] => {
    const [u, v] = onFrame(frame, [x, 0, z]);
    return [r.x + u * r.w, r.y + v * r.h];
  };
  const line = (pts: readonly (readonly [number, number])[], color: string, w: number): void => {
    d.path({ points: pts.map(P), stroke: "#1b140b", lineWidth: w + 4 });
    d.path({ points: pts.map(P), stroke: color, lineWidth: w });
  };
  d.rect({ x: 0, y: 0, w: 4000, h: 4000, fill: "#1b140b80" });
  for (const at of WOODS.clearings) {
    const [px, py] = P(at), [qx] = P([at[0] + 7, at[1]]);
    d.circle({ x: px, y: py, r: qx - px, fill: "#2c4420", stroke: "#a8c98a", lineWidth: 2 });
  }
  for (const way of WOODS.side)
    line(way, "#cfc6b0", 3);
  for (const at of WOODS.back) {
    const [px, py] = P(at), k = 5;
    d.line({ x1: px - k, y1: py - k, x2: px + k, y2: py + k, color: "#e0483e", lineWidth: 3 });
    d.line({ x1: px - k, y1: py + k, x2: px + k, y2: py - k, color: "#e0483e", lineWidth: 3 });
  }
  if (!hidden.has("GoronCity"))
    line(WOODS.goron, "#f0a030", 5);
  if (!hidden.has("ZoraRiver"))
    line(WOODS.zora, "#4aa8f0", 5);
  line(WOODS.way, "#5ed36a", 5);
}

const WOODS_PILL = { padding: { left: 8, right: 8, top: 1, bottom: 2 }, borderRadius: 6, background: "$surfaceSunken", border: 1,
  borderColor: "$border" };

/** Whether the save played has an item: its IsGet flag set (false when the game can't tell) */
function hasItem(flag: string): boolean {
  try {
    return flags.has(flag) && flags.get(flag) !== 0;
  } catch {
    return false;
  }
}

/** WOODS' names beside their places but those `hidden`, and what a red cross is, over the picture laid at `r` in `box` */
function woodsLabels(frame: AreaMap["frame"], r: { x: number; y: number; w: number; h: number },
  box: { width: number; height: number }, hidden: ReadonlySet<string>): UiNode {
  return (
    <Box inert style={[s.abs, { inset: { left: 0, top: 0 }, size: { width: box.width, height: box.height } }]}>
      {WOODS.labels.filter((l) => !hidden.has(l[6] ?? "")).map(([x, z, name, color, side, gap, place]) => {
        const [u, v] = onFrame(frame, [x, 0, z]);
        const b = woodsLabelBox(side, r.x + u * r.w, r.y + v * r.h, gap, box);
        return (
          <Box key={`${x}:${z}`} style={{ position: "absolute", inset: { left: b.left, top: b.top }, size: { width: b.width },
            flexDirection: "column", alignItems: b.align }}>
            <Box style={[WOODS_PILL, { maxSize: { width: b.width } }]}><Text style={{ fontSize: 16, fontWeight: "bold", color }} maxLines={1}>{place ? placeName(place) : t(name)}</Text></Box>
          </Box>
        );
      })}
      <Box style={[WOODS_PILL, { position: "absolute", inset: { left: 10, top: 10 }, flexDirection: "row", alignItems: "center",
        gap: 6 }]}>
        <Text style={{ fontSize: 16, fontWeight: "bold", color: "$danger" }}>X</Text>
        <Text style={{ fontSize: 16, color: "$ink" }} maxLines={1}>{t("An exit that leads back to {place}", { place: placeName("KokiriForest") })}</Text>
      </Box>
    </Box>
  );
}

/** Where Link is on the picture drawn at `r`, and the angle he looks at (the camera's, radians; null: unknown); null
 *  when he is not in the area's maps, off its picture, or not on the dungeon's `floor` shown (-1: the whole dungeon) */
function linkOn(frame: AreaMap["frame"], chosen: string, r: { x: number; y: number; w: number; h: number },
  floor: number): { x: number; y: number; angle: number | null } | null {
  // (his last place seen: the game's pause menus stop his own)
  const me = linkSeenNow();
  if (!me || (gameState().map ?? "").split("_")[0] !== mapAreaOf(chosen)
    || (floor >= 0 && floorAt(frame.floors, me[1]) !== floor))
    return null;
  const [u, v] = onFrame(frame, me);
  if (u < 0 || u > 1 || v < 0 || v > 1)
    return null;
  let cam;
  try {
    cam = cameraState();
  } catch {
    // (a build without camera.state: Link without his heading)
  }
  const dx = cam ? cam.target.x - cam.position.x : 0, dz = cam ? cam.target.z - cam.position.z : 0;
  return { x: r.x + u * r.w, y: r.y + v * r.h, angle: Math.abs(dx) + Math.abs(dz) > 1e-3 ? headingOn(frame, r.w, r.h, dx, dz) : null };
}

/** Link's canvas: the arrow's middle in it, and its size */
const LINK = { x: 32, y: 16, w: 64, h: 48 };

/** Link on the map: a white arrow, outlined, pointing at `angle` (a dot when it is unknown), his name under it */
function drawLink(d: Draw, angle: number | null): void {
  if (angle === null)
    d.circle({ x: LINK.x, y: LINK.y, r: 7, fill: "#ffffff", stroke: "#1b140b", lineWidth: 2 });
  else {
    const at = (a: number, len: number): [number, number] =>
      [LINK.x + len * Math.cos(angle + a), LINK.y + len * Math.sin(angle + a)];
    d.path({ points: [at(0, 13), at(2.5, 12), at(Math.PI, 4), at(-2.5, 12)], closed: true, fill: "#ffffff",
      stroke: "#1b140b", lineWidth: 2 });
  }
  d.text(t("Link"), { x: LINK.x, y: LINK.y + 14, size: 15, weight: "bold", align: "center", color: "#9fd3ff", shadow: "#1b140b" });
}

/** A map point's key: its line, and its spawn for a Big Poe's (poeSpots) */
const pointKey = (p: MapPoint): string => `${p.line}:${p.spot ?? ""}`;

/** The mark on the spot of `line`, the same in the List and on the map: at its place among `places` (the area's, read by
 *  areaPlaces) in the maps of `chosen` for Link's age and the map he is in, the place its point shows (the window
 *  draws again once it is set or taken away: Atlas's onMarks). A line placed nowhere in them is pinned alone (`spot`
 *  false: the corner panel shows it first). None for a line done, or while the area's places are being read, unless it
 *  is marked (A then takes it away) */
function markOf(c: Catalogue, states: State[], chosen: string, places: ReadonlyMap<string, readonly Place[]> | null,
  line: number, spot?: number): { on: boolean; spot: boolean; press: () => void } | null {
  const l = c.lines[line], on = isMarked(l.id), g = gameState();
  // (a Big Poe's mark at the spawn picked on the map: poeSpots)
  const p = places ? placeIn(c.lines[spot ?? line], places, areaMaps(mapAreaOf(chosen), g.age === "adult", g.map ?? null))
    : undefined;
  if (!on && (states[line] === "done" || !places))
    return null;
  return {
    on,
    spot: p !== undefined,
    press: () => toggleMark(l.id, p ?? null, spotOf(c, line, spot)),
  };
}

/** The line chosen, in full, under the list: its icon, name, what it gives and needs, how to do it;
 *  its mark on the spot (A on its button, or a click) */
function Detail({ c, states, line, mark }: { c: Catalogue; states: State[]; line: number;
  mark?: { on: boolean; spot: boolean; press: () => void } | null }): UiNode {
  const l = c.lines[line], tx = textsNow();
  const [gives, needs, how] = tx.parts(l);
  return (
    <>
      <Box style={s.detail}>
        <Box style={s.detailIcon}><LineIcon c={c} line={line} st={states[line]} size={DETAIL_ICON} /></Box>
        <Box style={s.detailText}>
          <Text style={s.detailName} maxLines={1}>{tx.name(l)}</Text>
          {gives || needs ? <Text style={[s.helpText, s.accent]} maxLines={1}>{[gives, needs].filter((x) => x).join(" · ")}</Text> : null}
          {how ? <Text style={s.detailHow} maxLines={3}>{how}</Text> : null}
        </Box>
        {mark ? (
          <Pressable style={s.markButton} focusKey="mark" onPress={mark.press}>
            <Text style={s.markText} maxLines={1}>{mark.on ? t("Remove the mark") : mark.spot ? t("Mark on the spot") : t("Pin")}</Text>
          </Pressable>
        ) : null}
      </Box>
    </>
  );
}

/** The window opened; the corner panel goes first, at once (it would show through the window's card) */
function open(): void {
  hideCorner();
  openWindow(<Progress onClose={closeWindow} />);
}

// The window's key opens and closes it; the pause menu's Progress page opens it too (X)
action("progress_open").pressed.on(() => {
  if (windowOpen())
    closeWindow();
  else
    open();
});
pausePage(() => {
  if (!windowOpen())
    open();
}, { view: (c, visit) => <Box key={`${visit}`} style={s.tabPage}><Atlas c={c} tab /></Box>, flip: () => flip?.(), onAct: (fn) => {
  onAct = fn;
} });
