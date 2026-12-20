// The Select (Minus) menu's Progress page, after its Map, in the layout the Gameplay row "In Select menu"
// picks (Off at first): Full, the whole Progress window (main.tsx's); List, as Threads of Time (areas and their kinds on the left, the selected one's sheet on
// the right); Counters, one slot per kind with found / total (the selected kind's nearest secrets beside them); or Map,
// the area's map on the Map's parchment with its secrets, Link and their legend. A footer action opens the Progress window
// over the menu (X). The controller's way in, with no chord to remember: Minus, then R from the Map. It reads the
// game's values only while it shows. Its frames, rules and cursors are the game's own UI textures (`uiTexture:`), in
// the game's font and language.

import * as longshot from "longshot";
import { Box, Canvas, Icon, Image, Pressable, Text, createPausePage, styles, useMemo, useState } from "longshot/ui";
import type { Draw, Mounted, PausePage, UiElement } from "longshot/ui";
import { paused, state as gameState } from "longshot/game";
import { tGame } from "longshot/i18n";
import settings from "longshot/settings";
import { every } from "longshot/time";
import { areaKnown, areaMapChoices, areaMapChoicesNow, areaPlaces, areaPlacesNow, brokenWhy, catalogueNow, follow,
  hereNow, linkSeenNow, load, onChange, onMarks, placeName, positionsNow, seeLink, statesNow, textsNow } from "./shared.ts";
import type { AreaMap, Place } from "./shared.ts";
import { KIND_ICONS, KeptReads, STORY, WOODS, WOODS_AREA, areaMaps, bestMap, drawnWith, fitted, groups, kindOf, mapAreaOf, mapIconOf,
  mapPoints, nearestFirst, nextStep, onFrame, placeIn, withoutPlace, woodsFit, woodsHidden, zones } from "./view.ts";
import { LINK, drawLink, linkAt, linkOn } from "./link.ts";
import { drawWoods, hasItem, woodsLabels } from "./woods.tsx";
import type { Catalogue, State } from "./view.ts";

/** The layouts of the row, by its value (0: no page) */
const LIST = 1, COUNTERS = 2, MAP = 3, FULL = 4;
/** How long the Full layout stays drawn once left, real seconds: the menu's own fade */
const LEAVES = 0.6;

// ---- the game's menus' colours, as their layouts tint their textures
const INK = "#f4ecdc", DIM = "#7d705c", ORANGE = "#e8672a", HI = "#f2904f", GOLD = "#d8b25c", FRAME = "#7a6448";
const ROW = "#0e0a07", ROW_EDGE = "#2f251b", SLOT = "#171009";
const PAPER = "#dcc79b", PAPER_INK = "#3a2716", PAPER_SOFT = "#6e5233", PAPER_LATER = "#94805f", TORN = "#1d120a";
/** The List layout's rows' heights, the height they share (the body's at 1080, less the page's padding), and the most
 *  lines its sheet's box shows (the story's box below it in the body) */
const AREA_ROW = 80, KID_ROW = 66, LIST_ROOM = 650, GOALS = 4;
/** How far the Map layout's parchment reaches past the body: cut to the menu's frame (the page paints under it) */
const BEYOND = 400;

