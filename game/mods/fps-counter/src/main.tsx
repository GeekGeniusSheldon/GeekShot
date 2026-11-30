// FPS counter, a system mod (#2434: the renderer's own counter until then, gpu/vk/vk_menu.cpp draw_fps): the frame
// rate in a corner of the screen, and as much more as the player chooses (its row's levels: counter.ts). TypeScript,
// through the public API alone: the renderer's frame statistics (longshot/stats, stats.read; its footer's hardware names,
// stats.system), one HUD root (ui.hud) of one Canvas, and its seventeen settings (mod.toml: the keys the renderer's
// rows saved, kept in longshot_options.ini).
//
// Cheap: nothing runs while the counter is Off (and the renderer measures nothing: it measures only while a mod reads
// its statistics). While it shows, a timer reads the statistics and draws the counter again four times a second, ten
// times from the graph on (the graph moves a 62.5 ms column at a time); never every frame. Optional: the player may turn
// the mod off in the Mods tab (system.required = false), which takes the counter and its rows away.

import settings, { changed } from "longshot/settings";
import stats from "longshot/stats";
import { every } from "longshot/time";
import { Canvas, mount } from "longshot/ui";
import type { Mounted } from "longshot/ui";
import type { FrameStats, GraphColumn, SettingId, SystemInfo } from "longshot";
import { DETAIL, DEV_KEYS, GRAPH, Graph, OFF, draw, plan } from "./counter.ts";
import type { Look } from "./counter.ts";

/** Seconds between two readings: the text's, and from the graph on the graph's. */
export const TEXT_EVERY = 0.25, GRAPH_EVERY = 0.1;

const REGION = ["top-right", "top-left", "bottom-right", "bottom-left"] as const;

const num = (id: SettingId): number => {
  const v: unknown = settings.get(id);
  return typeof v === "number" ? v : 0;
};
const on = (id: SettingId): boolean => settings.get(id) === true;

function look(): Look {
  const level = Math.max(OFF, Math.min(5, Math.trunc(num("fps_counter"))));
  return {
    level,
    corner: Math.max(0, Math.min(3, Math.trunc(num("fps_counter_position")))),
    size: Math.max(0, Math.min(3, Math.trunc(num("fps_counter_size")))),
    footerAlways: on("version_and_hardware_at_every_level"),
    dev: DEV_KEYS.map(on),
    hardware: on("cpu_and_gpu_lines"),
    renderLines: on("render_lines"),
  };
}

/** A text's width estimate in virtual px (the Canvas's size is laid out before it draws). */
const measure = (t: string, size: number): number => t.length * size * 0.56;

const graph = new Graph();
let shown: Mounted | null = null;
let timer: ReturnType<typeof every> | null = null;
let placed = -1;   // (the corner the root was mounted in)
let clock = 0;     // (seconds, the readings' own: the graph's scale settles by it)
/** The settings as start() last read them: read again only when one changes (`changed` starts it again), not at each
 *  reading (seventeen settings.get calls each time otherwise). */
let kept: Look = look();

/** The counter for these statistics. */
function counter(st: FrameStats, sys: SystemInfo | null, cols: readonly GraphColumn[], l: Look) {
  const p = plan(st, sys, l, measure);
  const now = clock;
  return <Canvas style={{ size: { width: p.w, height: p.h } }} onDraw={(d) => draw(d, st, cols, l, p, graph, now)} />;
}

function hide(): void {
  shown?.unmount();
  shown = null;
}

/** One reading: the statistics at the level's detail, the counter drawn from them (none yet, or none at all: hidden). */
function tick(seconds: number): void {
  clock += seconds;
  const l = kept;
  const detail = DETAIL[l.level];
  if (detail === null)
    return;
  const footer = l.level >= 5 || l.footerAlways;
  const st = stats.frame(detail, footer && l.renderLines);
  if (st === null || st.detail === null || st.fps <= 0) {   // (none, or no rate measured yet)
    hide();
    return;
  }
  const el = counter(st, footer ? stats.system() : null, l.level >= GRAPH ? stats.graph() : [], l);
  if (shown && placed === l.corner)
    shown.update(el);
  else {
    hide();
    placed = l.corner;
    shown = mount(el, { surface: "hud", id: "counter", title: "FPS counter", region: REGION[l.corner],
      anchor: l.corner & 1 ? "start" : "end", margin: 16 });
  }
}

/** The timer for the level: none while Off. */
function start(): void {
  timer?.off();
  timer = null;
  const l = kept = look();
  if (l.level === OFF) {
    hide();
    return;
  }
  const seconds = l.level >= GRAPH ? GRAPH_EVERY : TEXT_EVERY;
  tick(0);
  timer = every(seconds, () => tick(seconds));
}

start();
changed.on(start);   // (any of its settings)
