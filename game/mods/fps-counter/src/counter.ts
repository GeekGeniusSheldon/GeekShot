// The FPS counter's drawing (main.tsx mounts it): one Canvas, drawn from a frozen longshot/stats FrameStats and the
// mod's settings, as the renderer's own counter drew it (gpu/vk/vk_menu.cpp draw_fps, before #2434 moved it here). Plain
// functions of what they are given, apart from the graph's scale and its spike marks, which a Graph keeps from one
// drawing to the next (so a frame's mark stays while it scrolls by, and the scale settles slowly).
//
// The counter: the number, outlined, with "FPS" beside it, and the game's own rate under it with frame generation on.
// Past FPS (the levels), a column under it aligned to the same edge: the frame time (green, amber or red against the
// cap's) and its 1% low; the graph of the last 4 s (a column a 62.5 ms slot with its slowest frame, a dashed line at
// the cap's frame time, red marks over spikes); the Breakdown (the frame's parts stacked in the columns, the render
// thread's lane, the legend with the values, the GPU's time, shaders built and draws left out); Dev (the renderer's
// counters). At the foot, at Dev or with "Version and hardware at every level": the version, the CPU, GPU and driver,
// and the render lines.

import type { DevStats, FrameParts, FrameStats, GraphColumn, RenderThreadParts, SystemInfo } from "longshot";
import { t } from "longshot/i18n";
import type { Draw, DrawColor } from "longshot/ui";

/** The FPS counter row's levels (its options' indexes). */
export const OFF = 0, FPS = 1, FRAME_TIME = 2, GRAPH = 3, BREAKDOWN = 4, DEV = 5;
/** What stats.frame is asked for at each level (Off asks nothing). */
export const DETAIL = [null, "fps", "frameTime", "graph", "breakdown", "dev"] as const;

/** The Dev lines' toggles, in DevStats' order, then the footer's CPU, GPU and driver, and its render lines. */
export const DEV_KEYS = ["vram_line", "textures_line", "draws_line", "dispatches_line", "render_passes_line",
  "draws_skipped_line", "texture_uploads_line", "pipelines_built_line", "gpu_slot_waits_line", "queue_submits_line",
  "write-backs_line"] as const;
const DEV_FIELDS: readonly (keyof Omit<DevStats, "vramOver" | "nrTime" | "nrVram">)[] = ["vram", "textures", "draws", "dispatches", "passes",
  "skipped", "uploads", "pipelines", "slotWaits", "submits", "writeBacks"];
/** Their names in the grid, short (the details page's rows have the full ones). */
const DEV_SHORT = ["VRAM", "Textures", "Draws", "Dispatches", "Passes", "Skipped", "Uploads", "Pipelines", "Slot waits",
  "Submits", "Write-backs"];
/** The Dev grid's row of DLSS 5's VRAM, under the VRAM line while DLSS 5 runs (DevStats nrVram). */
const NR_VRAM = -3;
/** The grid's order after VRAM, which has a row of its own: pairs that read together. */
const DEV_GRID = [1, 6, 2, 3, 4, 5, 8, 9, 10, 7];

/** What the counter is drawn with: the settings as the player has them. */
export interface Look {
  level: number;
  /** 0 top right, 1 top left, 2 bottom right, 3 bottom left. */
  corner: number;
  /** 0 Auto, 1 Small, 2 Medium, 3 Large. */
  size: number;
  footerAlways: boolean;
  /** The Dev lines shown (DEV_KEYS' order). */
  dev: readonly boolean[];
  hardware: boolean;
  renderLines: boolean;
}

/** Virtual px a point at each size (Auto is Medium). */
const SCALE = [1.5, 1.0, 1.5, 2.0];
export const scaleOf = (size: number): number => SCALE[size] ?? SCALE[0];

const GREEN = "#48ff6e", AMBER = "#ffc83c", RED = "#ff5f50";
const INK = "#f2f2f2", SOFT = "#d2d2d2", DIM = "#9a9a9a", SHADE = "#000000c8", FAINT = "#000000a0";
const GRADE: readonly DrawColor[] = [GREEN, AMBER, RED];

/** The colour grade of a rate against the target's: 0 at it (5% under counts), 1 under it, 2 under two thirds.
 *  No target (Uncapped): against the console's 60. */
