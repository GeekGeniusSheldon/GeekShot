// The Progress window: what the save being played has done and what is left, as an atlas: the story and the areas on
// the left (Link's first), each with its bar and one mark (done, or "here"), the area chosen on the right, its lines kind
// by kind with each one's icon and state, and the line chosen in full below. Its key (F2, or both stick presses on a
// controller; the player's own: the key on the Gameplay tab, the chord in the Mods tab) opens and closes it; Esc, B
// or its close box closes it. Show (feasible now, what is left, all) and the rewards shown are kept between openings. Sizes are the game's own px on its 1920x1080
// screen: text 21 px (the theme's body is 27), areas 44 px and lines 40 px (its rows are 60), so the atlas fits.
//
// The rules are view.ts's; the catalogue, its texts and the lines' states (longshot/progress's), shared with the corner
// panel and the marks in the world (companions.tsx), are shared.ts's. Nothing of the window runs while it is closed: it
// is mounted when it opens. Open, it follows the lines' changes (the game reads the save's values once a second) and
// works the lists out again only when one of them changed.

import { Box, ButtonPrompt, Icon, List, Pressable, Text, Window, styles, useEffect, useMemo, useState } from "longshot/ui";
import type { IconName, UiNode } from "longshot/ui";
import { Divider } from "longshot/ui/kit";
import { t } from "longshot/i18n";
import { action } from "longshot/input";
import { global as store } from "longshot/storage";
import { brokenWhy, catalogueNow, closeWindow, follow, hereNow, load, onChange, openWindow, placeName, statesNow, textsNow,
  windowOpen } from "./shared";
import { KIND_ICONS, SHOWS, STORY, cell, current, groups, kindCount, nextStep, zones } from "./view";
import type { Catalogue, Show, State, Zone } from "./view";
import { hideCorner } from "./companions";

const ZONE_ROW = 44;
const ROW = 40;
const TEXT = 21;
const SMALL = 17;
/** The room at a list's right for its scroll bar (the kit draws it 12 px wide at the box's end) */
const BAR = 14;
/** The gutter from the window's edges to its contents */
const EDGE = 22;

