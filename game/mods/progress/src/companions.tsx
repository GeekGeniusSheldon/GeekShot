// The Progress window's two companions while the player plays, each switched by its setting:
// - the corner panel (HUD, at the right, under the game's own, never takes the game's input): on entering an area, for
//   CORNER_SECONDS (longer when its pages turn on their own: each its own seconds), the lines pinned in the window (its
//   marks) then what is feasible there, CORNER_LINES at most, the rest in pages, and the story's next step; or always
//   shown, kept up to date. Its pages turn on their own at the progress_corner_scroll setting's pace (off by default), and
//   at its next page key; its show/hide key hides it until pressed again, or shows it for the area Link is in;
// - the marks in the world: over the chests, Pieces of Heart and Gold Skulltulas feasible now in the map Link is in,
//   the nearest MARKS_MAX to the camera within the progress_marks_distance setting of it, dimmed behind walls (not hidden: a Gold Skulltula
//   is in a wall, a tree or a pipe, so its own place is behind the scene's depth). Their places are the map's
//   placements (content.read), read once a map. Each is a chip: the game's map icon (else its kind's built-in one) and
//   its name, a stem down to its place; a line marked in the window has a gold one with what it needs, in the map it
//   is in, the labels on or off (the game's world layer draws the mark's ring under it).
// Both look at the game every COMPANION_EVERY seconds, and follow the lines' changes (longshot/progress's) while they
// show something: nothing is read otherwise.

import { Box, Icon, Text, World, mount, styles } from "longshot/ui";
import type { Mounted, UiNode } from "longshot/ui";
import { mapLoaded, mapLoading, state } from "longshot/game";
import { state as playerState } from "longshot/player";
import { state as cameraState } from "longshot/camera";
import settings from "longshot/settings";
import { action } from "longshot/input";
import { after, every, now } from "longshot/time";
import { lang, t } from "longshot/i18n";
import { areaKnown, catalogueNow, follow, hereNow, isMarked, load, markedIds, markedPlaces, onChange, onMarks, placeName,
  positionsNow, statesNow, textsNow, windowOpen } from "./shared.ts";
import type { Place } from "./shared.ts";
import { KIND_ICONS, cornerLines, kindOf, mapIconOf, marks, nextStep, withoutPlace } from "./view.ts";
import type { Catalogue, State } from "./view.ts";

const CORNER_SECONDS = 8;
/** The panel's lines at most, the pinned ones (PINNED_MAX at most) and a page of the area's feasible ones */
const CORNER_LINES = 5, PINNED_MAX = 3;
/** How long a page of the area's lines shows before the next, by the progress_corner_scroll setting: off, slow, fast */
const PAGE_SECONDS = [0, 8, 4];
const pageSeconds = (): number => PAGE_SECONDS[Number(settings.get("progress_corner_scroll"))] ?? 0;
const MARKS_MAX = 24;
const COMPANION_EVERY = 1;
/** The corner setting's choices: off, on entering an area, always */
const CORNER_OFF = 0, CORNER_ALWAYS = 2;