const s = styles({
  page: { flexDirection: "row", flexGrow: 1, font: "game" },
  abs: { position: "absolute" },
  ground: { position: "absolute", inset: { left: -BEYOND, right: -BEYOND, top: -BEYOND, bottom: -BEYOND }, background: "$backdrop" },
  col: { flexDirection: "column" },
  grow: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  none: { fontSize: 30, color: DIM, padding: { left: 130, top: 60 }, font: "game" },
  // List
  aPage: { padding: { left: 130, right: 130, top: 40, bottom: 30 }, gap: 64 },
  aList: { flexDirection: "column", gap: 8, size: { width: 560 }, flexShrink: 0 },
  chips: { flexDirection: "row", flexWrap: "wrap", gap: 34, flexShrink: 0 },
  chip: { flexDirection: "row", alignItems: "center", gap: 10 },
  chipText: { fontSize: 27, color: INK, fontVariantNumeric: "tabular" },
  row: { flexDirection: "row", alignItems: "center", gap: 18, padding: { left: 26, right: 24 }, flexShrink: 0 },
  rowKid: { padding: { left: 74, right: 24 } },
  rowText: { fontSize: 31, color: INK, flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { width: 0 } },
  rowKidText: { fontSize: 28 },
  rowCount: { fontSize: 27, color: GOLD, fontVariantNumeric: "tabular" },
  sheet: { flexDirection: "column", gap: 16, flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  lead: { fontSize: 31, color: INK, lineHeight: 1.5, flexShrink: 0 },
  box: { flexDirection: "column", gap: 12, padding: { left: 52, right: 30, top: 22, bottom: 22 }, flexShrink: 0 },
  boxHead: { fontSize: 24, color: GOLD, letterSpacing: 2 },
  goal: { flexDirection: "row", alignItems: "center", gap: 18 },
  goalName: { fontSize: 30, color: INK },
  goalNeed: { fontSize: 24, color: HI },
  icon: { alignItems: "center", justifyContent: "center", flexShrink: 0 },
  // Counters
  bPage: { padding: { left: 110, right: 110, top: 40, bottom: 30 }, gap: 30 },
  bInfo: { flexDirection: "column", alignItems: "center", gap: 18, size: { width: 640 }, flexShrink: 0,
    padding: { left: 20, right: 20 } },
  bTitle: { fontSize: 54, color: INK, fontWeight: 500 },
  bText: { fontSize: 29, color: INK, textAlign: "center", lineHeight: 1.45 },
  bNear: { flexDirection: "column", alignSelf: "stretch", margin: { top: 10 } },
  bPanel: { flexGrow: 1, alignItems: "center", justifyContent: "center" },
  grid: { flexDirection: "row", flexWrap: "wrap", gap: 26, justifyContent: "center", size: { width: 960 } },
  slot: { size: { width: 220, height: 220 }, flexDirection: "column", alignItems: "center", justifyContent: "center", gap: 14 },
  count: { fontSize: 27, color: "#ffffff", fontWeight: "bold", fontVariantNumeric: "tabular" },
  // Map
  cPage: { flexDirection: "column", flexGrow: 1, font: "game", padding: { left: 130, right: 120, top: 10, bottom: 30 } },
  cHead: { flexDirection: "column", alignItems: "center", flexShrink: 0 },
  cIn: { flexDirection: "row", flexGrow: 1, flexShrink: 1, minSize: { height: 0 }, gap: 30 },
  cTitle: { fontSize: 56, color: PAPER_INK, fontWeight: 500 },
  cRoom: { flexGrow: 1, flexShrink: 1, minSize: { width: 0, height: 0 }, overflow: "clip" },
  cLegend: { flexDirection: "column", gap: 6, size: { width: 520 }, flexShrink: 0, justifyContent: "center" },
  legendRow: { flexDirection: "row", alignItems: "center", gap: 16, size: { height: 76 }, padding: { left: 22, right: 22 } },
  legendName: { fontSize: 28, color: PAPER_INK },
  legendNeed: { fontSize: 22, color: PAPER_SOFT },
});

// ---- the game's pieces: its UI textures, tinted as its layouts tint them

/** One of the game's UI textures in the box, in `tint` */
const tex = (d: Draw, name: string, x: number, y: number, w: number, h: number, tint = "#ffffff",
  fit: "fill" | "contain" = "fill"): void => d.image(`uiTexture:${name}`, { x, y, w, h, fit, tint });

/** A texture repeated at tw x th over a box, cut at its edges (never stretched out of shape) */
const texTile = (d: Draw, name: string, tw: number, th: number, x: number, y: number, w: number, h: number,
  tint = "#ffffff"): void => {
  if (w <= 0 || h <= 0)
    return;
  d.clip({ x, y, w, h }, (k) => {
    for (let yy = y; yy < y + h; yy += th)
      for (let xx = x; xx < x + w; xx += tw)
        tex(k, name, xx, yy, tw, th, tint);
  });
};

/** A frame texture (w0 x h0) in nine pieces at scale sc: its corners (c of its pixels) as they are, its edges drawn along
 *  their length only, so a box of any size keeps the game's corners */
const tex9 = (d: Draw, name: string, w0: number, h0: number, c: number, sc: number, x: number, y: number, w: number,
  h: number, tint = "#ffffff"): void => {
  const k = Math.min(c * sc, w / 2, h / 2), tw = w0 * sc, th = h0 * sc;
  const piece = (cx: number, cy: number, cw: number, ch: number, dx: number, dy: number, dw: number, dh: number) => {
    if (cw > 0 && ch > 0)
      d.clip({ x: cx, y: cy, w: cw, h: ch }, (q) => tex(q, name, dx, dy, dw, dh, tint));
  };
  piece(x, y, k, k, x, y, tw, th);
  piece(x + w - k, y, k, k, x + w - tw, y, tw, th);
  piece(x, y + h - k, k, k, x, y + h - th, tw, th);
  piece(x + w - k, y + h - k, k, k, x + w - tw, y + h - th, tw, th);
  piece(x + k, y, w - 2 * k, k, x, y, w, th);
  piece(x + k, y + h - k, w - 2 * k, k, x, y + h - th, w, th);
  piece(x, y + k, k, h - 2 * k, x, y, tw, h);
  piece(x + w - k, y + k, k, h - 2 * k, x + w - tw, y, tw, h);
  piece(x + k, y + k, w - 2 * k, h - 2 * k, x, y, w, h);
};

/** A box's size, followed */
function useSize(): [{ width: number; height: number }, (z: { width: number; height: number }) => void] {
  const [sz, setSz] = useState({ width: 0, height: 0 });
  return [sz, (z) => (Math.abs(z.width - sz.width) > 0.5 || Math.abs(z.height - sz.height) > 0.5) && setSz({ width: z.width, height: z.height })];
}

/** The game's framed box (its objective box): dark fill, worn edge, the braid down its left side */
function WinBox({ children, gap = 20 }: { children: UiElement | UiElement[]; gap?: number }): UiElement {
  const [sz, onLayout] = useSize();
  return (
    <Box style={[s.box, { gap }]} onLayout={onLayout}>
      <Canvas style={[s.abs, { inset: { left: 0, top: 0 }, size: sz }]} onDraw={(d) => {
        if (!sz.width)
          return;
        tex9(d, "NextActionWinBg_01", 1200, 269, 90, sz.width / 1200, 0, 0, sz.width, sz.height, "#0d0906");
        texTile(d, "NextActionWinBg_02", 600, 134.5, 0, 0, sz.width, sz.height, "#3a2c1e");
        tex9(d, "NextActionWinBg_00", 1200, 269, 90, sz.width / 1200, 0, 0, sz.width, sz.height, FRAME);
        texTile(d, "NextActionWinDeco_00", 22, 22 * 240 / 43, 8, 8, 22, sz.height - 16, FRAME);
      }} />
      {children}
    </Box>
  );
}

/** The game's diamond: filled (within reach), hollow (not yet) */
function Diamond({ hollow = false, size = 18 }: { hollow?: boolean; size?: number }): UiElement {
  return (
    <Canvas style={{ size: { width: size, height: size }, flexShrink: 0 }} onDraw={(d) => hollow
      ? d.path({ points: [[size / 2, 2], [size - 2, size / 2], [size / 2, size - 2], [2, size / 2]], closed: true, stroke: DIM, lineWidth: 2 })
      : tex(d, "NextActionDot_00", -2, -2, size + 4, size + 4, ORANGE)} />
  );
}

/** The game's rule: under a title, a line ending in its diamond and curl; `both`, the separator's knot in its middle */
function Rule({ width, color = FRAME, both = false }: { width: number; color?: string; both?: boolean }): UiElement {
  return (
    <Canvas style={{ size: { width, height: both ? 40 : 30 }, flexShrink: 0 }} onDraw={(d) => {
      if (both) {
        d.line({ x1: 0, y1: 20, x2: width / 2 - 70, y2: 20, color, lineWidth: 2 });
        d.line({ x1: width / 2 + 70, y1: 20, x2: width, y2: 20, color, lineWidth: 2 });
        tex(d, "OptionSeparateMark_00", width / 2 - 76, 0, 152, 40, color, "contain");
        return;
      }
      d.line({ x1: 0, y1: 15, x2: width - 56, y2: 15, color, lineWidth: 2 });
      d.clip({ x: width - 62, y: 0, w: 62, h: 30 }, (k) => tex(k, "LocationDecoLine_01", width - 230, 0, 230, 30, color, "contain"));
    }} />
  );
}

/** A title as the game sets its chapter titles: each word's first letter large, the rest in small capitals */
function SmallCaps({ text, size }: { text: string; size: number }): UiElement {
  return (
    <Box style={{ flexDirection: "row", alignItems: "baseline", gap: size * 0.26, flexWrap: "wrap", flexShrink: 0 }}>
      {text.split(/\s+/).filter(Boolean).map((w, i) => (
        // (the engine has no text baselines: box bottoms meet, so the smaller letters are lifted by their descent's difference)
        // (a script with no capitals, Japanese, Chinese or Korean: the word whole)
        w.toUpperCase() === w.toLowerCase() ? <Text key={`${i}`} style={{ fontSize: size, color: INK, fontWeight: 500 }}>{w}</Text>
        : <Box key={`${i}`} style={{ flexDirection: "row", alignItems: "flexEnd", flexShrink: 0 }}>
          <Text style={{ fontSize: size, color: INK, fontWeight: 500, letterSpacing: 1 }}>{w[0].toUpperCase()}</Text>
          {w.length > 1 ? <Text style={{ fontSize: size * 0.78, color: INK, fontWeight: 500, letterSpacing: 1.5,
            margin: { bottom: size * 0.22 * 0.4 } }}>{w.slice(1).toUpperCase()}</Text> : null}
        </Box>
      ))}
    </Box>
  );
}

/** A line's icon: the game's map icon, else its kind's */
function LineIcon({ c, states, line, size = 40 }: { c: Catalogue; states: State[]; line: number; size?: number }): UiElement {
  const l = c.lines[line], icon = mapIconOf(c, l);
  return (
    <Box style={[s.icon, { size: { width: size, height: size } }]}>
      {icon ? <Icon mapIcon={icon.icon} grey={states[line] === "locked"} style={{ fontSize: size }} />
        : <Icon name={KIND_ICONS[kindOf(c, l)] ?? "dot"} style={{ fontSize: size * 0.7, color: GOLD }} />}
    </Box>
  );
}

/** A kind's picture: the map icon of its first line that has one */
function KindIcon({ c, kind, size }: { c: Catalogue; kind: string; size: number }): UiElement {
  const l = c.lines.find((x) => kindOf(c, x) === kind && mapIconOf(c, x));
  const icon = l ? mapIconOf(c, l) : null;
  return (
    <Box style={[s.icon, { size: { width: size, height: size } }]}>
      {icon ? <Icon mapIcon={icon.icon} style={{ fontSize: Math.min(160, size) }} />
        : <Icon name={KIND_ICONS[kind] ?? "dot"} style={{ fontSize: Math.min(160, size * 0.7), color: GOLD }} />}
    </Box>
  );
}

const shortName = (c: Catalogue, line: number): string => {
  const tx = textsNow(), l = c.lines[line];
  return withoutPlace(tx.name(l), [placeName(l.area), tx.place(l.area)]);
};
const needOf = (c: Catalogue, line: number): string => textsNow().parts(c.lines[line])[1];

/** A goal: its diamond (not on paper), icon, name, and what it needs in the game's highlight */
function Goal({ c, states, line, paper = false }: { c: Catalogue; states: State[]; line: number; paper?: boolean }): UiElement {
  const later = states[line] !== "available", need = needOf(c, line);
  return (
    <Box style={[s.goal, paper ? s.grow : null]}>
      {paper ? null : <Diamond hollow={later} />}
      <LineIcon c={c} states={states} line={line} size={paper ? 38 : 42} />
      <Box style={[s.col, s.grow]}>
        <Text style={[paper ? s.legendName : s.goalName, later ? { color: paper ? PAPER_LATER : DIM } : null]} maxLines={1}>
          {shortName(c, line)}
        </Text>
        {need ? <Text style={[paper ? s.legendNeed : s.goalNeed, later && !paper ? { color: DIM } : null]} maxLines={1}>{need}</Text> : null}
      </Box>
    </Box>
  );
}

/** The lines of `area` still to do, those within reach first */
const leftIn = (c: Catalogue, states: State[], area: string, kind: string | null = null): number[] =>
  groups(c, states, area, "left", new Set()).filter((g) => kind === null || g.kind === kind).flatMap((g) => g.lines)
    .sort((a, b) => Number(states[b] === "available") - Number(states[a] === "available"));

// ---- List: as Threads of Time

/** A row of the list: dark, the selected one the game's blue band with its white bar; a kind's row with the braid */
function TreeRow({ on, kid = false, autoFocus, onFocus, children }: { on: boolean; kid?: boolean; autoFocus?: boolean;
  onFocus: () => void; children: UiElement[] }): UiElement {
  const [sz, onLayout] = useSize();
  const { width: w, height: h } = sz;
  // (the row's look drawn under it: a Canvas over a control covers it, and the D-pad skips a covered control)
  return (
    <Box style={{ size: { height: kid ? KID_ROW : AREA_ROW }, flexShrink: 0 }}>
      <Box style={[s.abs, { inset: { left: 0, top: 0, right: 0, bottom: 0 } }]} onLayout={onLayout}>
      <Canvas style={[s.abs, { inset: { left: 0, top: 0 }, size: sz }]} onDraw={(d) => {
        if (!w)
          return;
        d.rect({ x: 0, y: 0, w, h, fill: kid ? "#0d0a07" : ROW });
        texTile(d, "ChallengeIndexBg_01", 400, 66.5, 0, 0, w, h, "#2a2016");
        d.rect({ x: 0, y: h - 2, w, h: 2, fill: ROW_EDGE });
        if (on) {
          d.path({ points: [[0, 0], [w, 0], [w, h], [0, h]], closed: true, fill: "#3450b4", fillTo: "#1b2a6c" });
          d.rect({ x: 0, y: 0, w, h: 1, fill: "#7d93e055" });
          d.rect({ x: 0, y: h - 1, w, h: 1, fill: "#7d93e055" });
          texTile(d, "ChallengeSelect_00", 16, 16 * 200 / 93, -6, -4, 16, h + 8);
        }
        if (kid)
          texTile(d, "NextActionWinDeco_00", 20, 20 * 240 / 43, 34, 0, 20, h, on ? "#9fb0e8" : "#6a5a45");
      }} />
      </Box>
      <Pressable style={[s.row, kid ? s.rowKid : null, { flexGrow: 1 }]} onFocus={onFocus}
        onPress={onFocus} autoFocus={autoFocus} selected={on}>
        {children}
      </Pressable>
    </Box>
  );
}

function ListPage({ c, states, area: link }: { c: Catalogue; states: State[]; area: string }): UiElement {
  const tx = textsNow(), zs = useMemo(() => zones(c, states).filter((z) => z.key !== STORY), [states]);
  // (Link in a place with no line but the story's, as the Temple of Time: the first area)
  const area = zs.some((z) => z.key === link) ? link : zs[0]?.key ?? link;
  const at = Math.max(0, zs.findIndex((z) => z.key === area));
  const kinds = useMemo(() => groups(c, states, area, "left", new Set()), [states, area]);
  const [sel, setSel] = useState<string>(`a:${area}`);
  // (the areas round Link's, his opened on its kinds: as many rows as the body holds, two before it at most)
  const room = Math.max(0, Math.floor((LIST_ROOM - kinds.length * (KID_ROW + 8)) / (AREA_ROW + 8)) - 1);
  const before = zs.slice(Math.max(0, at - Math.min(2, Math.floor(room / 2))), at);
  const after = zs.slice(at + 1, at + 1 + room - before.length);
  const kindSel = sel.startsWith("k:") ? sel.slice(2) : null, areaSel = sel.startsWith("a:") ? sel.slice(2) : area;
  const shown = leftIn(c, states, areaSel, kindSel);
  const feasible = shown.filter((i) => states[i] === "available").length;
  const next = useMemo(() => nextStep(c, states), [states]);
  const counts = useMemo(() => c.kinds.map((k) => {
    let done = 0, total = 0;
    c.lines.forEach((l, i) => {
      if (l.area === areaSel && l.place !== STORY && kindOf(c, l) === k) {
        total++;
        done += states[i] === "done" ? 1 : 0;
      }
    });
    return { k, done, total };
  }).filter((q) => q.total > 0 && (kindSel === null || q.k === kindSel)), [states, areaSel, kindSel]);
  const total = counts.reduce((n, q) => n + q.total, 0), done = counts.reduce((n, q) => n + q.done, 0);
  const areaRow = (z: (typeof zs)[number]) => (
    <TreeRow key={`a:${z.key}`} on={sel === `a:${z.key}`} onFocus={() => setSel(`a:${z.key}`)} autoFocus={z.key === area}>
      {z.feasible ? <Diamond /> : <Box style={{ size: { width: 18 } }} />}
      <Text style={s.rowText} maxLines={1}>{placeName(z.key)}</Text>
      <Text style={s.rowCount}>{z.feasible ? `${z.feasible}` : ""}</Text>
    </TreeRow>
  );
  return (
    <Box style={[s.page, s.aPage]}>
      <Box style={s.aList}>
        {before.map(areaRow)}
        {zs.length ? areaRow(zs[at]) : null}
        {kinds.map((g) => {
          const n = g.lines.filter((i) => states[i] === "available").length;
          return (
            <TreeRow key={`k:${g.kind}`} kid on={sel === `k:${g.kind}`} onFocus={() => setSel(`k:${g.kind}`)}>
              {n ? <Diamond size={16} /> : <Box style={{ size: { width: 16 } }} />}
              <Text style={[s.rowText, s.rowKidText]} maxLines={1}>{tx.kind(g.kind)}</Text>
              <Text style={s.rowCount}>{n ? `${n}` : ""}</Text>
            </TreeRow>
          );
        })}
        {after.map(areaRow)}
      </Box>
      <Box style={s.sheet}>
        <SmallCaps text={kindSel !== null ? tx.kind(kindSel) : placeName(areaSel)} size={52} />
        <Rule width={640} />
        <Text style={s.lead}>
          {tGame("{n} within reach now. {left} of the {total} here still to find.",
            { n: feasible, left: total - done, total })}
        </Text>
        <Box style={s.chips}>
          {counts.map((q) => (
            <Box key={q.k} style={s.chip}>
              <KindIcon c={c} kind={q.k} size={40} />
              <Text style={[s.chipText, q.done === q.total ? { color: GOLD } : null]}>{`${q.done}/${q.total}`}</Text>
            </Box>
          ))}
        </Box>
        <WinBox>
          {shown.length ? shown.slice(0, GOALS).map((i) => <Goal key={`${i}`} c={c} states={states} line={i} />)
            : [<Text key="none" style={[s.goalName, { color: DIM }]}>{tGame(done === total ? "All found." : "None within reach yet.")}</Text>]}
        </WinBox>
        {next >= 0 ? (
          <WinBox gap={14}>
            <Text style={s.boxHead}>{tGame("Next in the story").toUpperCase()}</Text>
            <Box style={s.goal}>
              <Diamond />
              <Text style={s.goalName}>{tx.name(c.lines[next])}</Text>
            </Box>
          </WinBox>
        ) : null}
      </Box>
    </Box>
  );
}

// ---- Counters: one slot per kind

function Slot({ c, kind, done, total, on, onFocus, autoFocus }: { c: Catalogue; kind: string; done: number; total: number;
  on: boolean; onFocus: () => void; autoFocus?: boolean }): UiElement {
  const W = 220, part = total ? done / total : 0;
  return (
    <Box style={{ size: { width: W, height: W } }}>
      <Canvas style={[s.abs, { inset: { left: 0, top: 0 }, size: { width: W, height: W } }]} onDraw={(d) => {
        if (on)
          tex(d, "SelectItemBaseGlow_00", -16, -16, W + 32, W + 32, "#ffe2a8");
        d.rect({ x: 12, y: 12, w: W - 24, h: W - 24, fill: SLOT });
        tex(d, "ValidItemBase_00", 12, 12, W - 24, W - 24, "#3b2c1d");
        tex(d, "ValidItemBase_01", 4, 4, W - 8, W - 8, on ? "#ffffff" : "#9a8262");
        // (how far along: a thin gauge across the slot's foot)
        d.rect({ x: 46, y: W - 46, w: W - 92, h: 6, fill: "#00000099" });
        d.rect({ x: 46, y: W - 46, w: (W - 92) * part, h: 6, fill: done === total ? GOLD : "#c98a3a" });
      }} />
      <Pressable style={[s.slot, s.abs, { inset: { left: 0, top: 0 } }]} onFocus={onFocus} onPress={onFocus}
        autoFocus={autoFocus} selected={on}>
        <KindIcon c={c} kind={kind} size={84} />
        <Text style={[s.count, done === total ? { color: GOLD } : null]}>{`${done}/${total}`}</Text>
      </Pressable>
    </Box>
  );
}

function CountersPage({ c, states, area }: { c: Catalogue; states: State[]; area: string }): UiElement {
  const tx = textsNow();
  // (every kind's counts in one pass over the catalogue, once a change: the D-pad's moves draw the page again)
  const counts = useMemo(() => {
    const by = new Map<string, { done: number; total: number; feasible: number }>();
    c.lines.forEach((l, i) => {
      const k = kindOf(c, l), n = by.get(k) ?? { done: 0, total: 0, feasible: 0 };
      by.set(k, n);
      n.total++;
      n.done += states[i] === "done" ? 1 : 0;
      n.feasible += states[i] === "available" ? 1 : 0;
    });
    return by;
  }, [states]);
  const kinds = c.kinds.filter((k) => counts.has(k));
  const count = (k: string) => counts.get(k) ?? { done: 0, total: 0, feasible: 0 };
  // (first the kind with the most within reach)
  const first = [...kinds].sort((a, b) => count(b).feasible - count(a).feasible)[0] ?? "";
  const [sel, setSel] = useState(first);
  const n = count(sel);
  // (the nearest first, by Link's last place seen; with none of them placed in his map, his area's first)
  const ranked = nearestFirst(c, c.lines.map((_, i) => i).filter((i) => kindOf(c, c.lines[i]) === sel
    && states[i] === "available"), positionsNow(c), linkSeenNow(), area);
  const near = ranked.lines.slice(0, 3);
  return (
    <Box style={[s.page, s.bPage]}>
      <Box style={s.bInfo}>
        <KindIcon c={c} kind={sel} size={150} />
        <Text style={s.bTitle}>{tx.kind(sel)}</Text>
        <Rule width={520} both />
        <Text style={s.bText}>
          {`${tGame("{done} of {total} found.", { done: n.done, total: n.total })}\n${n.feasible
            ? tGame(ranked.near ? "{n} within reach now, the nearest first:" : "{n} within reach now, this area's first:",
              { n: n.feasible }) : tGame("None within reach yet.")}`}
        </Text>
        {near.length ? (
          <Box style={s.bNear}><WinBox gap={14}>
            {near.map((i) => (
              <Box key={`${i}`} style={s.goal}>
                <LineIcon c={c} states={states} line={i} size={38} />
                <Box style={[s.col, s.grow]}>
                  <Text style={s.goalName} maxLines={1}>{shortName(c, i)}</Text>
                  <Text style={s.goalNeed} maxLines={1}>{[placeName(c.lines[i].area), needOf(c, i)].filter(Boolean).join(" · ")}</Text>
                </Box>
              </Box>
            ))}
          </WinBox></Box>
        ) : null}
      </Box>
      <Box style={s.bPanel}>
        <Box style={s.grid}>
          {kinds.map((k) => {
            const q = count(k);
            return <Slot key={k} c={c} kind={k} done={q.done} total={q.total} on={k === sel} onFocus={() => setSel(k)} autoFocus={k === first} />;
          })}
        </Box>
      </Box>
    </Box>
  );
}

// ---- Map: the area's map on the Map's parchment

/** The Map layout's reads by area and Link's age, kept as they come (KeptReads): emptied as the page is entered, so a
 *  visit reads again, once, what shared.ts's caches lack; `mapsCame` counts those come, a prop of the layouts: drawn
 *  again with the same props, the page kept its Map as it was, without the map a read brought */
let mapsCame = 0;
const mapReads = new KeptReads<{ maps: AreaMap[]; places: ReadonlyMap<string, readonly Place[]> }>(() => { mapsCame++; redraw(); });

/** The area's best map and its points (null until read: the read draws the page again) */
function areaMap(c: Catalogue, area: string, lines: readonly number[]) {
  const key = `${area}/${gameState().age === "adult"}`;
  const cached = areaMapChoicesNow(area), cachedPlaces = areaPlacesNow(area);
  const got = cached && cachedPlaces ? { maps: cached, places: cachedPlaces }
    : mapReads.of(key, () => Promise.all([areaMapChoices(area), areaPlaces(c, area)]).then(([maps, places]) => ({ maps, places })));
  if (!got)
    return null;
  const choices = got.maps, places = got.places;
  const maps = areaMaps(mapAreaOf(area), gameState().age === "adult", null);
  const at = (l: Catalogue["lines"][number]) => placeIn(l, places, maps)?.at;
  const all = c.lines.flatMap((l, i) => (l.area === area ? [i] : []));
  if (!choices.length)
    return null;
  const f = choices[bestMap(choices.map((m) => m.frame), (fr) => mapPoints(c, all, at, fr))].frame;
  return f.picture ? { frame: f, picture: f.picture, aspect: Math.abs((f.right - f.left) / (f.bottom - f.top)), drawn: f.drawn,
    points: mapPoints(c, lines, at, f) } : null;
}

/** Room kept round the map, past fitted's own, for the selected point's ring (40 px from its centre): a point at its
 *  edge stays whole in the map's room, which cuts what passes it */
const ICON_ROOM = 28;

/** The Map's parchment, under the whole frame: darker towards its sides, torn there */
function Parchment(): UiElement {
  const [sz, onLayout] = useSize();
  return (
    // (its paper's colour under the drawing: the frames before the size is known are paper too, not the menu's black)
    <Box style={[s.abs, { inset: { left: 0, right: 0, top: -BEYOND, bottom: -BEYOND }, background: PAPER }]} onLayout={onLayout}>
      <Canvas style={[s.abs, { inset: { left: 0, top: 0 }, size: sz }]} onDraw={(d) => {
        const { width: W, height: H } = sz;
        d.rect({ x: 0, y: 0, w: W, h: H, fill: PAPER });
        for (let i = 0; i < 14; i++) {
          const a = Math.round(0.1 * (1 - i / 14) * 255).toString(16).padStart(2, "0");
          d.rect({ x: i * 8, y: 0, w: 8, h: H, fill: `#7a5a30${a}` });
          d.rect({ x: W - (i + 1) * 8, y: 0, w: 8, h: H, fill: `#7a5a30${a}` });
        }
        let seed = 7;
        const rnd = (): number => ((seed = (seed * 9301 + 49297) % 233280) / 233280);
        for (const side of [0, 1]) {
          const pts: [number, number][] = [[side ? W : 0, 0]];
          for (let y = 0; y <= H; y += 14)
            pts.push([side ? W - 6 - rnd() * 16 : 6 + rnd() * 16, y]);
          pts.push([side ? W : 0, H]);
          d.path({ points: pts, closed: true, fill: TORN });
        }
      }} />
    </Box>
  );
}

function MapPage({ c, states, area }: { c: Catalogue; states: State[]; area: string; came: number }): UiElement {
  const lines = leftIn(c, states, area).slice(0, 8);
  const [sel, setSel] = useState(lines[0] ?? -1);
  const [room, onRoom] = useSize();
  const map = areaMap(c, area, lines);
  // (the picture's drawn part, grown to its points, fills the room under the title, as the Progress window's map; the
  //  rest of the picture, its paper margins, passes the room and is cut there, not drawn over the title or the legend)
  // (the Lost Woods: the Progress window's view of them and its drawing over the picture, their ways and names)
  const woods = area === WOODS_AREA;
  // (Link off the drawn part and the points is in the map's room too: the window's map, its floors and pans, keeps
  //  its own fit)
  const me = map ? linkAt(map.frame, area, -1) : null;
  const iw = room.width - 2 * ICON_ROOM, ih = room.height - 2 * ICON_ROOM;
  const r = !map || !room.width ? null
    : woods ? woodsFit(map.frame, iw, ih) : fitted(iw, ih, map.aspect, drawnWith(map.drawn, me ? [...map.points, me] : map.points));
  const hidden = woods ? woodsHidden(hasItem) : null;
  // (Link where he is, as on the window's map: the whole picture, any floor of a dungeon)
  const link = map && r ? linkOn(map.frame, area, r, -1) : null;
  let points = map?.points ?? [];
  if (woods && map) {
    // (the Deku Theater's lines are done on its stage, under the ground west of its hole, not at the hole)
    const [sx, sz] = WOODS.theater.stage, [u, v] = onFrame(map.frame, [sx, 0, sz]);
    points = points.map((p) => (WOODS.theater.lines.includes(c.lines[p.line].id) ? { ...p, x: u, y: v } : p));
  }
  return (
    <Box style={s.cPage}>
      <Parchment />
      <Box style={s.cHead}>
        <Text style={s.cTitle} maxLines={1}>{placeName(area)}</Text>
        <Rule width={620} color="#8a6c45" both />
      </Box>
      <Box style={s.cIn}>
        <Box style={s.cRoom} onLayout={onRoom}>
          {map && r ? (
            <Box style={[s.abs, { inset: { left: ICON_ROOM, top: ICON_ROOM }, size: { width: iw, height: ih } }]}>
              <Image map={map.picture} fit="fill" style={[s.abs, { inset: { left: r.x, top: r.y }, size: { width: r.w, height: r.h } }]} />
              {hidden ? (
                <Canvas style={[s.abs, { inset: { left: 0, top: 0 }, size: { width: iw, height: ih } }]}
                  onDraw={(d) => drawWoods(d, map.frame, r, hidden)} />
              ) : null}
              {hidden ? woodsLabels(map.frame, r, { width: iw, height: ih }, hidden) : null}
              {points.map((p) => (
                <Box key={`${p.line}`} style={[s.abs, { inset: { left: r.x + p.x * r.w - 26, top: r.y + p.y * r.h - 26 }, size: { width: 52, height: 52 },
                  alignItems: "center", justifyContent: "center" }]}>
                  {p.line === sel ? (
                    <Canvas style={[s.abs, { inset: { left: -14, top: -14 }, size: { width: 80, height: 80 } }]} onDraw={(d) => {
                      d.circle({ x: 40, y: 40, r: 34, fill: "#fff3c822", stroke: "#ffffff", lineWidth: 4 });
                      d.circle({ x: 40, y: 40, r: 39, stroke: "#ffffff55", lineWidth: 3 });
                    }} />
                  ) : null}
                  <LineIcon c={c} states={states} line={p.line} size={p.line === sel ? 52 : 44} />
                </Box>
              ))}
              {link ? (
                <Box inert style={[s.abs, { inset: { left: link.x - LINK.x, top: link.y - LINK.y }, size: { width: LINK.w, height: LINK.h } }]}>
                  <Canvas style={{ size: { width: LINK.w, height: LINK.h } }} onDraw={(d) => drawLink(d, link.angle)} />
                </Box>
              ) : null}
            </Box>
          ) : null}
        </Box>
        <Box style={s.cLegend}>
          {lines.length ? null : <Text style={s.legendName}>{tGame(c.lines.some((l, i) => l.area === area && l.place !== STORY
            && states[i] !== "done") ? "None within reach yet." : "All found.")}</Text>}
          {lines.map((i, k) => (
            <Box key={`${i}`} style={{ size: { height: 76 }, flexShrink: 0 }}>
              <Canvas style={[s.abs, { inset: { left: -20, top: -10 }, size: { width: 560, height: 96 } }]} onDraw={(d) => {
                if (i === sel) {
                  tex9(d, "CmnBtnCursorGlow_00", 533, 187, 60, 0.5, 6, 0, 548, 96, "#fff4cf");
                  d.rect({ x: 24, y: 14, w: 512, h: 68, fill: "#fbf1da" });
                  tex9(d, "CmnBtnCursorLine_00", 533, 187, 60, 0.45, 14, 6, 532, 84);
                } else if (lines[k + 1] !== sel)
                  d.line({ x1: 36, y1: 89, x2: 524, y2: 89, color: "#b59c72", lineWidth: 1.5 });
              }} />
              <Pressable style={[s.legendRow, { flexGrow: 1 }]} onFocus={() => setSel(i)} onPress={() => setSel(i)}
                autoFocus={i === lines[0]} selected={i === sel}>
                <Goal c={c} states={states} line={i} paper />
              </Pressable>
            </Box>
          ))}
        </Box>
      </Box>
    </Box>
  );
}

// ---- the page

const LAYOUTS: Record<number, (p: { c: Catalogue; states: State[]; area: string; came: number }) => UiElement> =
  { [LIST]: ListPage, [COUNTERS]: CountersPage, [MAP]: MapPage };

/** The Full layout, main.tsx's: the Progress window's contents, and its turn between the list and the map */
interface Full { view: (c: Catalogue, visit: number) => UiElement; flip: () => void;
  onAct: (fn: (act: { label: string; press: () => void } | null) => void) => void }
let full: Full | null = null;
/** The page shows, or left a moment ago: the Full layout reads the game while it is drawn, so only then */
let drawn = false;
/** The visits so far: each draws the Full layout anew, its focus on the lines again */
let visits = 0;

/** The row's layout: 0 (no page) to 4 */
const layout = (): number => {
  const v = settings.get("progress_page");
  return typeof v === "number" && (LAYOUTS[v] || v === FULL) ? v : 0;
};

/** The page as it is now (a tree of its own each time: the body draws what it is given) */
function pageNow(): UiElement {
  if (layout() === FULL && !drawn)
    return <Box />;
  const c = catalogueNow(), states = c ? statesNow() : null, Layout = LAYOUTS[layout()];
  // (inside Hyrule Field, Link's area is the nearest line's: none until the map's placements are read)
  // (the Map layout's on its parchment already: from the Map's own parchment, no black page between them)
  if (!c || !states || !areaKnown(c) || !Layout && layout() !== FULL)
    return layout() === MAP
      ? <Box style={s.page}><Parchment /><Text style={[s.none, { color: PAPER_SOFT }]}>{brokenWhy() || tGame("Reading the save…")}</Text></Box>
      : <Box style={s.page}><Text style={s.none}>{brokenWhy() || tGame("Reading the save…")}</Text></Box>;
  if (!Layout)
    return full ? grounded(full.view(c, visits)) : <Box />;
  return grounded(<Layout c={c} states={states} area={hereNow(c)} came={mapsCame} />);
}

/** A ground of its own behind every layout but the Map's parchment: the menu's pane starts a little under the header, a
 *  shade lighter than what is above it, its edge a line across the page */
const grounded = (el: UiElement): UiElement => (layout() === MAP ? el
  : <Box style={s.page}><Box inert style={s.ground} />{el}</Box>);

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
export function pausePage(open: () => void, whole: Full): void {
  full = whole;
  if (!longshot.has("game.pauseMenu.addPage"))
    return;
  // (the tab's and the footer's captions in the game's language, which its font draws)
  page = createPausePage({ id: "progress", label: tGame("Progress") }, { after: "map" });
  // (a tab only when the player picks a layout: the Progress page row, off at first)
  const shown = () => {
    page?.setVisible(layout() !== 0);
    redraw();
  };
  shown();
  settings.changed.on("progress_page", shown);
  // (Link's place as the game pauses: a quarter second into its pause menu, player.state() has none, and inside Hyrule
  //  Field his area is the line nearest it)
  if (longshot.has("game.paused"))
    paused.on((p) => {
      if (p.game)
        seeLink();
    });
  // (under the frame: the Map layout's parchment runs under the header and the footer, as the Map's)
  body = page.mount(pageNow(), { underFrame: true });
  const opens = longshot.has("game.pauseMenu.addFooterButton")
    ? page.addFooterButton({ button: "x", label: tGame("Open the Progress window") }) : null;
  opens?.pressed.on(open);
  // (Full: A on a line marks it, as in the window; only while a line has the focus, else A is the control's it is on)
  const acts = opens ? page.addFooterButton({ button: "a", label: tGame("Mark") }) : null;
  acts?.setVisible(false);
  let act: { label: string; press: () => void } | null = null;
  full.onAct((now) => {
    if (now && now.label !== act?.label)
      acts?.setLabel(tGame(now.label));
    if (!now !== !act)
      acts?.setVisible(!!now);
    act = now;
  });
  acts?.pressed.on(() => act?.press());
  // (Full: Y turns between its list and its map, L and R being the menu's tabs; and the window has nothing more)
  const turns = opens ? page.addFooterButton({ button: "y", label: tGame("List / Map") }) : null;
  turns?.pressed.on(() => full?.flip());
  const footer = (): void => {
    opens?.setVisible(layout() !== FULL);
    turns?.setVisible(layout() === FULL);
  };
  footer();
  settings.changed.on("progress_page", footer);
  let leaves: { off(): void } | null = null;
  page.onEnter.on(() => {
    leaves?.off();
    leaves = null;
    drawn = true;
    visits++;
    follow("pause", true);
    // (a new visit draws the Map again too: one left with its read pending, that read let go, would keep its empty map)
    mapReads.clear();
    mapsCame++;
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
    leaves?.off();
    leaves = every(LEAVES, () => {
      leaves?.off();
      leaves = null;
      drawn = false;
      // (Full's contents follow the save: gone with the page, the row switched Off over it too)
      if (layout() === FULL || layout() === 0)
        body?.update(<Box />);
    });
    waiting?.off();
    waiting = null;
  });
}

onChange(redraw);
onMarks(redraw);