const s = styles({
  // (the page against the title bar and the window's edges, its header stuck under the title: no window padding)
  win: { padding: 0 },
  page: { flexDirection: "column", size: { width: "100%", height: "100%" }, background: "$card", fontSize: TEXT },
  head: { flexDirection: "row", alignItems: "center", gap: 22, flexShrink: 0, padding: { left: EDGE, right: EDGE, top: 10, bottom: 10 } },
  stat: { flexDirection: "row", alignItems: "center", gap: 8 },
  // (the glyph alone at the gutter, as wide as it is: on the dark card, a well round it would not show)
  statIcon: { size: { width: 18, height: 28 }, justifyContent: "center", alignItems: "center" },
  // (18 px in its 18 px box: the icon on whole pixels)
  statIconGlyph: { fontSize: 18 },
  statNum: { fontSize: 23, fontWeight: "bold" },
  statOf: { fontSize: 18, color: "$muted" },
  grow: { flexGrow: 1 },
  // (Show's choices as the menu's tabs: the chosen one on the tab's fill, the others in sand)
  seg: { flexDirection: "row", gap: 4 },
  // (every item and row keeps a 2 px border, clear when it is not chosen: choosing one moves nothing in it)
  segItem: { flexShrink: 0, flexDirection: "row", alignItems: "center", gap: 6, padding: { left: 14, right: 14, top: 4, bottom: 4 },
    borderRadius: "$radius.tab", border: 2, borderColor: "#00000000", hover: { background: "$tabHover" }, focus: { borderColor: "$focus" } },
  segOn: { background: "$tab" },
  // (an icon, not a "✓" in the text: the game's font has no such glyph)
  segCheck: { fontSize: 16, color: "$ink" },
  segText: { fontSize: 19, color: "$sand" },
  segTextOn: { fontSize: 19, color: "$ink", fontWeight: "bold" },
  rewards: { flexDirection: "row", flexWrap: "wrap", gap: 8, flexShrink: 0, padding: { left: EDGE, right: EDGE, top: 6, bottom: 6 } },
  big: { flexDirection: "row", alignItems: "center", gap: 14, flexShrink: 0, margin: { left: EDGE, right: EDGE, top: 10 } },
  track: { flexGrow: 1, size: { height: 10 }, borderRadius: 5, background: "$border" },
  trackThin: { size: { height: 4 }, borderRadius: 2, background: "$border" },
  // (the fills lie on each other from the left, with the track's corners: done over done and feasible, so the
  // feasible one goes on under the done one's rounded end and no gap shows between them)
  fill: { position: "absolute", inset: { left: 0, top: 0 } },
  fillDone: { background: "$good" },
  fillFeasible: { background: "$warn" },
  counts: { flexDirection: "row", flexShrink: 0 },
  bigText: { fontSize: 18, color: "$muted" },
  body: { flexDirection: "row", flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 }, margin: { top: 10 } },
  // (one gutter, EDGE, from the window's edges to what is in it, header, bars, rows and help alike; the rows on each side of
  //  the divider as far from it, BAR (the left list's scroll bar) and the right column's padding)
  left: { flexDirection: "column", size: { width: 470 }, flexShrink: 0, padding: { left: EDGE, right: 4, top: 10, bottom: 10 },
    gap: 4 },
  story: { flexDirection: "column", gap: 2, padding: { left: 14, right: 14, top: 10, bottom: 10 }, background: "$surfaceSunken", border: 2, borderColor: "$border",
    borderRadius: "$radius", flexShrink: 0, margin: { bottom: 6, right: BAR } },
  eyebrow: { fontSize: 16, color: "$accent", fontWeight: "bold", letterSpacing: 1.5 },
  storyLine: { flexDirection: "row", alignItems: "center", gap: 10 },
  // (a row ends BAR px before its list's right end, where the scroll bar the pointer shows is drawn, as the Insert menu's
  //  rows leave it: the List lays its rows at its whole width; the story box and the detail end where the rows do)
  list: { flexGrow: 1, flexShrink: 1, flexBasis: 0, minSize: { height: 0 } },
  zone: { flexDirection: "column", justifyContent: "center", gap: 4, size: { height: ZONE_ROW }, margin: { right: BAR }, padding: { left: 8, right: 8 },
    borderRadius: "$radius", border: 2, borderColor: "#00000000" },
  zoneOn: { background: "$hover", borderColor: "$focus" },
  zoneTop: { flexDirection: "row", alignItems: "center", gap: 10 },
  zoneMark: { size: { width: 30 }, flexShrink: 0, flexDirection: "row", justifyContent: "center", alignItems: "center", fontSize: 20, color: "$accent" },
  zoneName: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, fontSize: TEXT, fontWeight: "bold" },
  zoneCount: { fontSize: SMALL, color: "$muted" },
  zoneTrack: { margin: { left: 40 } },
  right: { flexDirection: "column", flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, padding: { left: 18, right: EDGE - BAR, top: 10, bottom: 12 }, gap: 6 },
  title: { flexDirection: "row", alignItems: "flexEnd", gap: 14, flexShrink: 0 },
  titleText: { fontSize: 30, fontWeight: "bold", color: "$inkBright" },
  titleNote: { fontSize: 18, color: "$muted" },
  // (a kind's heading: its name and count over a thin rule, the lines' width)
  group: { flexDirection: "column", justifyContent: "flexEnd", gap: 4, size: { height: ROW }, margin: { right: BAR },
    padding: { left: 10, right: 10, bottom: 4 } },
  groupTop: { flexDirection: "row", alignItems: "flexEnd" },
  // (as the menu's section titles: small, bold, in the accent colour)
  groupText: { fontSize: 17, color: "$accent", fontWeight: "bold", letterSpacing: 1.5, flexGrow: 1 },
  line: { flexDirection: "row", alignItems: "center", gap: 10, size: { height: ROW }, margin: { right: BAR }, padding: { left: 8, right: 8 },
    borderRadius: "$radius", border: 2, borderColor: "#00000000" },
  // (every other row, areas and lines alike, a shade lighter)
  lineAlt: { background: "#1c1611e6" },
  // (the row chosen as the menu lights its rows: the focus's edge and the faint mustard fill)
  lineOn: { background: "$hover", borderColor: "$focus" },
  // (a line's state, its tick, diamond or padlock, centred in the same width)
  state: { size: { width: 26 }, flexShrink: 0, flexDirection: "row", justifyContent: "center", alignItems: "center" },
  stateGlyph: { fontSize: 20, fontWeight: "bold" },
  obj: { size: { width: 34, height: 34 }, flexShrink: 0, borderRadius: 6, background: "$surfaceSunken", justifyContent: "center", alignItems: "center" },
  objIcon: { fontSize: 20 },
  lineName: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, fontSize: TEXT },
  chip: { flexShrink: 0, maxSize: { width: 560 }, padding: { left: 12, right: 12, top: 2, bottom: 2 }, borderRadius: "$radius.pill",
    background: "$surfaceRaised", fontSize: SMALL },
  // (the line chosen, under a rule across the column)
  detailRule: { margin: { top: 4, right: BAR } },
  detail: { flexDirection: "row", gap: 16, flexShrink: 0, margin: { top: 2, right: BAR }, padding: { left: 16, right: 16, top: 12, bottom: 12 }, background: "$surfaceSunken", border: 2, borderColor: "$border",
    borderRadius: "$radius" },
  detailIcon: { size: { width: 64, height: 64 }, flexShrink: 0, borderRadius: 10, background: "$surface", justifyContent: "center", alignItems: "center" },
  detailGlyph: { fontSize: 34 },
  detailText: { flexDirection: "column", gap: 4, flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  detailName: { fontSize: 23, fontWeight: "bold" },
  detailHow: { fontSize: 19, color: "$muted" },
  help: { flexDirection: "row", alignItems: "center", gap: 26, flexShrink: 0, padding: { left: EDGE, right: EDGE, top: 9, bottom: 9 },
    border: { top: 1 }, borderColor: "$border" },
  helpItem: { flexDirection: "row", alignItems: "center", gap: 8 },
  helpText: { fontSize: 18, color: "$muted" },
  muted: { color: "$muted" },
  good: { color: "$good" },
  warn: { color: "$warn" },
  danger: { color: "$danger" },
  accent: { color: "$accent" },
  heart: { color: "#ef8e80" },
});