const s = styles({
  // (no exit: an exit is drawn for its time from the panel's last picture, under the Progress window opening over it)
  corner: { flexDirection: "column", gap: 8, padding: { left: 14, right: 14, top: 10, bottom: 12 }, size: { width: 340 },
    background: "#120f0bec", borderRadius: "$radius", enter: { opacity: 0, translate: { x: 24 }, duration: 0.25 } },
  head: { flexDirection: "row", alignItems: "baseline", gap: 8 },
  area: { fontSize: 20, fontWeight: "bold", flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  count: { fontSize: 15, fontWeight: "bold", color: "$warn", flexShrink: 0 },
  // (a line on two: its name, then in small what it needs (or, pinned in another area, that area))
  line: { flexDirection: "row", alignItems: "start", gap: 8 },
  // every line's text starts at the same x: the icon has a column of its own, the story's line too
  mark: { size: { width: 26, height: 24 }, flexShrink: 0, flexDirection: "row", justifyContent: "center", alignItems: "center" },
  markIcon: { fontSize: 16, color: "$warn" },
  storyIcon: { fontSize: 16, color: "$muted" },
  // (a line pinned in the window: the dot the window's rows and map points have, in the icon's corner)
  pinned: { position: "absolute", inset: { right: 0, bottom: 0 }, size: { width: 10, height: 10 }, borderRadius: 5,
    background: "#e9b949", border: 2, borderColor: "#1b140b" },
  texts: { flexDirection: "column", flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  name: { fontSize: 17 },
  need: { fontSize: 14, color: "$muted" },
  pages: { flexDirection: "row", gap: 5, alignItems: "center", margin: { left: 34 } },
  page: { size: { width: 6, height: 6 }, borderRadius: 3, background: "$border" },
  pageOn: { background: "$warn" },
  rule: { size: { height: 1 }, background: "$border" },
  next: { fontSize: 15, color: "$muted", flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  // (a label in the world: a chip, its icon then its name, a stem and a dot down to its place; marked, gold)
  pin: { flexDirection: "column", alignItems: "center" },
  chip: { flexDirection: "row", alignItems: "center", gap: 6, padding: { left: 5, right: 10, top: 4, bottom: 4 },
    borderRadius: 16, background: "#120f0bd8", border: 2, borderColor: "#f3ead760", maxSize: { width: 300 } },
  chipOn: { border: 3, borderColor: "$warn" },
  chipIcon: { size: { width: 26, height: 26 }, borderRadius: 13, background: "#ffffff18", flexShrink: 0,
    justifyContent: "center", alignItems: "center" },
  chipTexts: { flexDirection: "column", flexShrink: 1, minSize: { width: 0 } },
  chipName: { fontSize: 15, color: "#ffffff" },
  chipNeed: { fontSize: 12, color: "#d8cfb8" },
  stem: { size: { width: 2, height: 14 }, background: "#f3ead760" },
  tip: { size: { width: 8, height: 8 }, borderRadius: 4, background: "#f3ead7" },
  gold: { background: "$warn" },
});


// ---- the corner panel ----

/** A line of the corner panel (and of the pause menu's page, `big`): its icon, the game's map icon when it has one (a
 *  dot in its corner when pinned), then on two lines its short name (withoutPlace) and, in small, what it needs (pinned
 *  in another area: that area first); with nothing it needs, its name on up to two */
export function PanelLine({ c, states, line, area, big = false }: { c: Catalogue; states: State[]; line: number;
  area: string; big?: boolean }): UiNode {
  const tx = textsNow(), l = c.lines[line], icon = mapIconOf(c, l), need = tx.parts(l)[1];
  // (its icon says its kind and the area's name heads the panel, or is the first word under a line pinned elsewhere:
  //  neither is said again in its name)
  const name = withoutPlace(tx.name(l), [placeName(l.area), tx.place(l.area)]);
  const under = l.area === area ? need : [placeName(l.area), need].filter(Boolean).join(" · ");
  const k = big ? 1.5 : 1;
  return (
    <Box style={s.line}>
      <Box style={[s.mark, { size: { width: 26 * k, height: 24 * k } }]}>
        {icon ? <Icon mapIcon={icon.icon} grey={states[line] === "locked"} style={{ fontSize: 24 * k }} />
          : <Icon name={KIND_ICONS[kindOf(c, l)] ?? "dot"} style={[s.markIcon, { fontSize: 16 * k }]} />}
        {isMarked(l.id) ? <Box style={[s.pinned, { size: { width: 10 * k, height: 10 * k }, borderRadius: 5 * k }]} /> : null}
      </Box>
      <Box style={s.texts}>
        <Text style={[s.name, { fontSize: 17 * k }]} maxLines={under ? 1 : 2}>{name}</Text>
        {under ? <Text style={[s.need, { fontSize: 14 * k }]} maxLines={1}>{under}</Text> : null}
      </Box>
    </Box>
  );
}

type Layout = ReturnType<typeof cornerLines>;

function Corner({ c, states, area, page, lay }: { c: Catalogue; states: State[]; area: string; page: number;
  lay: Layout }): UiNode {
  const tx = textsNow(), { feasible, lines, pages } = lay;
  // (the story's step pinned: among the lines, not again below them)
  const next = nextStep(c, states), story = next >= 0 && !lines.includes(next);
  return (
    <Box style={s.corner}>
      <Box style={s.head}>
        <Text style={s.area} maxLines={1}>{placeName(area)}</Text>
        <Text style={s.count}>{t("{n} feasible", { n: feasible })}</Text>
      </Box>
      {lines.map((i) => <PanelLine key={i} c={c} states={states} line={i} area={area} />)}
      {pages > 1 ? (
        <Box style={s.pages}>
          {Array.from({ length: pages }, (_, k) => <Box key={k} style={[s.page, k === page % pages ? s.pageOn : null]} />)}
        </Box>
      ) : null}
      {story ? <Box style={s.rule} /> : null}
      {story ? (
        <Box style={s.line}>
          <Box style={s.mark}><Icon name={KIND_ICONS.story} style={s.storyIcon} /></Box>
          <Text style={s.next} maxLines={2}>{tx.name(c.lines[next])}</Text>
        </Box>
      ) : null}
    </Box>
  );
}

let corner: Mounted | null = null;

/** The panel goes at once; main.tsx's as the Progress window opens: HUD roots are drawn under the windows and the
 *  window's card is 90% opaque, so the panel would show through it. The ticks leave it off while the window is open
 *  (windowOpen), and show it again once it closes if it is always shown (on entering an area, the next area's) */
export function hideCorner(): void {
  corner?.unmount();
  corner = null;
  cornerEnd?.off();
  cornerEnd = null;
  cornerPeek = false;
}

/** On entering an area, the panel's end: CORNER_SECONDS, or each page its seconds when they turn on their own, from
 *  when it showed; CORNER_SECONDS from its key's last press. Set again when its pages change while it shows (a line
 *  feasible meanwhile: a page more, shown before it goes), at its key and when the pace of its pages changes */
let cornerEnd: { off(): void } | null = null;

function endCorner(pages: number): void {
  cornerEnd?.off();
  const left = cornerTurnedAt > cornerSince
    ? CORNER_SECONDS - (now() - cornerTurnedAt) / 1000
    : Math.max(CORNER_SECONDS, pages * pageSeconds()) - (now() - cornerSince) / 1000;
  cornerEnd = after(Math.max(0, left), () => {
    cornerEnd = null;
    hideCorner();
  });
}

/** `inPlace`: the panel shown is drawn again with `states`, its seconds left as they are (always shown, or on entering an
 *  area while it still shows that area). Gives how many pages it has */
function showCorner(c: Catalogue, states: State[], area: string, page: number, inPlace: boolean): number {
  const lay = cornerLines(c, states, area, markedIds(), CORNER_LINES, PINNED_MAX, page);
  const el = <Corner c={c} states={states} area={area} page={page} lay={lay} />;
  if (corner?.isMounted && inPlace) {
    corner.update(el);
    return lay.pages;
  }
  corner?.unmount();
  // (on entering an area, it goes at its end: endCorner)
  corner = mount(el, { surface: "hud", id: "corner", title: t("Progress: the area's corner"), region: "right",
    margin: 24 });
  return lay.pages;
}

/** Ticks in play since the last load or cutscene: the corner waits CORNER_AFTER of them, so it shows once the player
 *  plays, not under a load's or an entrance cutscene's hidden HUD (where its seconds would run out unseen) */
let inPlay = 0;
const CORNER_AFTER = 3;
/** What the panel shows: its area, the states, its page and the pins, whether it was always shown, its language */
let cornerArea = "";
let cornerStates: State[] | null = null;
let cornerPage = 0;
let cornerPages = 1;
let cornerPins = "";
/** When the panel shown was mounted (its pages turn from there) */
let cornerSince = 0;
/** Its pages turned by its key since it showed, and when last */
let cornerTurns = 0;
let cornerTurnedAt = 0;
/** Hidden by its show/hide key, until pressed again or the setting changes; shown by it, the setting off: once, as on
 *  entering an area, until it goes */
let cornerHidden = false;
let cornerPeek = false;
/** The area the panel shown by its key is of: it goes when Link leaves it (a load, or another area of the same map) */
let cornerPeekArea = "";
let cornerWasAlways = false;
let cornerLang = "";

function updateCorner(changed: boolean): void {
  const setting = Number(settings.get("progress_corner")), g = state();
  const mode = cornerHidden ? CORNER_OFF : setting === CORNER_OFF && cornerPeek ? 1 : setting;
  const always = mode === CORNER_ALWAYS;
  if (!changed)
    inPlay = g.mode === "play" ? inPlay + 1 : 0;
  // (the language changed in the menu: shown again, in it)
  if (lang() !== cornerLang) {
    cornerLang = lang();
    if (corner?.isMounted) {
      hideCorner();
      cornerArea = "";
    }
  }
  // (out of play: a film (a door's, a warp's, before its load), a load, the pause menu: shown again once Link plays,
  //  CORNER_AFTER ticks later)
  if (g.mode !== "play" || mode === CORNER_OFF || (!always && cornerWasAlways))
    hideCorner();
  // (the title: the next save's first area is an entry, the same area as the last save's included)
  if (g.mode === "title")
    cornerArea = "";
  cornerWasAlways = always;
  // (set to Always while it shows on entering an area: it stays)
  if (always && cornerEnd) {
    cornerEnd.off();
    cornerEnd = null;
  }
  if (g.mode !== "play" || mode === CORNER_OFF) {
    follow("corner", false);
    return;
  }
  // (the catalogue asked of the game at the first tick in play that needs it; shown from the tick after it came)
  const c = catalogueNow();
  if (!c) {
    void load();
    return;
  }
  // (inside Hyrule Field, Link's area is the nearest line's: none until the map's placements are read, where the save's
  //  place, written when it last saved, would name the area he came from)
  if (!areaKnown(c)) {
    follow("corner", false);
    return;
  }
  const area = hereNow(c);
  if (cornerPeek && cornerPeekArea && area !== cornerPeekArea) {
    hideCorner();
    follow("corner", false);
    return;
  }
  if (cornerPeek)
    cornerPeekArea = area;
  const shown = corner?.isMounted === true;
  // (the game's values needed on entering an area, while it shows, or always shown: on entering an area, once its
  //  seconds are over, nothing is read until the next area)
  const reads = inPlay >= CORNER_AFTER && !windowOpen() && (area !== cornerArea || shown || always);
  follow("corner", reads);
  const states = reads ? statesNow() : null;
  // (shown, it is drawn again only when a line's state, its page (one of several) or the pins changed, its seconds left
  //  as they are)
  const fresh = area !== cornerArea || !shown;
  if (fresh)
    cornerTurns = 0;
  const secs = pageSeconds(), pins = markedIds().join();
  const turning = secs ? Math.floor((now() - Math.max(cornerSince, cornerTurnedAt)) / (secs * 1000)) : 0;
  const page = fresh ? 0 : cornerTurns + turning;
  const turned = page % cornerPages !== cornerPage % cornerPages;
  if (states && (area !== cornerArea || (shown ? states !== cornerStates || turned || pins !== cornerPins : always))) {
    const pages = cornerPages;
    cornerPages = showCorner(c, states, area, page, always || area === cornerArea);
    if (fresh)
      cornerSince = now();
    // (on entering an area: three pins and eight lines to show are three pages, the third from the eighth second)
    if (!always && (fresh || cornerPages !== pages))
      endCorner(cornerPages);
    cornerArea = area;
    cornerStates = states;
    cornerPage = page;
    cornerPins = pins;
  }
}

// ---- the marks in the world ----

const pins = new Map<number, Mounted>();
/** The distance the pins mounted show within (metres): another one mounts them again */
let pinsReach = 0;

/** A label in the world: its icon says its kind and Link is in its area, so its name without either (withoutPlace);
 *  `on`, a line marked: gold, and what it needs */
function Pin({ c, line, on = false }: { c: Catalogue; line: number; on?: boolean }): UiNode {
  const l = c.lines[line], icon = mapIconOf(c, l), tx = textsNow(), need = on ? tx.parts(l)[1] : "";
  return (
    <Box style={s.pin}>
      <Box style={[s.chip, on ? s.chipOn : null]}>
        <Box style={s.chipIcon}>
          {icon ? <Icon mapIcon={icon.icon} style={{ fontSize: 22 }} />
            : <Icon name={KIND_ICONS[kindOf(c, l)] ?? "map-pin"} style={{ fontSize: 16, color: "$ink" }} />}
        </Box>
        <Box style={s.chipTexts}>
          <Text style={s.chipName} maxLines={1}>{withoutPlace(tx.name(l), [placeName(l.area), tx.place(l.area)])}</Text>
          {need ? <Text style={s.chipNeed} maxLines={1}>{need}</Text> : null}
        </Box>
      </Box>
      <Box style={[s.stem, on ? s.gold : null]} />
      <Box style={[s.tip, on ? s.gold : null]} />
    </Box>
  );
}

function showMarks(c: Catalogue, states: State[], reach: number): void {
  if (reach !== pinsReach) {
    clearPins();
    pinsReach = reach;
  }
  // (from the camera, as the labels are drawn within reach of it: the nearest MARKS_MAX of those, none past it)
  const eye = viewFrom();
  // (a line marked has its gold label instead (showMarked), left out before the nearest are taken: its place among
  //  them is the next one's; a mark with no gold label here (in another map) leaves its plain one)
  const want = marks(c, states, positionsNow(c), eye, MARKS_MAX, reach, (i) => golden.has(c.lines[i].id));
  const keep = new Set(want.map((m) => m.line));
  for (const [line, h] of pins)
    if (!keep.has(line)) {
      h.unmount();
      pins.delete(line);
    }
  for (const m of want)
    if (!pins.has(m.line))
      pins.set(m.line, mount(
        <World at={{ x: m.at[0], y: m.at[1], z: m.at[2] }} offset={{ x: 0, y: 1.2, z: 0 }} maxDistance={reach} occlude="fade">
          <Pin c={c} line={m.line} />
        </World>));
}

/** Where the labels are seen from: the camera's eye, or Link where the game build has no camera to read */
function viewFrom(): [number, number, number] | null {
  let p: { x: number; y: number; z: number } | null | undefined;
  try {
    p = cameraState()?.position;
  } catch {
    // (NotAvailableError on a build without camera.state: Link's place then)
  }
  p ??= playerState()?.position;
  return p ? [p.x, p.y, p.z] : null;
}

function clearPins(): void {
  for (const h of pins.values())
    h.unmount();
  pins.clear();
}

function clearMarks(): void {
  clearPins();
  for (const h of golden.values())
    h.unmount();
  golden.clear();
}

/** The gold labels of the lines marked in the window, by id: those in the map Link is in, the labels on or off; the
 *  nearest GOLDEN_MAX (a mod's roots in the world are counted: 64, MARKS_MAX of them the plain labels'), each shown up to
 *  GOLDEN_REACH metres away (the world layer's most), over the mark's ring (the world layer draws its line to 2 m). The
 *  ring and its line are the game's marker layer's, drawn within 150 m (MARKER_FAR): past it, the gold label alone */
const golden = new Map<string, Mounted>();
const GOLDEN_MAX = 40, GOLDEN_REACH = 1000, GOLDEN_OVER = 2.4;

function showMarked(): void {
  const g = state(), here = g.mode === "title" ? [] : markedPlaces().filter(([, p]) => p.map === g.map);
  // (the camera read only when the nearest are to be picked: GOLDEN_MAX or fewer are all kept)
  const eye = here.length > GOLDEN_MAX ? viewFrom() : null;
  const away = (p: Place): number => eye ? (p.at[0] - eye[0]) ** 2 + (p.at[1] - eye[1]) ** 2 + (p.at[2] - eye[2]) ** 2 : 0;
  const keep = new Map(here.sort((a, b) => away(a[1]) - away(b[1])).slice(0, GOLDEN_MAX));
  for (const [id, h] of golden)
    if (!keep.has(id)) {
      h.unmount();
      golden.delete(id);
    }
  const c = catalogueNow();
  // (the catalogue not read yet, or again in the menu's new language: asked, the labels at a tick after it came)
  if (!c) {
    if (keep.size)
      void load();
    return;
  }
  for (const [id, p] of keep) {
    const line = golden.has(id) ? -1 : c.lines.findIndex((l) => l.id === id);
    if (line >= 0)
      golden.set(id, mount(
        <World at={{ x: p.at[0], y: p.at[1], z: p.at[2] }} offset={{ x: 0, y: GOLDEN_OVER, z: 0 }}
          maxDistance={GOLDEN_REACH} occlude="fade">
          <Pin c={c} line={line} on />
        </World>));
  }
}

/** The language the marks are in */
let marksLang = "";

function updateMarks(): void {
  const on = settings.get("progress_marks") === true, g = state();
  // (the title, or the language changed in the menu: gone, mounted again in it; the labels off: theirs gone)
  if (g.mode === "title" || lang() !== marksLang) {
    clearMarks();
    marksLang = lang();
  } else if (!on) {
    clearPins();
  }
  showMarked();
  if (!on || g.mode !== "play") {
    follow("marks", false);
    return;
  }
  const c = catalogueNow();
  if (!c) {
    void load();
    return;
  }
  // (the labels need the game's values all the time they are on)
  follow("marks", true);
  // (on the next frame, with a callback's time of its own; the labels turned off meanwhile mount nothing)
  after(0, () => {
    const states = statesNow();
    if (states && settings.get("progress_marks") === true && state().mode === "play")
      showMarks(c, states, Number(settings.get("progress_marks_distance")) || 40);
  });
}

// ---- the loop ----

/** `changed`: a read of the game moved a line's state (onChange): shown now, with no tick counted in play */
function tick(changed = false): void {
  updateCorner(changed);
  updateMarks();
}

/** The loop, and when it last ran: a callback that runs out of its time ends its every() for good, so a map loaded
 *  with the loop silent for LOOP_LOST_MS starts it again (a slow moment of the PC's no longer ends the panel and the
 *  marks for the session) */
let loop: { off(): void } | null = null;
let lastTick = 0;
const LOOP_LOST_MS = 5000;

function startLoop(): void {
  loop?.off();
  lastTick = now();
  loop = every(COMPANION_EVERY, () => {
    lastTick = now();
    tick();
  });
}

// (a door, a warp, a song: the panel goes as the load starts, not at its seconds' end in the next map, and shows again
//  once Link plays there, CORNER_AFTER ticks after the load)
mapLoading.on(() => {
  hideCorner();
  inPlay = 0;
});
mapLoaded.on(() => {
  clearMarks();
  if (now() - lastTick > LOOP_LOST_MS)
    startLoop();
});
// (a read of the game moved a line's state: the panel and the marks show it, on the frame after the event's. A line
//  pinned or unpinned, in the window or by itself (a pinned line done loses its pin): the panel shows it as on
//  entering an area, once the window closes, so a pin done shows the panel without it; a save loaded takes every pin
//  away, on the title, where the panel shows nothing)
onChange(() => tick(true));
onMarks(() => {
  cornerArea = "";
  updateCorner(true);
  updateMarks();
});
// (its keys, none until the player chooses them, while Link plays: the next page, while it shows, from the page shown (the
//  pages turning on their own start again from there), the panel then shown CORNER_SECONDS from the press; show or hide
//  what is on screen)
action("progress_corner_page").pressed.on(() => {
  if (!corner?.isMounted || windowOpen() || state().mode !== "play")
    return;
  cornerTurns = cornerPage + 1;
  cornerTurnedAt = now();
  updateCorner(true);
  if (cornerEnd)
    endCorner(cornerPages);
});
settings.changed.on("progress_corner", () => {
  cornerHidden = cornerPeek = false;
});
settings.changed.on("progress_corner_scroll", () => {
  if (cornerEnd)
    endCorner(cornerPages);
});
action("progress_corner_toggle").pressed.on(() => {
  if (windowOpen() || state().mode !== "play")
    return;
  const setting = Number(settings.get("progress_corner"));
  if (!cornerHidden && corner?.isMounted) {
    hideCorner();
    cornerHidden = true;
    return;
  }
  cornerHidden = false;
  cornerPeek = setting === CORNER_OFF;
  cornerPeekArea = "";
  cornerArea = "";
  inPlay = Math.max(inPlay, CORNER_AFTER);
  updateCorner(true);
});
startLoop();