export function rateGrade(fps: number, targetMs: number): number {
  const want = targetMs > 0 ? 1000 / targetMs : 60;
  return fps >= want * 0.95 ? 0 : fps >= want * 2 / 3 ? 1 : 2;
}

/** "16.7 ms" ("120 ms" from 100). */
export const msText = (ms: number): string => (ms >= 100 ? ms.toFixed(0) : ms.toFixed(1)) + " ms";
/** The 1% low as a frame time: "1% low 40.0 ms"; "1% low -" with none. */
export const lowText = (fps: number): string => (fps > 0 ? "1% low " + msText(1000 / fps) : "1% low -");
/** The frame generation line in the menu's language: "Base 72, DLSS FG"; "" with it off. */
export function baseText(st: Pick<FrameStats, "frameGeneration" | "gameFps" | "frameGenerationBy">): string {
  if (!st.frameGeneration)
    return "";
  const rate = Math.round(st.gameFps);
  return st.frameGenerationBy ? t("Base %.0f, %s", [rate, st.frameGenerationBy]) : t("Base %.0f", [rate]);
}

/** The graph's top, in ms: twice the target, doubled until the usual frame fits, four times it at most; with no
 *  target from 4 ms, doubled until half again the usual fits, 100 at most. */
export function graphTop(target: number, typical: number): number {
  if (target <= 0) {
    let top = 4;
    while (top < typical * 1.5 && top < 100)
      top *= 2;
    return Math.min(top, 100);
  }
  let top = 2 * target;
  while (top < typical * 1.1 && top < 4 * target)
    top *= 2;
  return Math.min(top, 4 * target);
}
/** The 90th percentile of the columns' frame times (0 for none). */
export function typicalMs(ms: number[]): number {
  if (!ms.length)
    return 0;
  const sorted = [...ms].sort((a, b) => a - b);
  return sorted[Math.min(ms.length - 1, Math.floor(ms.length * 9 / 10))];
}

/** What a graph keeps between drawings: its scale and each frame's spike mark. */
export class Graph {
  top = 0;
  private at = 0;
  private spikes = new Map<number, boolean>();

  /** The scale for these columns at `now` (seconds): up at once, down 0.5% a 60th of a second. */
  scale(st: FrameStats, cols: readonly GraphColumn[], now: number): number {
    const ms = cols.filter((c) => c.ms > 0).map((c) => c.ms);
    const want = graphTop(st.targetMs, typicalMs(ms));
    const ticks = this.at && now > this.at ? Math.min(60, (now - this.at) * 60) : 1;
    this.at = now;
    this.top = want >= this.top ? want : Math.max(want, this.top * Math.pow(0.995, ticks));
    return this.top;
  }

  /** Whether a column's frame is a spike, decided the first time it shows: past twice the target and half again the
   *  usual, or past the top. */
  spike(id: number, ms: number, target: number, usual: number): boolean {
    let s = this.spikes.get(id);
    if (s === undefined) {
      s = (ms > 2 * target && ms > 1.5 * usual) || ms > this.top;
      this.spikes.set(id, s);
    }
    return s;
  }

  /** The marks of frames no column shows any more let go. */
  prune(cols: readonly GraphColumn[]): void {
    if (this.spikes.size <= 256)
      return;
    const shown = new Set(cols.map((c) => c.id));
    for (const id of this.spikes.keys())
      if (!shown.has(id))
        this.spikes.delete(id);
  }
}

/** The parts in the legend's and the stack's order, their names, colours and whether they are waits. */
const PARTS: readonly { key: keyof FrameParts; name: string; color: string; wait: boolean }[] = [
  { key: "game", name: "Game", color: "#60a0e8", wait: false },
  { key: "renderer", name: "Renderer", color: "#a0c8f5", wait: false },
  { key: "mainThread", name: "Game's main thread", color: "#386cc4", wait: true },
  { key: "renderThread", name: "Render thread", color: "#a884e6", wait: true },
  { key: "gpuFence", name: "GPU fence", color: "#e8483c", wait: true },
  { key: "gpuPresent", name: "GPU present", color: "#f69682", wait: true },
  { key: "pacing", name: "Pacing", color: "#787878", wait: false },
];
const RT_PARTS: readonly { key: keyof RenderThreadParts; name: string; color: string }[] = [
  { key: "recording", name: "Recording", color: "#a884e6" },
  { key: "gpuSlot", name: "GPU slot", color: "#e8483c" },
  { key: "idle", name: "Idle", color: "#6e6e6e" },
];