/** The lines' states as the game read them last, and Link's area: read again when a line's state changed, which the
 *  window follows while it is open (Link does not move meanwhile: the window has the input) */
function useGame(c: Catalogue): { states: State[] | null; here: string } {
  const [now, setNow] = useState(() => ({ states: statesNow(), here: hereNow(c) }));
  useEffect(() => {
    follow("window", true);
    const change = onChange(() => setNow({ states: statesNow(), here: hereNow(c) }));
    return () => {
      change.off();
      follow("window", false);
    };
  }, []);
  return now;
}

/** What the window keeps between openings (storage.global "view"): what is shown and the rewards switched off */
interface Kept { show: Show; off: string[] }
function loadKept(c: Catalogue): Kept {
  try {
    const v = store.get("view") as Partial<Kept> | null;
    const show = SHOWS.includes(v?.show as Show) ? (v?.show as Show) : "feasible";
    const off = Array.isArray(v?.off) ? v.off.filter((r) => c.rewards.includes(r)) : [];
    return { show, off };
  } catch {
    return { show: "feasible", off: [] };
  }
}

// (the heart and the star nudged to the circle's middle by eye: the heart's lobes put its weight high, the star's points low)
const NUDGE: Record<string, number> = { heart: 1, star: -0.5 };

function Stat({ icon, tone, done, total, of }: { icon: IconName; tone: unknown; done: number; total: number; of?: string }): UiNode {
  return (
    <Box style={s.stat}>
      <Box style={s.statIcon}>
        <Icon name={icon} style={[s.statIconGlyph, tone as never, { translate: { x: 0, y: NUDGE[icon] ?? 0 } }]} />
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

function Progress({ onClose }: { onClose: () => void }): UiNode {
  const [c, setC] = useState(catalogueNow());
  // (the read over: a failure leaves c null, as it was, so the window draws again on this, the error with it)
  const [, setSettled] = useState(false);
  useEffect(() => {
    void load().then((x) => {
      setC(x);
      setSettled(true);
    });
  }, []);
  return (
    <Window title={t("Done and left")} width={1520} height={880} style={s.win} closeOn="progress_open" onClose={onClose}>
      <Box style={s.page}>
        {c ? <Atlas c={c} />
          : <Text style={brokenWhy() ? s.danger : s.muted}>{brokenWhy() ? t("The catalogue cannot be read: {why}", { why: brokenWhy() }) : "…"}</Text>}
      </Box>
    </Window>
  );
}

/** A row of an area's list: a kind's heading, or a line */
type Row = { group: string; done: number; total: number } | { line: number; alt: boolean };
const rowKey = (r: Row): string => ("line" in r ? `l${r.line}` : `g${r.group}`);

function Atlas({ c }: { c: Catalogue }): UiNode {
  const { states, here: link } = useGame(c);
  const [kept, setKept] = useState(() => loadKept(c));
  const keep = (k: Kept): void => {
    setKept(k);
    try {
      store.set("view", { show: k.show, off: k.off });
    } catch {
      // (not kept: the window still shows it)
    }
  };
  const [zone, setZone] = useState<string | null>(null);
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
  const grouped = useMemo(() => states ? groups(c, states, chosen, kept.show, off) : [], [states, chosen, kept, off]);
  // (every other line shaded down the whole list, the kinds' headings left out of the count)
  const rows = useMemo(() => {
    let n = 0;
    return grouped.flatMap((g) => [{ group: g.kind, done: g.done, total: g.total },
      ...g.lines.map((line) => ({ line, alt: n++ % 2 === 1 }))]);
  }, [grouped]);
  if (!states)
    return <Text style={s.muted}>{t("Load a save: this window shows what it has done and what is left.")}</Text>;
  // (the row chosen, the same for the List and the line shown in full: the one chosen, or on a kind's heading the
  //  first line under it)
  const atRow = rows.findIndex((r) => rowKey(r) === at.key);
  const sel = atRow >= 0 ? atRow : Math.max(0, Math.min(at.i, rows.length - 1));
  const pickRow = rows.findIndex((r, i) => i >= sel && "line" in r);
  return (
    <>
      <Head c={c} states={states} list={list} kept={kept} off={off} keep={keep} />
      <Box style={s.body}>
        <Zones c={c} states={states} list={list} chosen={chosen} link={link} onChoose={(key) => {
          setZone(key);
          setAt({ i: 0, key: "" });
        }} />
        <Divider vertical />
        <Box style={s.right}>
          <Lines c={c} states={states} zone={list.find((x) => x.key === chosen)} chosen={chosen} rows={rows} sel={sel}
            pickRow={pickRow} onPick={(i, r) => setAt({ i, key: rowKey(r) })} />
          {pickRow < 0 ? null : <Detail c={c} line={(rows[pickRow] as { line: number }).line} />}
        </Box>
      </Box>
      <Box style={s.help}>
        <Box style={s.helpItem}><ButtonPrompt action="updown" /><Text style={s.helpText}>{t("Line")}</Text></Box>
        <Box style={s.helpItem}><ButtonPrompt action="leftright" /><Text style={s.helpText}>{t("Areas and lines")}</Text></Box>
        <Box style={s.helpItem}><ButtonPrompt action="back" /><Text style={s.helpText}>{t("Close")}</Text></Box>
      </Box>
    </>
  );
}

/** The header: the totals, Show and the rewards shown (kept between openings), and the whole game's bar */
function Head({ c, states, list, kept, off, keep }: { c: Catalogue; states: State[]; list: Zone[]; kept: Kept;
  off: ReadonlySet<string>; keep: (k: Kept) => void }): UiNode {
  const [rewardsOpen, setRewardsOpen] = useState(false);
  const tx = textsNow();
  const all = list.reduce((k, z) => ({ done: k.done + z.done, feasible: k.feasible + z.feasible, total: k.total + z.total }),
    { done: 0, feasible: 0, total: 0 });
  const gs = kindCount(c, states, "skulltula"), hearts = kindCount(c, states, "heart");
  const showNames: Record<Show, string> = { feasible: t("Feasible"), left: t("Left"), all: t("All") };
  return (
    <>
      <Box style={s.head}>
        <Stat icon="check" tone={s.good} done={all.done} total={all.total} />
        <Stat icon="heart" tone={s.heart} done={hearts.done} total={hearts.total} of={t("hearts")} />
        <Stat icon="star" tone={s.accent} done={gs.done} total={gs.total} of={t("Skulltulas")} />
        <Box style={s.grow} />
        <Box style={s.seg}>
          {SHOWS.map((sh) => (
            <Pressable key={sh} style={[s.segItem, kept.show === sh ? s.segOn : null]} onPress={() => keep({ ...kept, show: sh })}
              label={showNames[sh]}>
              {kept.show === sh ? <Icon name="check" style={s.segCheck} /> : null}
              <Text style={kept.show === sh ? s.segTextOn : s.segText}>{showNames[sh]}</Text>
            </Pressable>
          ))}
        </Box>
        <Pressable style={[s.segItem, rewardsOpen ? s.segOn : null]} onPress={() => setRewardsOpen(!rewardsOpen)} label={t("Rewards filter")}>
          <Text style={off.size ? s.segTextOn : s.segText} maxLines={1}>{t("Rewards filter {n}/{total}", { n: c.rewards.length - off.size, total: c.rewards.length })}</Text>
        </Pressable>
      </Box>
      {rewardsOpen ? (
        <Box style={s.rewards}>
          {c.rewards.map((r) => (
            <Pressable key={r} style={[s.segItem, off.has(r) ? null : s.segOn]} label={tx.reward(r)}
              onPress={() => keep({ ...kept, off: off.has(r) ? kept.off.filter((x) => x !== r) : [...kept.off, r] })}>
              {off.has(r) ? null : <Icon name="check" style={s.segCheck} />}
              <Text style={off.has(r) ? s.segText : s.segTextOn}>{tx.reward(r)}</Text>
            </Pressable>
          ))}
        </Box>
      ) : null}
      <Box style={s.big}>
        <Bar done={all.done} feasible={all.feasible} total={all.total} />
        <Counts done={all.done} feasible={all.feasible} total={all.total} style={s.bigText} words />
      </Box>
    </>
  );
}

/** The left column: the story's next step, then the areas, each with its counts and bar (Link's marked) */
function Zones({ c, states, list, chosen, link, onChoose }: { c: Catalogue; states: State[]; list: Zone[]; chosen: string;
  link: string; onChoose: (key: string) => void }): UiNode {
  const tx = textsNow(), next = nextStep(c, states);
  return (
    <Box style={s.left}>
      <Box style={s.story}>
        <Text style={s.eyebrow} maxLines={1}>{t("Story · chapter: {chapter}", { chapter: tx.chapter(current(c, states)) })}</Text>
        <Box style={s.storyLine}>
          {next < 0 ? null : <Box style={s.state}><Text style={[s.stateGlyph, states[next] === "available" ? s.warn : s.muted]}>
            {states[next] === "available" ? "◆" : "·"}</Text></Box>}
          <Text maxLines={1}>{next < 0 ? t("All done") : tx.name(c.lines[next])}</Text>
        </Box>
      </Box>
      <List items={list} itemSize={ZONE_ROW} style={s.list} focusKey="zones"
        selected={Math.max(0, list.findIndex((x) => x.key === chosen))}
        keyOf={(x) => x.key}
        onChange={(_i, x) => onChoose(x.key)}
        render={(x, i) => (
          <Box style={[s.zone, i % 2 ? s.lineAlt : null, x.key === chosen ? s.zoneOn : null]}>
            <Box style={s.zoneTop}>
              {x.key === link ? <Box style={s.zoneMark}><Icon name="person" style={s.accent} /></Box>
                : x.done === x.total ? <Box style={s.zoneMark}><Icon name="check" style={s.good} /></Box>
                  : <Box style={s.zoneMark} />}
              <Text style={s.zoneName} maxLines={1}>{placeName(x.key)}</Text>
              <Counts done={x.done} feasible={x.feasible} total={x.total} style={s.zoneCount} />
            </Box>
            <Bar done={x.done} feasible={x.feasible} total={x.total} thin />
          </Box>
        )} />
    </Box>
  );
}

/** The area chosen: its name and counts, then its lines kind by kind, each with its state, icon, name and value cell */
function Lines({ c, states, zone, chosen, rows, sel, pickRow, onPick }: { c: Catalogue; states: State[];
  zone: Zone | undefined; chosen: string; rows: Row[]; sel: number; pickRow: number; onPick: (i: number, r: Row) => void }): UiNode {
  const tx = textsNow();
  return (
    <>
      <Box style={s.title}>
        <Text style={s.titleText} maxLines={1}>{placeName(chosen)}</Text>
        {zone ? <Text style={s.titleNote} maxLines={1}>{t("{done} done · {feasible} feasible · {later} not yet",
          { done: zone.done, feasible: zone.feasible, later: zone.total - zone.done - zone.feasible })}</Text> : null}
      </Box>
      {rows.length ? (
        <List items={rows} itemSize={ROW} style={s.list} focusKey="lines" selected={sel}
          keyOf={rowKey}
          onChange={onPick}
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
              <Box style={[s.line, r.alt ? s.lineAlt : null, i === pickRow ? s.lineOn : null]}>
                {st === "done" ? <Box style={s.state}><Icon name="check" style={s.good} /></Box>
                  : st === "available" ? <Box style={s.state}><Text style={[s.stateGlyph, s.warn]}>{"◆"}</Text></Box>
                    : <Box style={s.state}><Icon name="lock" style={s.muted} /></Box>}
                <Box style={s.obj}><Icon name={KIND_ICONS[line.kind] ?? "dot"} style={s.objIcon} /></Box>
                <Text style={[s.lineName, st === "done" ? s.muted : null]} maxLines={1}>{tx.name(line)}</Text>
                <Text style={[s.chip, v.tone === "done" ? s.good : v.tone === "missing" ? s.danger : s.muted]}
                  maxLines={1}>{v.text}</Text>
              </Box>
            );
          }} />
      ) : <Box style={s.list}><Text style={s.muted}>{t("Nothing to show here with this choice.")}</Text></Box>}
    </>
  );
}

/** The line chosen, in full, under a rule across the column: its name, what it gives and needs, how to do it */
function Detail({ c, line }: { c: Catalogue; line: number }): UiNode {
  const l = c.lines[line], tx = textsNow();
  const [gives, needs, how] = tx.parts(l);
  return (
    <>
      <Divider style={s.detailRule} />
      <Box style={s.detail}>
        <Box style={s.detailIcon}><Icon name={KIND_ICONS[l.kind] ?? "dot"} style={s.detailGlyph} /></Box>
        <Box style={s.detailText}>
          <Text style={s.detailName} maxLines={1}>{tx.name(l)}</Text>
          {gives || needs ? <Text style={[s.helpText, s.accent]} maxLines={1}>{[gives, needs].filter((x) => x).join(" · ")}</Text> : null}
          {how ? <Text style={s.detailHow} maxLines={3}>{how}</Text> : null}
        </Box>
      </Box>
    </>
  );
}

// The window's key opens and closes it; the corner panel goes first, at once (it would show through the window's card)
action("progress_open").pressed.on(() => {
  if (windowOpen())
    closeWindow();
  else {
    hideCorner();
    openWindow(<Progress onClose={closeWindow} />);
  }
});