/** A colour with its alpha, 0 to 255. */
const alpha = (c: string, a: number): DrawColor => (c + Math.round(a).toString(16).padStart(2, "0")) as DrawColor;

/** The footer's lines, by their toggles: the version, the CPU, the GPU, its driver (`sys`, stats.system's; none yet:
 *  left out), the render lines. */
export function footerLines(st: FrameStats, sys: SystemInfo | null, look: Look): string[] {
  if (look.level < DEV && !look.footerAlways)
    return [];
  const out: string[] = [];
  if (sys) {
    out.push(sys.version);
    if (look.hardware)
      out.push(sys.cpu || "-", sys.gpu || "-", sys.driver || "-");
  }
  if (look.renderLines)
    out.push(st.renderSize, st.renderUpscale);
  return out;
}

/** The counter's size in virtual px, and where each part is: what the Canvas is laid out at. */
export interface Plan {
  s: number; w: number; h: number; left: boolean; level: number;
  /** The graph's width (the column's from the graph on). */
  gw: number;
  footer: string[];
  /** The Dev grid's rows: [a, b], b -1 a row of its own, -2 the left half alone; a -3 DLSS 5's VRAM (NR_VRAM). */
  devRows: [number, number][];
  rtLane: boolean;
}

/** The Dev lines' layout keeps a line that went wide wide until it fits with room to spare (its value changes every
 *  half second, and it would jump between the two). */
const devWide: boolean[] = [];

export function plan(st: FrameStats, sys: SystemInfo | null, look: Look, measure: (t: string, size: number) => number): Plan {
  const s = scaleOf(look.size), level = look.level, left = (look.corner & 1) === 1;
  const gw = (level >= BREAKDOWN ? 280 : 208) * s, row = 17 * s, lh = 16 * s;
  const base = baseText(st);
  let h = 32 * s + (base ? row : 0);
  if (level >= FRAME_TIME && st.frameMs !== null)
    h += row;
  if (level >= GRAPH)
    h += 8 * s + 50 * s + 4 * s;
  const rtLane = level >= BREAKDOWN && st.renderThread !== null;
  if (level >= BREAKDOWN)
    h += (rtLane ? 36 * s + 6 * lh : 0) + 10 * s + 11 * lh + 12 * s;
  // (DLSS 5 evaluating, at Dev: its GPU time under the GPU's, its VRAM under the VRAM line)
  const nr = level >= DEV ? st.dev?.nrTime ?? null : null;
  if (nr !== null)
    h += lh;
  const devRows: [number, number][] = [];
  if (level >= DEV && st.dev) {
    const room = gw / 2 - 8 * s;
    let pending = -1;
    if (look.dev[0]) {
      devRows.push([0, -1]);
      if (st.dev.nrVram !== null)
        devRows.push([NR_VRAM, -1]);
    }
    for (const g of DEV_GRID) {
      if (!look.dev[g])
        continue;
      const need = measure(DEV_SHORT[g], 12 * s) + measure(st.dev[DEV_FIELDS[g]], 13 * s) + 8 * s;
      devWide[g] = need > room || (devWide[g] === true && need > room * 0.85);
      if (devWide[g])
        devRows.push([g, -1]);
      else if (pending < 0)
        pending = g;
      else {
        devRows.push([pending, g]);
        pending = -1;
      }
    }
    if (pending >= 0)
      devRows.push([pending, -2]);
    if (devRows.length)
      h += 6 * s + devRows.length * lh;
  }
  const footer = footerLines(st, sys, look);
  if (footer.length)
    h += 6 * s + footer.length * lh;
  const num = measure(String(Math.round(st.fps)), 28 * s) + 4 * s + measure("FPS", 13 * s);
  const w = Math.ceil(Math.max(level >= GRAPH ? gw + 40 * s : 0, num, base ? measure(base, 13 * s) : 0,
    level >= FRAME_TIME ? 150 * s : 0, ...footer.map((l) => Math.min(measure(l, 12 * s), gw))));
  return { s, w, h: Math.ceil(h), left, level, gw, footer, devRows, rtLane };
}

/** Bold texts' widths as the game measured them, by size and text: a drawing measures the same few texts again (its
 *  "FPS", its frame times), and each measure is a call to the game with its style. Let go past 256, and whenever the
 *  probe's width moved (no event says the game's fonts or the menu's language changed: freshWidths checks each drawing). */
const widths = new Map<string, number>();
let probeWidth = -1;
const PROBE = "FPS 0123456789 ms Wy";
/** The kept widths let go when a fixed text measures otherwise than when they were kept: one measure a drawing. */
function freshWidths(d: Draw): void {
  const w = d.measure(PROBE, { size: 16, weight: "bold" }).width;
  if (w !== probeWidth) {
    widths.clear();
    probeWidth = w;
  }
}
function boldWidth(d: Draw, text: string, size: number): number {
  const k = size + "|" + text;
  let w = widths.get(k);
  if (w === undefined) {
    if (widths.size >= 256)
      widths.clear();
    w = d.measure(text, { size, weight: "bold" }).width;
    widths.set(k, w);
  }
  return w;
}

/** The counter drawn into a Canvas `p.w` by `p.h` (its edge on the corner's side). */
export function draw(d: Draw, st: FrameStats, cols: readonly GraphColumn[], look: Look, p: Plan, graph: Graph,
  now: number): void {
  const { s, left, level } = p;
  const edge = left ? 0 : p.w;
  const align = left ? "start" : "end";
  const big = 28 * s, small = 13 * s, label = 12 * s, row = 17 * s, lh = 16 * s;
  const o = Math.max(1, s * 0.8);
  /** Text with a soft shadow, at the column's edge or at x. */
  const soft = (text: string, y: number, color: DrawColor, size: number, x = edge, at: "start" | "end" = align) => {
    d.text(text, { x: x - o, y: y - o, color: FAINT, size, weight: "bold", align: at });
    d.text(text, { x: x + o, y: y + o, color: SHADE, size, weight: "bold", align: at });
    d.text(text, { x, y, color, size, weight: "bold", align: at });
  };
  const target = st.targetMs;
  // (the number: the classic green at FPS whatever the rate; from Frame time on graded against the cap's rate)
  const numColor = level >= FRAME_TIME && st.gameFps > 0 ? GRADE[rateGrade(st.gameFps, target)] : GREEN;
  freshWidths(d);
  const n = String(Math.round(st.fps)), fw = boldWidth(d, "FPS", small);
  const nx = left ? 0 : p.w - fw - 4 * s;
  const fx = left ? boldWidth(d, n, big) + 4 * s : p.w - fw;   // ("FPS" beside the number)
  for (const [dx, dy] of [[-1, -1], [1, -1], [-1, 1], [1, 1]]) {
    d.text(n, { x: nx + dx * o, y: dy * o, color: "#000000e6", size: big, weight: "bold", align });
    d.text("FPS", { x: fx + dx * o, y: 14 * s + dy * o, color: "#000000e6", size: small, weight: "bold" });
  }
  d.text(n, { x: nx, y: 0, color: numColor, size: big, weight: "bold", align });
  d.text("FPS", { x: fx, y: 14 * s, color: numColor, size: small, weight: "bold" });
  let y = 32 * s;
  const base = baseText(st);
  if (base) {
    soft(base, y, SOFT, small);
    y += row;
  }
  if (level >= FRAME_TIME && st.frameMs !== null) {
    const mc = GRADE[rateGrade(1000 / st.frameMs, target)];
    const ms = msText(st.frameMs), low = lowText(st.lowFps);
    const mw = boldWidth(d, ms, small), gap = 10 * s;
    const lw = boldWidth(d, low, small);
    const x = left ? 0 : p.w - mw - gap - lw;
    soft(ms, y, mc, small, x, "start");
    soft(low, y, SOFT, small, x + mw + gap, "start");
    y += row;
  }
  if (p.footer.length) {
    let fy = p.h - p.footer.length * lh;
    for (const line of p.footer) {
      soft(line, fy + s, SOFT, label);
      fy += lh;
    }
  }
  if (level < GRAPH)
    return;
  // ---- the graph ----
  const top = graph.scale(st, cols, now);
  graph.prune(cols);
  const breakdown = level >= BREAKDOWN;
  const gw = p.gw, x0 = left ? 0 : p.w - gw, x1 = x0 + gw, gy0 = y + 8 * s, gh = 50 * s, gy1 = gy0 + gh;
  const cw = gw / Math.max(1, cols.length), py = gh / top;
  const cx = (i: number) => x0 + (i + 0.5 - st.scroll) * cw;
  const yv = (ms: number) => Math.max(gy0, gy1 - ms * py);
  const scaleLabel = (text: string, ty: number, color: DrawColor) =>
    soft(text, ty - label * 0.55, color, label, left ? x1 + 5 * s : x0 - 5 * s, left ? "start" : "end");
  const capLine = (ty: number, xa: number, xb: number) => {
    const w = Math.max(1, 1.25 * s);
    d.line({ x1: xa, y1: ty + w, x2: xb, y2: ty + w, color: "#0000008c", lineWidth: w });
    for (let x = xa; x < xb; x += 7 * s)
      d.line({ x1: x, y1: ty, x2: Math.min(x + 4 * s, xb), y2: ty, color: "#ffffffe6", lineWidth: w });
  };
  d.line({ x1: x0, y1: gy1, x2: x1, y2: gy1, color: "#ffffff3c", lineWidth: Math.max(1, s) });
  const capY = target > 0 ? gy1 - target * py : -1;
  if (target > 0)
    scaleLabel(target.toFixed(1), capY, "#ebebeb");
  scaleLabel(top < 10 ? top.toFixed(1) : top.toFixed(0), gy0, "#c8c8c8");
  d.clip({ x: x0, y: gy0 - 8 * s, w: gw, h: gh + 8 * s + 1 }, (g) => {
    const pts: number[] = [];
    let usual = 0, shown = 0;
    cols.forEach((c, i) => {
      if (c.ms <= 0)
        return;
      pts.push(cx(i), yv(c.ms));
      usual += c.ms;
      shown++;
      if (!breakdown)
        return;
      const l = cx(i) - cw / 2 + 0.5;
      let yb = gy1;
      for (const part of PARTS) {
        const hgt = c.parts[part.key] * py;
        if (hgt <= 0 || yb <= gy0)
          continue;
        const yt = Math.max(gy0, yb - hgt);
        g.rect({ x: l, y: yt, w: cw - 0.5, h: yb - yt, fill: alpha(part.color, 190) });
        yb = yt;
      }
    });
    usual = shown ? usual / shown : 0;
    if (pts.length === 2)
      pts.push(pts[0] + 1, pts[1]);
    if (pts.length >= 4) {
      if (!breakdown)   // (the soft fill under the line)
        g.path({ points: [...pts, pts[pts.length - 2], gy1, pts[0], gy1], closed: true, fill: "#78e18c40" });
      g.path({ points: pts.map((v, k) => (k % 2 ? v + Math.max(1, s) : v)), stroke: "#00000096",
        lineWidth: Math.max(1, 1.75 * s) + Math.max(1, s) });
      g.path({ points: pts, stroke: "#82f096", lineWidth: Math.max(1, 1.75 * s) });
    }
    if (capY > gy0)
      capLine(capY, x0, x1);
    cols.forEach((c, i) => {   // (red marks: spikes, and with the Breakdown the frames that built shaders or left draws out)
      if (c.ms > 0 && (graph.spike(c.id, c.ms, target, usual) || (breakdown && c.marked))) {
        g.circle({ x: cx(i), y: gy0 - 3 * s, r: 2.2 * s, fill: "#00000078" });
        g.circle({ x: cx(i), y: gy0 - 3 * s, r: 1.6 * s, fill: "#f06455" });
      }
    });
  });
  if (!breakdown)
    return;
  // ---- the render thread's lane: its frame on the graph's scale, the work and the waits stacked, idle left empty ----
  const rh = p.rtLane ? 30 * s : 0, ry0 = gy1 + (p.rtLane ? 6 * s : 0), ry1 = ry0 + rh, rpy = rh / top;
  if (p.rtLane) {
    d.line({ x1: x0, y1: ry1, x2: x1, y2: ry1, color: "#ffffff3c", lineWidth: Math.max(1, s) });
    if (target > 0)
      scaleLabel(target.toFixed(1), ry1 - target * rpy, "#ebebeb");
    scaleLabel(top < 10 ? top.toFixed(1) : top.toFixed(0), ry0, "#c8c8c8");
    d.clip({ x: x0, y: ry0, w: gw, h: rh + 1 }, (g) => {
      cols.forEach((c, i) => {
        if (c.ms <= 0)
          return;
        const l = cx(i) - cw / 2 + 0.5;
        let yb = ry1;
        for (const part of RT_PARTS) {
          const hgt = part.key === "idle" ? 0 : c.renderThread[part.key] * rpy;
          if (hgt <= 0 || yb <= ry0)
            continue;
          const yt = Math.max(ry0, yb - hgt);
          g.rect({ x: l, y: yt, w: cw - 0.5, h: yb - yt, fill: alpha(part.color, 190) });
          yb = yt;
        }
      });
      if (target > 0 && ry1 - target * rpy > ry0)
        capLine(ry1 - target * rpy, x0, x1);
    });
  }
  // ---- the legend: the parts (adding up to the frame time), the render thread's, the GPU's, then the stutters' causes ----
  let by = ry1 + 10 * s;
  const half = gw / 2;
  const cell = (column: number, dot: string | null, indent: boolean, name: string, value: string, color: DrawColor) => {
    const c0 = column < 0 ? x0 : x0 + column * half, c1 = column < 0 ? x1 : c0 + half - (column ? 0 : 8 * s);
    let nx = c0 + (indent ? 10 * s : 0);
    if (dot) {
      d.rect({ x: nx, y: by + lh / 2 - 3 * s, w: 6 * s, h: 6 * s, radius: 1.5 * s, fill: dot as DrawColor });
      nx += 10 * s;
    }
    soft(t(name), by + s, SOFT, label, nx, "start");
    soft(value, by, color, small, c1, "end");
  };
  const header = (title: string) => {
    soft(t(title), by + s, "#ffffffc8", label, x0, "start");
    soft(t("in parallel"), by, DIM, small, x1, "end");
    by += lh;
  };
  const waitingOn = () => {
    soft(t("Waiting on"), by + s, SOFT, label, x0, "start");
    by += lh;
  };
  PARTS.forEach((part, k) => {
    if (part.wait && (k === 0 || !PARTS[k - 1].wait))
      waitingOn();
    cell(-1, part.color, part.wait, part.name, msText(st.parts[part.key]), INK);
    by += lh;
  });
  if (p.rtLane && st.renderThread) {
    header("Render thread");
    for (const part of RT_PARTS) {
      if (part.key === "gpuSlot")
        waitingOn();
      cell(-1, part.color, part.key === "gpuSlot", part.name, msText(st.renderThread[part.key]), INK);
      by += lh;
    }
  }
  header("GPU");
  const busy = st.frameMs ? Math.min(100, 100 * st.gpuMs / st.frameMs) : 0;
  cell(-1, null, false, "GPU time", msText(st.gpuMs) + "  " + busy.toFixed(0) + "%", INK);
  by += lh;
  const nrTime = level >= DEV ? st.dev?.nrTime ?? null : null;
  if (nrTime !== null) {
    cell(-1, null, false, "NR time", nrTime, INK);
    by += lh;
  }
  const rule = () => {
    d.line({ x1: x0, y1: by + 3 * s, x2: x1, y2: by + 3 * s, color: "#ffffff28", lineWidth: Math.max(1, s) });
    by += 6 * s;
  };
  rule();
  cell(0, null, false, "Shaders built", String(st.shadersBuilt), st.shadersBuilt ? RED : DIM);
  cell(1, null, false, "Draws left out", String(st.drawsLeftOut), st.drawsLeftOut ? RED : DIM);
  by += lh;
  if (level < DEV || !st.dev || !p.devRows.length)
    return;
  // ---- Dev: the renderer's own numbers, those the details page leaves on ----
  const dev = st.dev;
  rule();
  const devCell = (column: number, i: number) => {
    if (i === NR_VRAM) {
      cell(column, null, false, "NR VRAM", dev.nrVram ?? "-", INK);
      return;
    }
    const value = dev[DEV_FIELDS[i]];
    const alarm = (i === 0 && dev.vramOver) || (i === 5 && value !== "0" && value !== "-");
    cell(column, null, false, DEV_SHORT[i], value, alarm ? RED : INK);
  };
  for (const [a, b] of p.devRows) {
    devCell(b === -1 ? -1 : 0, a);
    if (b >= 0)
      devCell(1, b);
    by += lh;
  }
}
